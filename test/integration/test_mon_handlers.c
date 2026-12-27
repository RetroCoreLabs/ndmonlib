/*
 * MON handler integration tests.
 *
 * Drives real handlers through a mock MonContext - a flat byte array for guest
 * memory and no CPU at all, since mon_set_error records the code in the context
 * itself. Every case here is a bug that actually shipped: a handler that reports
 * the WRONG ERROR CODE sends whoever is debugging it after the wrong thing, and
 * that costs more time than a handler that plainly does nothing.
 */

/* nftw and its FTW_DEPTH / FTW_PHYS flags are XSI; -std=c11 hides them without this.
 * _DEFAULT_SOURCE keeps usleep, which _XOPEN_SOURCE 700 alone would hide. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE

#include "ndmon/mon_command.h"
#include "unit/test_utils.h"
#include "mon.h"
#include "mon_mode.h"
#include "mon_wait.h"
#include "mon_session.h"
#include "mon_config.h"
#include "mon_errors.h"
#include "mon_path.h"
#include "mon_file_table.h"
#include "mon_file_rights.h"
#include "mon_xat.h"
#include "mon_terminal_state.h"
#include "ndmon/mon_error_text.h"
#include "mon_calling.h"
#include "mon_calling_gen.h"
#include "mon_rt.h"
#include "mon_batch.h"
#include "ndmon/mon_clock.h"
#include "mon_terminal_input.h"
#include "mon_host_files.h"
#include "mon_host_services.h"
#include "mon_nd500_domain.h"
#include "mon_standard_domains.h"
#include "mon_nd500_state.h"
#include "ndmon/mon_command_line.h"
#include "mon_timeq.h"
#include <ftw.h>
#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Lay a SINTRAN string down at `addr`: the bytes then the 0x27 terminator. */
static void put_sintran_string(uint32_t addr, const char* s) {
    size_t i;
    for (i = 0; s[i] != '\0'; i++) mock_mem[addr + i] = (uint8_t)s[i];
    mock_mem[addr + i] = 0x27;   /* apostrophe terminator */
}

static void init_ctx(MonContext* ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->read_word   = mock_read_word;
    ctx->write_word  = mock_write_word;
    ctx->read_byte   = mock_read_byte;
    ctx->write_byte  = mock_write_byte;
}

/* Build the four-argument frame MON 50B OPEN expects and call it.
 *
 * The two string arguments are STRING DESCRIPTORS, not bare pointers: the
 * argument address holds [Length:4][Pointer:4] and the characters live at the
 * pointer, terminated by 0x27. Getting that wrong makes every open fail as
 * "no such file", which looks exactly like a broken handler - it is worth
 * spelling out here so the next person does not debug the wrong side.
 *
 * Arg words live at 0x100..0x10C, the descriptors at 0x180/0x190, the
 * characters at 0x200/0x280. */
static MonResult call_open_mon(MonContext* ctx, uint32_t mon, int32_t file_no_in,
                               uint32_t access, const char* name, const char* type) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));

    mock_write_word(NULL, 0x100, (uint32_t)file_no_in);
    mock_write_word(NULL, 0x104, access);

    put_sintran_string(0x200, name);
    mock_write_word(NULL, 0x108, (uint32_t)strlen(name));   /* descriptor: length */
    mock_write_word(NULL, 0x10C, 0x200);                    /* descriptor: pointer */

    put_sintran_string(0x280, type);
    mock_write_word(NULL, 0x110, (uint32_t)strlen(type));
    mock_write_word(NULL, 0x114, 0x280);

    ctx->arg_count = 4;
    ctx->arg_addresses[0] = 0x100;
    ctx->arg_addresses[1] = 0x104;
    ctx->arg_addresses[2] = 0x108;   /* name descriptor */
    ctx->arg_addresses[3] = 0x110;   /* type descriptor */
    ctx->mon_number = mon;   /* 40 = 50B OpenFile, 144 = 220B DirectOpen */

    return mon_dispatch(ctx);
}
static MonResult call_open(MonContext* ctx, int32_t file_no_in, uint32_t access,
                           const char* name, const char* type) {
    return call_open_mon(ctx, 40u, file_no_in, access, name, type);
}

static char root[256];
static char userdir[512];

static void host_path_of(char* out, size_t n, const char* name) {
    snprintf(out, n, "%s/%s", userdir, name);
}

static void make_file(const char* name, size_t bytes) {
    char path[1024];
    FILE* f;
    size_t i;
    host_path_of(path, sizeof(path), name);
    f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot create %s\n", path); test_failures++; return; }
    for (i = 0; i < bytes; i++) fputc('x', f);
    fclose(f);
}

static long size_of(const char* name) {
    char path[1024];
    struct stat st;
    host_path_of(path, sizeof(path), name);
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

static void teardown(void);

static void setup(void) {
    snprintf(root, sizeof(root), "/tmp/ndmon-handler-test-%d", (int)getpid());
    snprintf(userdir, sizeof(userdir), "%s/TESTUSER", root);
    mkdir(root, 0700);
    mkdir(userdir, 0700);
    atexit(teardown);
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("TESTUSER");
    /* mon_init registers every handler in g_registry; without it mon_dispatch
     * finds no entry and reports the call unimplemented, whatever the handler
     * would have done. */
    mon_init();
    mon_file_table_init();
}

/* nftw callback: remove one entry. FTW_DEPTH hands over the files of a folder
 * before the folder itself, so every rmdir finds its folder empty. */
static int remove_entry(const char* path, const struct stat* st, int type, struct FTW* ftw) {
    (void)st; (void)ftw;
    if (type == FTW_DP) {
        rmdir(path);
    } else {
        unlink(path);
    }
    return 0;
}

/* Delete the whole test root, whatever the tests left in it (SCRATCH, SYSTEM,
 * USERS.JSON, the files of each test). Runs at the end of main and again
 * from atexit, so a run that fails, or leaves through exit(), still removes its
 * folder; the second call finds nothing and does nothing. Before, only four named
 * files and two folders were removed, so every run left its folder in /tmp. */
static void teardown(void) {
    if (root[0] == '\0') return;
    (void)nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    root[0] = '\0';
}

/* THE BUG: a quoted create over a file that already exists was reported to the
 * guest as 056B "No such file name". The file table detected it correctly and
 * returned -62 all along; mon_50B_OpenFile's switch simply had no case for -62,
 * so it fell to the default. CONVERT-DOMAIN's refusal to create its destination
 * then read as a name-resolution problem instead of "the destination is already
 * there", which is a completely different thing to go looking for. */
static void test_quoted_create_over_existing_reports_076B(void) {
    MonContext ctx;
    MonResult r;

    printf("== quoted create over an existing file ==\n");
    make_file("EXISTS.DATA", 100);

    r = call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"EXISTS\"", "DATA");

    check(r == MON_ERROR, "the call fails");
    check(ctx.error_flag == 1, "K flag is set");
    check(ctx.error_code == MON_ERR_FILE_ALREADY_EXISTS,
          "error is 076B File already exists, NOT 056B No such file name");
    check(size_of("EXISTS.DATA") == 100, "the existing file is untouched");
}

/* A 50B stop names the file and the check that failed, not a list of possible causes (nd-lang e2e_nd100 and
 * test-system round 27, 2026-12-18: "the side file NAME.TYPE.xat ... not a JSON object ... or opened 65535
 * times" for 1049 loads, and "a file name with / or \\, ... host path does not fit" for (2111229:F)IN-:INIT,
 * neither saying which file or which check). A broken side file and a directory not entered. */
static void test_open_stop_names_file_and_check(void) {
    MonContext ctx;
    MonResult r;
    char xat[1100];
    FILE* f;

    printf("== 50B stop texts name the file and the check ==\n");
    make_file("BADXAT.DATA", 10);
    host_path_of(xat, sizeof xat, "BADXAT.DATA.xat");
    f = fopen(xat, "wb");
    if (f) { fputs("[1, 2]", f); fclose(f); }
    r = call_open(&ctx, 0, ACCESS_SEQ_READ, "BADXAT", "DATA");
    check(r == MON_ERROR && ctx.halt_reason != NULL && strstr(ctx.halt_reason, "BADXAT.DATA.xat") != NULL &&
              strstr(ctx.halt_reason, "is not a JSON object") != NULL,
          "a side file that is not a JSON object: the stop names it and says so");
    if (ctx.halt_reason) printf("   stop: %s\n", ctx.halt_reason);
    remove(xat);

    /* A directory not entered is no longer a stop: lane 2 answers 026B (nd-lang probe MNDIR,
     * docs/measurements/50b-directory-not-entered-2026-12-18.md; test_nd100_50B_directory_not_entered) */
    r = call_open(&ctx, 0, ACCESS_SEQ_READ, "(NODIR:TESTUSER)F", "DATA");
    check(r == MON_ERROR && !ctx.halt_requested && ctx.halt_reason == NULL,
          "a directory not entered: 026B, not a stop (MNDIR)");
    if (ctx.halt_reason) printf("   stop: %s\n", ctx.halt_reason);
}

/* SINTRAN has no write-open-creates: an UNQUOTED name is lookup-only, so a
 * missing file is 056B for every access code. */
static void test_unquoted_missing_reports_056B(void) {
    MonContext ctx;
    MonResult r;

    printf("== unquoted open of a missing file ==\n");
    r = call_open(&ctx, 0, ACCESS_SEQ_WRITE, "MISSING", "DATA");

    check(r == MON_ERROR, "the call fails");
    check(ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME, "error is 056B No such file name");
    check(size_of("MISSING.DATA") == -1, "nothing was created - SINTRAN has no write-open-creates");
}

/* A quoted name whose file is absent DOES create it, and the call succeeds with
 * a file number in the 64..127 range. This is the other half of the same
 * switch: proving the error path did not swallow the working case. */
static void test_quoted_create_of_absent_file_succeeds(void) {
    MonContext ctx;
    MonResult r;
    uint32_t returned;

    printf("== quoted create of an absent file ==\n");
    r = call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"NEWFILE\"", "DATA");

    check(r == MON_SUCCESS, "the call succeeds");
    check(ctx.error_flag == 0, "K flag is clear");
    returned = mock_read_word(NULL, 0x100);
    check(returned >= 64 && returned <= 127, "a file number in 64..127 is written back");
    check(size_of("NEWFILE.DATA") == 0, "the file now exists and is empty");

    if (r == MON_SUCCESS) mon_file_close((int)returned);
}

/* Drive MON 2B OUTBT: write one byte to an open file number. */
static MonResult call_outbt(MonContext* ctx, uint32_t file_no, uint8_t value) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, file_no);
    mock_write_word(NULL, 0x304, value);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = 2;    /* 2B */
    return mon_dispatch(ctx);
}

/* THE BUG THIS GUARDS: a sequential-write (access 0) open starts the session
 * length at zero and CLOSE truncates the file to it. That is correct SINTRAN
 * behaviour - but it is only safe if EVERY write path raises the length.
 * 2B OUTBT, 24B and 504B advanced the file position and did not, so turning the
 * truncation on cut their output back to nothing.
 *
 * This test goes through the real handler rather than the file-table helper,
 * because that is the only way it can fail if someone adds a write path and
 * forgets mon_file_note_write() - which is exactly how the bug arose. */
static void test_outbt_writes_survive_close_truncation(void) {
    MonContext ctx;
    uint32_t fno;
    int i;

    printf("== bytes written with 2B OUTBT survive the close-time truncation ==\n");

    /* Seed a longer file so a failure to track the length is visible as a
     * truncation to 0 rather than as "the file was already that size". */
    make_file("OUTBYTE.DATA", 500);

    if (call_open(&ctx, 0, ACCESS_SEQ_WRITE, "OUTBYTE", "DATA") != MON_SUCCESS) {
        check(0, "access-0 open of the seeded file succeeds");
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    check(fno >= 64 && fno <= 127, "access-0 open of the seeded file succeeds");

    for (i = 0; i < 5; i++) {
        if (call_outbt(&ctx, fno, (uint8_t)('A' + i)) != MON_SUCCESS) {
            check(0, "each OUTBT succeeds");
            mon_file_close((int)fno);
            return;
        }
    }
    check(1, "each OUTBT succeeds");

    check(mon_file_close((int)fno) == 0, "close succeeds");
    check(size_of("OUTBYTE.DATA") == 5,
          "the file is exactly the 5 bytes written - not 0 (length untracked) and not 500 (no truncation)");
}

/* The byte InByte puts in W1 on success; the mock CPU is only this word. */
static int32_t last_w1;
static void mock_set_w1(void* cpu, int32_t code) { (void)cpu; last_w1 = code; }

/* Drive MON 1B INBT: read one byte from an open file number. */
static MonResult call_inbt(MonContext* ctx, uint32_t file_no) {
    init_ctx(ctx);
    ctx->set_error_code = mock_set_w1;
    mock_write_word(NULL, 0x300, file_no);
    mock_write_word(NULL, 0x304, 0xFFFF);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = 1;    /* 1B */
    return mon_dispatch(ctx);
}

/* A read past the end of a file is the error return with Standard Error Code 3, end of
 * file, and writes nothing to the output parameter (ND-860228.2, InByte; appendix A;
 * the MAC example of section 1.7). */
static void test_inbt_past_the_end_reports_003B(void) {
    MonContext ctx;
    uint32_t fno;
    char path[1024];
    FILE* f;

    printf("== 1B INBT past the end of a file ==\n");
    host_path_of(path, sizeof(path), "TWOBYTES.DATA");
    f = fopen(path, "wb");
    if (!f) { check(0, "the test file can be made"); return; }
    fputs("AB", f);
    fclose(f);

    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "TWOBYTES", "DATA") != MON_SUCCESS) {
        check(0, "access-1 open of the file succeeds");
        return;
    }
    fno = mock_read_word(NULL, 0x100);

    check(call_inbt(&ctx, fno) == MON_SUCCESS && ctx.error_flag == 0, "first byte is read");
    check(mock_read_word(NULL, 0x304) == 'A', "it is A");
    check(call_inbt(&ctx, fno) == MON_SUCCESS && ctx.error_flag == 0, "second byte is read");
    check(mock_read_word(NULL, 0x304) == 'B', "it is B");

    check(call_inbt(&ctx, fno) == MON_ERROR, "the third read fails");
    check(ctx.error_flag == 1, "K flag is set");
    check(ctx.error_code == MON_ERR_END_OF_FILE, "error is 003B End of file, NOT the byte 0");
    check(mock_read_word(NULL, 0x304) == 0xFFFF, "no byte was written to the output parameter");

    mon_file_close((int)fno);
    unlink(path);
}

/* 1B on a file opened with access 0 (sequential write): 124B NOT OPEN FOR SEQUENTIAL READ at P+1, not 003B.
 * Lane 2, as SYSTEM, nd-lang probe MXCQ (tools/image/nd100-probes/MXCQ.MAC): 50B '"MXQ-N:CONF"' access 0
 * made the file as 101B (skip), 1B on 101B came back P+1 with A 124B, T still 101B. The call
 * (UTILITY)XCL001FD makes (its 1B at 074766B). */
static void test_inbt_on_write_open_reports_124B(void) {
    MonContext ctx;
    uint32_t fno;

    printf("== 1B INBT on a file opened for sequential write ==\n");
    if (call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"M1W-N\"", "CONF") != MON_SUCCESS) {
        check(0, "access-0 open of a new quoted name succeeds");
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    check(call_inbt(&ctx, fno) == MON_ERROR && ctx.error_flag == 1, "the read fails");
    check(ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ, "error is 124B Not open for sequential read, not 003B");
    check(mock_read_word(NULL, 0x304) == 0xFFFF, "no byte was written to the output parameter");
    check(mon_file_close((int)fno) == 0, "close");
    /* access 3 (random read) on the same file with one byte in it: 124B as well (probe MXCA) */
    if (call_open(&ctx, 0, ACCESS_SEQ_WRITE, "M1W-N", "CONF") != MON_SUCCESS ||
        call_outbt(&ctx, mock_read_word(NULL, 0x100), 'A') != MON_SUCCESS ||
        mon_file_close((int)mock_read_word(NULL, 0x100)) != 0) {
        check(0, "one byte written to the file");
        return;
    }
    if (call_open(&ctx, 0, ACCESS_RAND_READ, "M1W-N", "CONF") != MON_SUCCESS) {
        check(0, "access-3 open succeeds");
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    check(call_inbt(&ctx, fno) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ,
          "access 3: 124B, the byte is not read");
    check(mon_file_close((int)fno) == 0, "close");
    /* probe MXCB, the same 1-byte file: access 5 (sequential append) and 9 (random read, write append)
     * 124B; access 4 (sequential read or write) reads the byte, skip with A 101B */
    {
        static const uint32_t codes[3] = {ACCESS_SEQ_APPEND, ACCESS_RAND_EXTEND, ACCESS_SEQ_RDWR};
        int k;
        for (k = 0; k < 3; k++) {
            if (call_open(&ctx, 0, codes[k], "M1W-N", "CONF") != MON_SUCCESS) {
                check(0, "the open succeeds");
                return;
            }
            fno = mock_read_word(NULL, 0x100);
            if (k < 2)
                check(call_inbt(&ctx, fno) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ,
                      k == 0 ? "access 5: 124B" : "access 9: 124B");
            else
                check(call_inbt(&ctx, fno) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 'A',
                      "access 4: the byte A is read");
            check(mon_file_close((int)fno) == 0, "close");
        }
    }
    /* access 8 (random read or write, direct transfer for RT) on a contiguous file: 124B as well. Lane 2,
     * probe MXCC: CREATE-FILE MXC-C:DATA,1 (one page, contiguous), opened with 8, 1B: P+1, A 124B. */
    {
        char hp[1024], why[200];
        host_path_of(hp, sizeof hp, "M1C-C.DATA");
        make_file("M1C-C.DATA", 0);
        if (mon_xat_set_number(hp, MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_CONTIGUOUS, why, sizeof why) != 0 ||
            call_open(&ctx, 0, ACCESS_RAND_RDWR_RT, "M1C-C", "DATA") != MON_SUCCESS) {
            check(0, "access-8 open of a contiguous file succeeds");
            return;
        }
        fno = mock_read_word(NULL, 0x100);
        check(call_inbt(&ctx, fno) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ,
              "access 8 on a contiguous file: 124B");
        check(mon_file_close((int)fno) == 0, "close");
    }
}

/* OutByte to a character device other than 0, 1 and 2: error 5 "Device not reserved"
 * when the program has not reserved it; reserved, it stops the program by name, as no
 * such device exists here (SINTRAN III measurement, new-planc BUGS.md H19). */
static void test_outbt_to_device_5(void) {
    MonContext ctx;

    /* probe DEV502 (lane 2, 2026-10-15): device 3 gave 5; device 5, line printer 1, is not on that pack: 123B */
    printf("== 2B OUTBT to logical devices 3 and 5 ==\n");
    check(call_outbt(&ctx, 3u, 'X') == MON_ERROR, "not reserved: the call fails");
    check(ctx.error_flag == 1, "not reserved: K flag is set");
    check(ctx.error_code == MON_ERR_DEVICE_NOT_RESERVED, "not reserved: error 005B Device not reserved");
    check(ctx.halt_requested == 0, "not reserved: the program goes on");

    check(mon_reserve_device(3u, 1u, false) >= 0, "the output part of device 3 can be reserved");
    check(call_outbt(&ctx, 3u, 'X') == MON_ERROR, "reserved: the call fails");
    check(ctx.halt_requested == 1, "reserved: the program is stopped");
    check(ctx.halt_reason != NULL && strstr(ctx.halt_reason, "3B") != NULL,
          "reserved: the message names the device");
    check(call_outbt(&ctx, 5u, 'X') == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_WRITE &&
          !ctx.halt_requested, "device 5, not on the pack: 123B");
}

/* ---------------------------------------------------------------------------
 * Terminal output calls, against SINTRAN III.
 *
 * The expected results are what SINTRAN III VSX/500 L printed under nd100x with
 * its ND-5000 (nd-lang probe MC22, docs/measurements/power-and-moncalls-2026-11-29.md
 * section 4). PLANC-500's #MON_P hands a BYTES parameter over as the address of a
 * descriptor [count:4][address:4]; for 162B it cuts the count to NoOfBytes and
 * stores W1 into the status parameter after the call.
 * ------------------------------------------------------------------------- */

static char out_text[1024];   /* room for 60B 132B's list of two standard domains */
static size_t out_len;
static void capture_char(void* c, int ch) {
    (void)c;
    if (out_len + 1 < sizeof(out_text)) { out_text[out_len++] = (char)ch; out_text[out_len] = '\0'; }
}
static ConsoleIO capture_console = { NULL, capture_char, NULL, NULL, NULL, NULL, NULL };

static uint32_t last_i1;
static void mock_set_i1(void* cpu, uint32_t v) { (void)cpu; last_i1 = v; }

/* Lay the program's frame down: device 1 at 0x300, the descriptor at 0x310 with
 * `count` bytes at 0x400 (the text, and what follows it in memory). */
static MonResult call_out_text(MonContext* ctx, uint32_t mon, const char* mem, uint32_t count) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memcpy(&mock_mem[0x400], mem, strlen(mem));
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x310, count);
    mock_write_word(NULL, 0x314, 0x400u);
    ctx->set_i1 = mock_set_i1;
    last_i1 = 0xF8000072u;              /* what W1 held: the address of the call */
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x310;
    ctx->mon_number = mon;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_dispatch(ctx);
    mon_file_table_set_console(NULL);
    return r;
}

static void test_outstring_162B_as_sintran(void) {
    MonContext ctx;
    printf("== 162B OutString: (1, msg cut to 5 bytes) ==\n");
    check(call_out_text(&ctx, 114u, "ABCDEFGHIJ", 5u) == MON_SUCCESS && ctx.error_flag == 0,
          "the call succeeds");
    check(strcmp(out_text, "ABCDE") == 0, "it prints ABCDE, as SINTRAN III did");
    check(last_i1 == 0u, "W1 is 0, so #MON_P stores status 0, as SINTRAN III did");

    /* Device 0: ADA-COMPILER-A00 writes "  SOURCE FILE : " (16 bytes) and the file name to
     * device 0 in COMPILE ADA-DEMO 0; SINTRAN III answered normally, function value 0, and
     * nothing came on the terminal (nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md
     * section 3). */
    (void)call_out_text(&ctx, 114u, "  SOURCE FILE : ", 16u);
    mock_write_word(NULL, 0x300, 0u);
    last_i1 = 0xF8000072u;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r0 = mon_dispatch(&ctx);
    mon_file_table_set_console(NULL);
    check(r0 == MON_SUCCESS && ctx.error_flag == 0 && last_i1 == 0u,
          "162B to device 0: normal return, W1 0, as SINTRAN III did");
    check(out_len == 0, "162B to device 0: nothing printed, as SINTRAN III did");
}

/* 32B OutMessage prints the text with its trailing spaces: the ND C run-time library (NC-LIB
 * A06) prints "program " and then the name, and SINTRAN III printed "program HW terminated"
 * (nd-lang docs/measurements/nc-hello-2026-11-30.md, lane 2). */
static void test_outmessage_32B_keeps_trailing_spaces(void) {
    MonContext ctx;
    printf("== 32B OutMessage: trailing spaces are printed ==\n");
    (void)call_out_text(&ctx, 26u, "\r\nprogram X", 10u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x310;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_dispatch(&ctx);
    mon_file_table_set_console(NULL);
    check(r == MON_SUCCESS, "32B succeeds");
    check(strcmp(out_text, "\r\nprogram ") == 0, "32B prints CR LF \"program \" with its space");
}

static void test_out8_22B_24B_as_sintran(void) {
    MonContext ctx;
    printf("== 22B OutUpTo8Bytes and 24B Out8Bytes: the text through the descriptor ==\n");
    check(call_out_text(&ctx, 18u, "ABCDEFGHIJKL", 12u) == MON_SUCCESS, "22B on 12 bytes succeeds");
    check(strcmp(out_text, "ABCDEFGH") == 0, "22B prints ABCDEFGH of 12 bytes, as SINTRAN III did");
    check(call_out_text(&ctx, 20u, "ABCDEFGHIJKL", 12u) == MON_SUCCESS, "24B on 12 bytes succeeds");
    check(strcmp(out_text, "ABCDEFGH") == 0, "24B prints ABCDEFGH of 12 bytes, as SINTRAN III did");
    check(call_out_text(&ctx, 18u, "WXYZPQRSTUVW", 4u) == MON_SUCCESS, "22B on 4 bytes succeeds");
    check(strcmp(out_text, "WXYZ") == 0, "22B prints WXYZ of a 4-byte array, as SINTRAN III did");
    check(call_out_text(&ctx, 20u, "WXYZPQRSTUVW", 4u) == MON_SUCCESS, "24B on 4 bytes succeeds");
    check(out_len == 4 && strcmp(out_text, "WXYZ") == 0, "24B prints WXYZ of a 4-byte array, as SINTRAN III did");
}

/* 35B OutNumber(format, number) from a PLANC-500 program: what SINTRAN III printed
 * (nd-lang probes ON35 to ON35D, docs/measurements/tutorial-sintran-2026-11-30.md). */
static const char* call_outnumber(MonContext* ctx, uint32_t format, uint32_t number) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, format);
    mock_write_word(NULL, 0x304, number);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = 29u;            /* 35B */
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    (void)mon_dispatch(ctx);
    mon_file_table_set_console(NULL);
    return out_text;
}

/* 421B GetActiveSegment as SINTRAN III gave it (nd-lang probes G421, G421P, lane 2): a :DOM
 * with segment 1 alone, run by its owner. The buffer is at 0x400 and filled with 0xAA first,
 * as the probes did, so a byte the call does not write keeps 0xAA. */
static MonResult call_gasgm(MonContext* ctx, const MonDomainInfo* dom) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memset(mock_mem + 0x400, 0xAA, 2048);
    mon_config_set_domain(dom);
    ctx->arg_count = 1;
    ctx->arg_addresses[0] = 0x400;
    ctx->mon_number = 0421u;
    return mon_dispatch(ctx);
}

static void test_gasgm_421B_as_sintran(void) {
    MonContext ctx;
    MonDomainInfo dom;
    int ok = 1;
    uint32_t s;
    printf("== 421B GetActiveSegment: one :DOM segment, as SINTRAN III ==\n");
    memset(&dom, 0, sizeof dom);
    dom.known = 1;
    snprintf(dom.owner, sizeof dom.owner, "TESTUSER");
    snprintf(dom.name, sizeof dom.name, "G421");
    dom.segment_mask = 1u << 1;
    mon_config_set_current_user("TESTUSER");

    check(call_gasgm(&ctx, &dom) == MON_SUCCESS && ctx.error_flag == 0, "normal return");
    for (s = 0; s < 32u; s++) {
        uint32_t e = 0x400u + s * 12u;
        if (s == 1u) continue;
        if (mock_read_word(NULL, e) != 0u || mock_read_word(NULL, e + 4u) != 0u ||
            mock_read_word(NULL, e + 8u) != 0xFFFFFFFFu) ok = 0;
    }
    check(ok, "every other entry: 0, 0, -1 (G421 bytes 0..383)");
    check(mock_read_word(NULL, 0x40Cu) == 0x400u + 384u, "segment 1: the address of buffer byte 384");
    check(mock_read_word(NULL, 0x410u) == 0u, "segment 1: start offset 0");
    /* "(PACK-ONE:TESTUSER)G421'" is 24 characters, the end offset is the apostrophe's */
    check(mock_read_word(NULL, 0x414u) == 23u, "segment 1: end offset at the apostrophe");
    check(memcmp(mock_mem + 0x400 + 384, "(PACK-ONE:TESTUSER)G421'", 24) == 0, "the name at byte 384");
    check(mock_mem[0x400 + 384 + 24] == 0xAA, "the byte after the name is not written");

    dom.segment_mask = (1u << 1) | (1u << 2);
    check(call_gasgm(&ctx, &dom) == MON_ERROR && ctx.halt_requested && mock_mem[0x400] == 0xAA,
          "two segments: not measured, stops by name, writes nothing");
    dom.segment_mask = 1u << 1;
    dom.old_format = 1;
    check(call_gasgm(&ctx, &dom) == MON_ERROR && ctx.halt_requested,
          "old-format domain with no segment name from the front end: stops by name");
    /* lane 2, G421 loaded by LINKAGE-LOAD-H02 as domain G421O: the segment's name, not the
     * domain's, "(PACK-ONE:LANE2)SEGMENT-D002-S01'" (33 characters, end offset 40B) */
    snprintf(dom.name, sizeof dom.name, "G421O");
    snprintf(dom.segment_name, sizeof dom.segment_name, "SEGMENT-D002-S01");
    snprintf(dom.segment_owner, sizeof dom.segment_owner, "TESTUSER");
    check(call_gasgm(&ctx, &dom) == MON_SUCCESS && mock_read_word(NULL, 0x40Cu) == 0x400u + 384u &&
              mock_read_word(NULL, 0x410u) == 0u && mock_read_word(NULL, 0x414u) == 35u &&
              memcmp(mock_mem + 0x400 + 384, "(PACK-ONE:TESTUSER)SEGMENT-D002-S01'", 36) == 0 &&
              mock_mem[0x400 + 384 + 36] == 0xAA,
          "old-format domain: the segment's name, (PACK-ONE:owner)SEGMENT-D002-S01'");
    /* lane 2, nd-lang probe G421S loaded by LINKAGE-LOADER as SYSTEM into SYSTEM's DESC (domain
     * G421S, segment SEGMENT-D003-S01, a standard domain) and run by LANE2: the user holding the
     * segment files, not the one running it, "(PACK-ONE:SYSTEM)SEGMENT-D003-S01'" (34 characters,
     * end offset 41B). nd-lang docs/measurements/moncall-421b-old-format-2026-12-01.md section 5. */
    snprintf(dom.owner, sizeof dom.owner, "SYSTEM");
    snprintf(dom.segment_name, sizeof dom.segment_name, "SEGMENT-D003-S01");
    snprintf(dom.segment_owner, sizeof dom.segment_owner, "SYSTEM");
    check(call_gasgm(&ctx, &dom) == MON_SUCCESS && ctx.error_flag == 0 &&
              mock_read_word(NULL, 0x40Cu) == 0x400u + 384u && mock_read_word(NULL, 0x410u) == 0u &&
              mock_read_word(NULL, 0x414u) == 041u &&
              memcmp(mock_mem + 0x400 + 384, "(PACK-ONE:SYSTEM)SEGMENT-D003-S01'", 34) == 0 &&
              mock_mem[0x400 + 384 + 34] == 0xAA,
          "old-format segment files of SYSTEM run by TESTUSER: (PACK-ONE:SYSTEM)SEGMENT-D003-S01'");
    dom.old_format = 0;
    snprintf(dom.name, sizeof dom.name, "G421");
    snprintf(dom.owner, sizeof dom.owner, "SYSTEM");
    check(call_gasgm(&ctx, &dom) == MON_ERROR && ctx.halt_requested,
          "a domain owned by another user: stops by name");
    check(call_gasgm(&ctx, NULL) == MON_ERROR && ctx.halt_requested, "no domain set: stops by name");
}

/* 422B in the test: the front end's segment allocation gives the segment asked for. */
static int mock_allocate_segment(void* cpu, void* machine, uint8_t domain, uint32_t requested,
                                 uint32_t size, uint32_t* assigned) {
    (void)cpu; (void)machine; (void)domain; (void)size;
    *assigned = requested;
    return 0;
}

/* A file of the session connected as segment seg by 412B, as the file table holds it. */
static void put_mapped_file(int file_no, const char* user, const char* name, const char* type,
                            uint32_t seg) {
    OpenFileEntry* e = mon_file_table_get(file_no);
    size_t n = strlen(name);
    memset(e, 0, sizeof *e);
    e->in_use = true;
    memcpy(e->object_entry.object_name, name, n);
    if (n < 16) e->object_entry.object_name[n] = '\'';
    snprintf(e->host_path, sizeof e->host_path, "/root/%s/%s.%s", user, name, type);
    e->mapped_as_segment = true;
    e->mapped_segment_no = seg;
}

/* 421B with a scratch segment (422B) and two files connected as segments (412B), as SINTRAN
 * III gave it (nd-lang probe G421T on lane 2: SYSTEM's old-format domain run by LANE2;
 * 422B 764000B bytes on segment 2, G421T:PLNC read as segment 3, "G421T-W":DATA written as
 * segment 4). The shape COBOL-85-K01 has at its second 421B. Each used entry is the address
 * of its own name, start 0, end at the apostrophe; the names follow each other from byte 384
 * in segment order, a name starts at an even byte, and the odd byte before it is written 0. */
static void test_gasgm_421B_scratch_and_files(void) {
    MonContext ctx;
    MonDomainInfo dom;
    static const char want[] =
        "(PACK-ONE:SYSTEM)SEGMENT-D003-S01'"   /* 384, 34 */
        "(LANE2)SCRATCH-SEGMENT'"              /* 418, 23 */
        "\0"                                   /* 441 */
        "(PACK-ONE:LANE2)G421T'"               /* 442, 22 */
        "(PACK-ONE:LANE2)G421T-W'";            /* 464, 24 */
    uint32_t s;
    int ok = 1;
    char user_before[64];
    printf("== 421B GetActiveSegment: scratch segment and files as segments, as SINTRAN III ==\n");
    snprintf(user_before, sizeof user_before, "%s", mon_config_get_current_user());
    mon_file_table_init();
    memset(&dom, 0, sizeof dom);
    dom.known = 1;
    dom.old_format = 1;
    snprintf(dom.owner, sizeof dom.owner, "SYSTEM");
    snprintf(dom.name, sizeof dom.name, "G421T");
    snprintf(dom.segment_name, sizeof dom.segment_name, "SEGMENT-D003-S01");
    snprintf(dom.segment_owner, sizeof dom.segment_owner, "SYSTEM");
    dom.segment_mask = 1u << 1;
    mon_config_set_current_user("LANE2");
    mon_program_load(MON_CPU_ND500, "G421T", 0);
    mon_config_set_domain(&dom);

    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    ctx.allocate_segment = mock_allocate_segment;
    mock_write_word(NULL, 0x100, 0764000u);
    mock_write_word(NULL, 0x104, 2u);
    mock_write_word(NULL, 0x108, 0123456u);
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x100;
    ctx.arg_addresses[1] = 0x104;
    ctx.arg_addresses[2] = 0x108;
    ctx.mon_number = 0422u;
    check(mon_dispatch(&ctx) == MON_SUCCESS, "422B segment 2");
    put_mapped_file(0101, "LANE2", "G421T", "PLNC", 3u);
    put_mapped_file(0102, "LANE2", "G421T-W", "DATA", 4u);

    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memset(mock_mem + 0x400, 0xAA, 2048);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x400;
    ctx.mon_number = 0421u;
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "normal return");
    check(mock_read_word(NULL, 0x40Cu) == 0x400u + 384u && mock_read_word(NULL, 0x410u) == 0u &&
              mock_read_word(NULL, 0x414u) == 041u, "segment 1: (byte 384, 0, 41B)");
    check(mock_read_word(NULL, 0x418u) == 0x400u + 418u && mock_read_word(NULL, 0x41Cu) == 0u &&
              mock_read_word(NULL, 0x420u) == 026u, "segment 2 scratch: (byte 418, 0, 26B)");
    check(mock_read_word(NULL, 0x424u) == 0x400u + 442u && mock_read_word(NULL, 0x428u) == 0u &&
              mock_read_word(NULL, 0x42Cu) == 025u, "segment 3 file: (byte 442, 0, 25B)");
    check(mock_read_word(NULL, 0x430u) == 0x400u + 464u && mock_read_word(NULL, 0x434u) == 0u &&
              mock_read_word(NULL, 0x438u) == 027u, "segment 4 file: (byte 464, 0, 27B)");
    for (s = 5; s < 32u; s++) {
        uint32_t e = 0x400u + s * 12u;
        if (mock_read_word(NULL, e) != 0u || mock_read_word(NULL, e + 4u) != 0u ||
            mock_read_word(NULL, e + 8u) != 0xFFFFFFFFu) ok = 0;
    }
    check(ok && mock_read_word(NULL, 0x400u) == 0u && mock_read_word(NULL, 0x408u) == 0xFFFFFFFFu,
          "segments 0 and 5 to 31 unused: 0, 0, -1");
    check(memcmp(mock_mem + 0x400 + 384, want, sizeof want - 1u) == 0,
          "the four names from byte 384, a 0 at 441 before the odd start");
    check(mock_mem[0x400 + 488] == 0xAA, "the byte after the last name is not written");
    mon_file_table_init();
    mon_config_set_domain(NULL);
    mon_config_set_current_user(user_before);
}

/* 422B with a logical segment above 37B (nd-lang probe M2G42 on lane 2, 2026-12-22; LINKAGE-LOAD-H02 passes one
 * cell for all three arguments, 400B): segment 400B and 40B gave the error return with 174B ILLEGAL PARAMETER, the
 * answer cell not written, no segment made; 37B was made (the normal return, 37B). The host's allocation is not
 * asked for a number SINTRAN III refuses. */
static int alloc_calls;
static int counting_allocate_segment(void *cpu, void *machine, uint8_t domain, uint32_t requested,
                                     uint32_t size, uint32_t *assigned)
{
    alloc_calls++;
    return mock_allocate_segment(cpu, machine, domain, requested, size, assigned);
}

static void test_422B_segment_above_37B(void)
{
    MonContext ctx;
    printf("== 422B GetScratchSegment: a segment above 37B (M2G42) ==\n");
    mon_program_load(MON_CPU_ND500, "M2G42", 0);
    static const uint32_t segs[3] = {0400u, 040u, 037u};
    for (int k = 0; k < 3; k++)
    {
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        ctx.allocate_segment = counting_allocate_segment;
        alloc_calls = 0;
        mock_write_word(NULL, 0x100, 0400u);
        mock_write_word(NULL, 0x104, segs[k]);
        mock_write_word(NULL, 0x108, 0xFFFFFFFFu);
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.arg_addresses[2] = 0x108;
        ctx.mon_number = 0422u;
        const MonResult r = mon_dispatch(&ctx);
        if (k < 2)
            check(r == MON_ERROR && ctx.error_code == 0174 &&
                      mock_read_word(NULL, 0x108) == 0xFFFFFFFFu && alloc_calls == 0 &&
                      !ctx.halt_requested,
                  k ? "M2G42 2: 422B segment 40B: 174B, the answer cell not written, no segment"
                    : "M2G42 1: 422B segment 400B: 174B, the answer cell not written, no segment");
        else
            check(r == MON_SUCCESS && mock_read_word(NULL, 0x108) == 037u && alloc_calls == 1,
                  "M2G42 3: 422B segment 37B: made, 37B");
    }
}

/* 412B with a logical segment above 37B and with each access type (nd-lang probe M2G41 on lane 2, 2026-12-22; BUGS
 * M182): a file just opened with 50B access 2, segment 400B and 40B gave the error return with 174B, the answer cell
 * not written; 37B was made; segment 0 with access types 0, 2, 3 and 1 was made each time, no error. The host is not
 * asked for a number SINTRAN III refuses. */
static int connect_calls;
static int counting_connect(void *cpu, void *machine, uint8_t domain, uint32_t requested,
                            uint32_t access_type, int writable, const char *host_path,
                            uint32_t bytes, uint32_t *assigned)
{
    (void)cpu;
    (void)machine;
    (void)domain;
    (void)access_type;
    (void)writable;
    (void)host_path;
    (void)bytes;
    connect_calls++;
    *assigned = requested ? requested : 2u;
    return 0;
}

static void test_412B_segment_above_37B(void)
{
    MonContext ctx;
    printf("== 412B FileAsSegment: a segment above 37B, the access types (M2G41) ==\n");
    mon_file_table_init();
    mon_program_load(MON_CPU_ND500, "M2G41", 0);
    static const uint32_t seg[7] = {0400u, 040u, 037u, 0, 0, 0, 0};
    static const uint32_t acc[7] = {1, 1, 1, 0, 2, 3, 1};
    for (int k = 0; k < 7; k++)
    {
        OpenFileEntry *e = mon_file_table_get(0101);
        memset(e, 0, sizeof *e);
        e->in_use = true;
        e->access_mode = ACCESS_RAND_RDWR;
        memcpy(e->object_entry.object_name, "M2G41-1'", 8);
        snprintf(e->host_path, sizeof e->host_path, "/nowhere/M2G41-1.DATA");
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        ctx.connect_file_as_segment = counting_connect;
        ctx.set_error_code = mock_set_w1;
        connect_calls = 0;
        mock_write_word(NULL, 0x100, 0101u);
        mock_write_word(NULL, 0x104, seg[k]);
        mock_write_word(NULL, 0x108, acc[k]);
        mock_write_word(NULL, 0x10C, 0xFFFFFFFFu);
        ctx.arg_count = 4;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.arg_addresses[2] = 0x108;
        ctx.arg_addresses[3] = 0x10C;
        ctx.mon_number = 0412u;
        const MonResult r = mon_dispatch(&ctx);
        if (k < 2)
            check(r == MON_ERROR && ctx.error_code == 0174 &&
                      mock_read_word(NULL, 0x10C) == 0xFFFFFFFFu && connect_calls == 0 &&
                      !ctx.halt_requested,
                  "M2G41 1-2: 412B segment 400B or 40B: 174B, the answer cell not written, the "
                  "host not asked");
        else
            check(r == MON_SUCCESS && connect_calls == 1 &&
                      mock_read_word(NULL, 0x10C) == (k == 2 ? 037u : 2u),
                  "M2G41 3-7: 412B segment 37B, and segment 0 with access types 0, 2, 3, 1: made, "
                  "no error");
    }
    mon_file_table_init();
}

/* 412B on a file the file layer keeps plain with its parity in the side file (nd-lang probe nd500-probes/G412E.PLNC,
 * MON lane low's lane-2 run 2026-12-26, user LANE2, WSL ~/mlow-keep/g412e-out/transcript.txt): "G412E-D":DATA made
 * with 50B access 2 and closed with nothing written (here: flagged then, as every new even-parity file is), opened
 * again with access 3, 412B segment 0 with access type 0 and later 2: the normal return, ERRCODE 0, segment 2. A
 * segment shows the bytes as SINTRAN keeps them on the disc, parity and all, so the file is made raw first (the
 * parity put back into its bytes on the host, the key taken out of the side file), as a write of a byte with odd
 * parity does. */
static int g412e_connect(void *cpu, void *machine, uint8_t domain, uint32_t requested, uint32_t access_type,
                         int writable, const char *host_path, uint32_t bytes, uint32_t *assigned)
{
    (void)cpu;
    (void)machine;
    (void)domain;
    (void)access_type;
    (void)writable;
    (void)host_path;
    (void)bytes;
    *assigned = requested ? requested : 2u;
    return 0;
}

static void test_412B_flagged_file(void)
{
    MonContext ctx;
    char path[1100];
    char why[1200];
    printf("== 412B FileAsSegment on a file kept with its parity in the side file (G412E) ==\n");
    make_file("G412E-D.DATA", 0);
    host_path_of(path, sizeof path, "G412E-D.DATA");
    check(mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 1, why, sizeof why) == 0, "G412E: the file flagged");
    MonResult r = call_open(&ctx, 0, ACCESS_RAND_RDWR, "G412E-D", "DATA");
    const uint32_t fno = mock_read_word(NULL, 0x100);
    check(r == MON_SUCCESS && fno >= 0100u, "G412E: opened with access 3");
    if (r != MON_SUCCESS) return;
    mon_program_load(MON_CPU_ND500, "G412E", 0);
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    ctx.connect_file_as_segment = g412e_connect;
    ctx.set_error_code = mock_set_w1;
    mock_write_word(NULL, 0x100, fno);
    mock_write_word(NULL, 0x104, 0u);
    mock_write_word(NULL, 0x108, 0u);
    mock_write_word(NULL, 0x10C, 0xFFFFFFFFu);
    ctx.arg_count = 4;
    for (int i = 0; i < 4; i++)
        ctx.arg_addresses[i] = 0x100u + 4u * (uint32_t)i;
    ctx.mon_number = 0412u;
    r = mon_dispatch(&ctx);
    check(r == MON_SUCCESS && !ctx.halt_requested && ctx.error_code == 0 && mock_read_word(NULL, 0x10C) == 2u,
          "G412E 5: 412B segment 0, access type 0, on the flagged empty file: normal return, error 0, segment 2");
    check(mon_xat_get_bool(path, MON_XAT_PARITY_KEY, why, sizeof why) == 0 &&
              !mon_file_table_get((int)fno)->parity_flag,
          "G412E: the file made raw before it is mapped (the flag off, for the file and the open)");
    mon_file_table_init();
}

/* 413B after 412B, as CAT-CAT5-B06 calls it (nd-lang probe M2G43 on lane 2): 412B segment 0 type 0 gives segment 2;
 * 413B with the file and segment 2: the normal return, error 0; then 412B type 1 gets segment 2 again. A file not
 * connected and another segment: not measured, they stop by name. */
static void test_413B_after_412B(void)
{
    MonContext ctx;
    printf("== 413B FileNotAsSegment after 412B (M2G43) ==\n");
    mon_file_table_init();
    mon_program_load(MON_CPU_ND500, "M2G43", 0);
    OpenFileEntry *e = mon_file_table_get(0101);
    memset(e, 0, sizeof *e);
    e->in_use = true;
    e->access_mode = ACCESS_RAND_RDWR;
    memcpy(e->object_entry.object_name, "M2G43-1'", 8);
    snprintf(e->host_path, sizeof e->host_path, "/nowhere/M2G43-1.DATA");
    for (int k = 0; k < 2; k++)
    {
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        ctx.connect_file_as_segment = counting_connect;
        ctx.set_error_code = mock_set_w1;
        mock_write_word(NULL, 0x100, 0101u);
        mock_write_word(NULL, 0x104, 0u);
        mock_write_word(NULL, 0x108, (uint32_t)k);
        mock_write_word(NULL, 0x10C, 0xFFFFFFFFu);
        ctx.arg_count = 4;
        for (int i = 0; i < 4; i++)
            ctx.arg_addresses[i] = 0x100u + 4u * (uint32_t)i;
        ctx.mon_number = 0412u;
        check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x10C) == 2u,
              "M2G43: 412B segment 0, type 0 then 1: segment 2 each time");
        init_ctx(&ctx);
        mock_write_word(NULL, 0x200, 0101u);
        mock_write_word(NULL, 0x204, 2u);
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x200;
        ctx.arg_addresses[1] = 0x204;
        ctx.mon_number = 0413u;
        check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested && ctx.error_code == 0 &&
                  !mon_file_table_get(0101)->mapped_as_segment,
              "M2G43: 413B the file and segment 2: normal return, error 0, the file no longer a "
              "segment");
    }
    /* The file number as both parameters, as LINKAGE-LOADER H.02's COPY-DOMAIN gives it (nd-lang probe M2G4X, MON
     * lane low's boot 22, 2026-12-25): with two variables of the same value (case 1) and with one variable passed
     * twice (case 2): the normal return, error 0, and the next 412B got segment 2 again. */
    for (int k = 0; k < 2; k++)
    {
        init_ctx(&ctx);
        ctx.connect_file_as_segment = counting_connect;
        ctx.set_error_code = mock_set_w1;
        mock_write_word(NULL, 0x100, 0101u);
        mock_write_word(NULL, 0x104, 0u);
        mock_write_word(NULL, 0x108, 1u);
        mock_write_word(NULL, 0x10C, 0xFFFFFFFFu);
        ctx.arg_count = 4;
        for (int i = 0; i < 4; i++)
            ctx.arg_addresses[i] = 0x100u + 4u * (uint32_t)i;
        ctx.mon_number = 0412u;
        check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x10C) == 2u,
              "M2G4X: 412B segment 0, type 1: segment 2 again");
        init_ctx(&ctx);
        mock_write_word(NULL, 0x200, 0101u);
        mock_write_word(NULL, 0x204, 0101u);
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x200;
        ctx.arg_addresses[1] = k == 0 ? 0x204u : 0x200u;
        ctx.mon_number = 0413u;
        check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested && ctx.error_code == 0 &&
                  !mon_file_table_get(0101)->mapped_as_segment,
              "M2G4X: 413B with the file number as both parameters: normal return, error 0, disconnected");
    }
    init_ctx(&ctx);
    mock_write_word(NULL, 0x200, 0101u);
    mock_write_word(NULL, 0x204, 2u);
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x200;
    ctx.arg_addresses[1] = 0x204;
    ctx.mon_number = 0413u;
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.halt_requested,
          "413B of a file not connected as a segment: not measured, stops by name");
    mon_file_table_init();
}

static void test_outnumber_35B_as_sintran(void) {
    MonContext ctx;
    printf("== 35B OutNumber: the four forms, 32 bits ==\n");
    check(strcmp(call_outnumber(&ctx, 1u, 42u), " 42D") == 0 && ctx.error_flag == 0, "format 1, 42: ' 42D'");
    check(strcmp(call_outnumber(&ctx, 10u, 42u), " 42D") == 0, "format 10, 42: ' 42D'");
    check(strcmp(call_outnumber(&ctx, 10u, 0u), " 0D") == 0, "format 10, 0: ' 0D'");
    check(strcmp(call_outnumber(&ctx, 10u, 0x80000000u), " 2147483648D") == 0, "2^31 prints without sign");
    check(strcmp(call_outnumber(&ctx, 10u, 3147483647u), " 3147483647D") == 0, "the last value printed");
    check(strcmp(call_outnumber(&ctx, 10u, 3147483648u), " 0D") == 0, "2^31 + 10^9 prints 0");
    check(strcmp(call_outnumber(&ctx, 10u, 0xFFFFFFFFu), " 0D") == 0, "-1 prints 0");
    check(strcmp(call_outnumber(&ctx, 8u, 42u), " 00000000052B") == 0, "octal 42");
    check(strcmp(call_outnumber(&ctx, 8u, (uint32_t)-42), " 37777777726B") == 0, "octal -42");
    check(strcmp(call_outnumber(&ctx, 16u, 42u), "0000002AH") == 0, "hex 42");
    check(strcmp(call_outnumber(&ctx, 16u, 0xFFFFFFFFu), "FFFFFFFFH") == 0, "hex -1");
    check(strcmp(call_outnumber(&ctx, 2u, 42u), "00 000 000 000 000 000 000 000 000 101 010 ") == 0,
          "binary 42");
}

/* 321B from an ND-500 program with a function outside 1 to 8, as a direct monitor call
 * (nd-lang probe G321N on lane 2, DEFINE-ENTRY UE 37000000321B P): functions 9, 10, 100, 1000
 * and -1 gave the normal return (no error exit) with 174B as the routine's value (W1), the three
 * arguments not written. */
/* The page-table switch (Ronny's answer to question 38, 2026-12-22): the host tells ndmonlib when a program switches
 * to its alternative page table with MON 33B and back with 34B (mon_program_page_table_switched). 120B and 117B from
 * an ND-100 program after 33B are carried out, the list, its words and the buffer read behind page table 2, as lane 2
 * did (UE-INSTALL-C01, probe LBWA; BUGS M183); a new program starts on its normal page table. */
static void test_321B_nd500_function_outside(void) {
    static const uint32_t fns[] = {9u, 10u, 100u, 1000u, 0xFFFFFFFFu};
    printf("== 321B from the ND-500, a function outside 1 to 8 (probe G321N) ==\n");
    for (size_t k = 0; k < sizeof fns / sizeof fns[0]; k++) {
        MonContext ctx;
        char what[96];
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x300, fns[k]);
        mock_write_word(NULL, 0x304, 0u);
        mock_write_word(NULL, 0x308, 333u);
        ctx.set_i1 = mock_set_i1;
        last_i1 = 0u;
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x300;
        ctx.arg_addresses[1] = 0x304;
        ctx.arg_addresses[2] = 0x308;
        ctx.mon_number = 0321u;
        MonResult r = mon_dispatch(&ctx);
        snprintf(what, sizeof what, "function %o: normal return, W1 174B, nothing written", (unsigned)fns[k]);
        check(r == MON_SUCCESS && !ctx.halt_requested && ctx.error_flag == 0 && last_i1 == 0174u &&
                  mock_read_word(NULL, 0x300) == fns[k] && mock_read_word(NULL, 0x304) == 0u &&
                  mock_read_word(NULL, 0x308) == 333u,
              what);
    }
}

/* 206B from an ND-500 program, as a direct monitor call (nd-lang probes G206A, G206C on lane 2,
 * DEFINE-ENTRY TM 37000000206B P, docs/measurements/monb9-2026-12-14.md section 2): every case took
 * the normal return, ERRCODE 0, both parameters unchanged, W1 1013B. The L07 carve of 030-S3SM5 says
 * why: MCALL (064451B) finds slot 206B of the ND-500 monitor's call table (040266B) empty and goes to
 * ILNMO (064535B), which loads 001013B (064615B, E1013 "Illegal monitor call number") and goes to MONER. */
static void test_206B_nd500(void) {
    static const uint32_t cases[7][2] = {{1u, 1u}, {1u, 2u}, {1u, 0u}, {0u, 0u}, {0u, 1u}, {0u, 2u}, {1u, 3u}};
    printf("== 206B from the ND-500 (probes G206A, G206C) ==\n");
    for (size_t k = 0; k < 7u; k++) {
        MonContext ctx;
        char what[96];
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x300, cases[k][0]);
        mock_write_word(NULL, 0x304, cases[k][1]);
        ctx.set_i1 = mock_set_i1;
        last_i1 = 073u;
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x300;
        ctx.arg_addresses[1] = 0x304;
        ctx.mon_number = 0206u;
        MonResult r = mon_dispatch(&ctx);
        snprintf(what, sizeof what, "206B %u %u: normal return, W1 1013B, parameters unchanged", (unsigned)cases[k][0],
                 (unsigned)cases[k][1]);
        check(r == MON_SUCCESS && !ctx.halt_requested && ctx.error_flag == 0 && last_i1 == 01013u &&
                  mock_read_word(NULL, 0x300) == cases[k][0] && mock_read_word(NULL, 0x304) == cases[k][1],
              what);
    }
}

/* 122B ReserveResource as #MON_P makes it: (device, IOFlag, WaitFlag), status in W1.
 * SINTRAN III with WaitFlag 1 (probe MC24): own terminal 0; device 511 (no device) -1;
 * K set in neither case. */
static MonResult call_resrv(MonContext* ctx, uint32_t dev, uint32_t io, uint32_t wait) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, io);
    mock_write_word(NULL, 0x308, wait);
    ctx->set_i1 = mock_set_i1;
    last_i1 = 0xF8000052u;
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->mon_number = 82u;                      /* 122B */
    return mon_dispatch(ctx);
}

static void test_reserve_122B_as_sintran(void) {
    MonContext ctx;
    printf("== 122B ReserveResource: status in W1 ==\n");
    check(call_resrv(&ctx, 1u, 1u, 1u) == MON_SUCCESS && ctx.error_flag == 0, "own terminal: no error");
    check(last_i1 == 0u, "own terminal: status 0, as SINTRAN III gave");
    /* The device list of the lane-2 pack (probes MC28, MC32): 511 and the line printer
     * (5) are not in it and give -1 in both parts; 7 is in it in both parts. */
    check(call_resrv(&ctx, 511u, 1u, 1u) == MON_SUCCESS && ctx.error_flag == 0 && last_i1 == 0xFFFFFFFFu,
          "511, output part: status -1, no error return, as SINTRAN III gave");
    check(call_resrv(&ctx, 5u, 0u, 1u) == MON_SUCCESS && last_i1 == 0xFFFFFFFFu,
          "line printer, input part: status -1, as SINTRAN III gave");
    check(call_resrv(&ctx, 1794u, 0u, 1u) == MON_SUCCESS && last_i1 == 0u,
          "1794, input part: status 0, as SINTRAN III gave");
    mon_release_device(1794u, 0u);
    /* A device in the list that another holds: -1 with WaitFlag 1. */
    static MonSession other;   /* another terminal's: the own one may reserve it again (MONLO) */
    mon_session_init(&other);
    MonSession* own = mon_session_serve(&other);
    check(mon_reserve_device(7u, 1u, false) >= 0, "device 7 output part is taken first");
    (void)mon_session_serve(own);
    check(call_resrv(&ctx, 7u, 1u, 1u) == MON_SUCCESS && ctx.error_flag == 0,
          "busy device: no error return (K clear), as SINTRAN III gave");
    check(last_i1 == 0xFFFFFFFFu, "busy device: status -1, as SINTRAN III gave");
    (void)mon_session_serve(&other);
    mon_release_device(7u, 1u);
    (void)mon_session_serve(own);
    /* Not measured: above the last number before SINTRAN III stopped, and waiting
     * (WaitFlag 0) for a number it did not reserve: stopped by name. */
    (void)call_resrv(&ctx, 1800u, 1u, 1u);
    check(ctx.halt_requested || ctx.break_requested, "1800: not measured, stopped by name");
    (void)call_resrv(&ctx, 511u, 0u, 0u);
    check(ctx.halt_requested || ctx.break_requested, "511 with WaitFlag 0: stopped by name");
    mon_release_device(1u, 1u);
}

/* 313B InBufferState, the 2-arg form #MON_P makes: (device, NoUntilBreak), with
 * NoInBuffer in W1. SINTRAN III: "QW" typed ahead gave NoInBuffer 2 in W1 (probe
 * MC23). The break count follows SINTRAN.s break tables and the measured default
 * (every character breaks before any SetBreak; probe MC26). */
static int32_t w1_313;
static void mock_w1_313(void* cpu, int32_t v) { (void)cpu; w1_313 = v; }

static void test_inbufferstate_313B_slots(void) {
    MonContext ctx;
    printf("== 313B InBufferState: (1, NoUntilBreak), NoInBuffer in W1 ==\n");
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 0xFFFFFFFAu);   /* -6, as the probe set it */
    ctx.set_error_code = mock_w1_313;
    w1_313 = -5;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 203u;                      /* 313B */
    mon_terminal_state_reset();
    mon_queue_console_input("AB\rC");
    check(mon_dispatch(&ctx) == MON_SUCCESS, "the call succeeds");
    check(w1_313 == 4, "W1 is NoInBuffer, 4");
    check(mock_read_word(NULL, 0x304) == 1u,
          "no SetBreak: every character breaks, NoUntilBreak 1, as SINTRAN III gave (MC26)");
    /* The bytes are typed after the SetBreak, as in the probe: the break bit of each is set
     * when it comes in (BUGS.md M36). */
    mon_set_break_strategy(1u, 1, NULL, 0u);
    mon_clear_console_queue();
    mon_queue_console_input("AB\rC");
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 3u,
          "SetBreak 1: through the CR, NoUntilBreak 3 (not NoInBuffer), as SINTRAN III gave");
    mon_clear_console_queue();
    mon_queue_console_input("ab\001cd");
    check(mon_dispatch(&ctx) == MON_SUCCESS && w1_313 == 5 && mock_read_word(NULL, 0x304) == 3u,
          "SetBreak 1: ctrl-A breaks, 5 and 3, as SINTRAN III gave");
    mon_clear_console_queue();
    mon_queue_console_input("QW");
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0u,
          "SetBreak 1: letters do not break, 0, as SINTRAN III gave");
    mon_set_break_strategy(1u, 2, NULL, 0u);
    mon_clear_console_queue();
    mon_queue_console_input("AB CD");
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0u,
          "SetBreak 2: space does not break, 0, as SINTRAN III gave");
    mon_set_break_strategy(1u, 0, NULL, 0u);
    mon_clear_console_queue();
    mon_queue_console_input("QW");
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 1u,
          "SetBreak 0: 1, as SINTRAN III gave");
    mon_terminal_state_reset();
    mon_clear_console_queue();
}

/* 13B ClearInBuffer: SINTRAN III left 0 bytes in the buffer (MC26). */
static void test_clearinbuffer_13B_empties(void) {
    MonContext ctx;
    printf("== 13B ClearInBuffer: the typed-ahead bytes are gone ==\n");
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 11u;                       /* 13B */
    mon_queue_console_input("AB\rC");
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "the call succeeds");
    check(mon_get_console_input_remaining() == 0u, "nothing is left in the buffer");
    mon_clear_console_queue();
}

/* 13B on a console fed by a script (discard_typeahead NULL: a pipe, a MODE file): the
 * waiting bytes are the script's next lines and stay. The ND Linker calls 13B at start
 * and reads its commands after it. */
static const char* script_text;
static size_t script_pos;
static int script_read(void* c) { (void)c; return script_text[script_pos] ? (unsigned char)script_text[script_pos++] : -1; }
static bool script_available(void* c) { (void)c; return script_text[script_pos] != 0; }
static void script_write(void* c, int ch) { (void)c; (void)ch; }

static void test_clearinbuffer_13B_keeps_a_script(void) {
    static ConsoleIO script_console = { script_read, script_write, script_available,
                                        NULL, NULL, NULL, NULL, NULL };
    ConsoleIO* before = mon_file_table_get_console();
    MonContext ctx;
    printf("== 13B ClearInBuffer: a script's input stays ==\n");
    script_text = "OPEN-DOMAIN\r";
    script_pos = 0;
    mon_file_table_set_console(&script_console);
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 11u;                       /* 13B */
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "the call succeeds");
    check(script_pos == 0u, "no byte of the script was read");
    mon_file_table_set_console(before);
}

/* 21B InUpTo8Bytes, as #MON_P makes it: (device, NoOfBytes, descriptor of InData).
 * SINTRAN III with SetBreak 1 (MC26): "ABCDEFGHIJ<CR>" gave 8 bytes and left 3;
 * "XY<CR>" gave 3, the CR the last. */
static MonResult call_m8inb(MonContext* ctx) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 0xFFFFFFF9u);  /* -7, as the probe set it */
    mock_write_word(NULL, 0x308, 16u);          /* descriptor: count */
    mock_write_word(NULL, 0x30C, 0x600u);       /* descriptor: address */
    memset(&mock_mem[0x600], '.', 16);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->mon_number = 17u;                      /* 21B */
    return mon_dispatch(ctx);
}

static void test_inupto8bytes_21B_as_sintran(void) {
    MonContext ctx;
    printf("== 21B InUpTo8Bytes: up to 8 bytes or the break, through the descriptor ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_set_break_strategy(1u, 1, NULL, 0u);
    mon_queue_console_input("ABCDEFGHIJ\r");
    check(call_m8inb(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "11 typed: the call succeeds");
    check(mock_read_word(NULL, 0x304) == 8u, "NoOfBytes 8");
    check(memcmp(&mock_mem[0x600], "ABCDEFGH........", 16) == 0,
          "8 bytes where the descriptor points, nothing behind them");
    check(mock_read_word(NULL, 0x308) == 16u && mock_read_word(NULL, 0x30C) == 0x600u,
          "the descriptor is not written over");
    check(mon_get_console_input_remaining() == 3u, "3 bytes left, as SINTRAN III gave");
    mon_clear_console_queue();
    mon_queue_console_input("XY\r");
    check(call_m8inb(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 3u,
          "XY<CR>: NoOfBytes 3, as SINTRAN III gave");
    check(memcmp(&mock_mem[0x600], "XY\r.", 4) == 0, "the CR is the last byte read");
    /* nd-lang probe M21R (lane 2, LANE2 on terminal 1, SetBreak 1, 2026-12-24, MON lane low; BUGS M4): "AB" typed
     * ahead with no break: 21B came back at once with NoOfBytes 2. With nothing typed it waited; "C" was typed and
     * it did not come back in 20 s; after RETURN it came back with the C and the CR, NoOfBytes 2. */
    mon_clear_console_queue();
    mon_queue_console_input("AB");
    check(call_m8inb(&ctx) == MON_SUCCESS && !ctx.wait_requested && mock_read_word(NULL, 0x304) == 2u &&
              memcmp(&mock_mem[0x600], "AB..", 4) == 0,
          "AB typed ahead, no break: back at once with 2 bytes (M21R B1)");
    mon_clear_console_queue();
    check(call_m8inb(&ctx) == MON_SUCCESS && ctx.wait_requested, "nothing typed: the call waits (M21R B2)");
    mon_queue_console_input("C");
    init_ctx(&ctx);
    ctx.wait_retry = 1;
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.mon_number = 17u;
    mock_write_word(NULL, 0x304, 0xFFFFFFF9u);
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested && mon_get_console_input_remaining() == 1u &&
              mock_read_word(NULL, 0x304) == 0xFFFFFFF9u,
          "woken by C, no break yet: waits again, nothing read (M21R B2)");
    mon_queue_console_input("\r");
    init_ctx(&ctx);
    ctx.wait_retry = 1;
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.mon_number = 17u;
    check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.wait_requested && mock_read_word(NULL, 0x304) == 2u &&
              memcmp(&mock_mem[0x600], "C\r", 2) == 0,
          "after RETURN: back with C and the CR, NoOfBytes 2 (M21R B2)");
    mon_terminal_state_reset();
    mon_clear_console_queue();
}

/* 327B function 3: the full name through the descriptor, ended by an apostrophe.
 * SINTRAN III: "(PACK-ONE:SYSTEM)MC23:PLNC;1'" for MC23:PLNC of user SYSTEM (probe MC23). */
static void test_fsmty_327B_fn3_full_name(void) {
    MonContext ctx;
    uint32_t fno;
    char path[1024];
    FILE* f;
    const char* want = "(PACK-ONE:TESTUSER)NAMED:DATA;1'";
    printf("== 327B FileSystemFunction 3: full name of an open file ==\n");
    host_path_of(path, sizeof(path), "NAMED.DATA");
    f = fopen(path, "wb");
    if (!f) { check(0, "the test file can be made"); return; }
    fputs("X", f);
    fclose(f);
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "NAMED", "DATA") != MON_SUCCESS) {
        check(0, "the file opens");
        unlink(path);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 3u);
    mock_write_word(NULL, 0x304, fno);
    mock_write_word(NULL, 0x308, 64u);          /* descriptor: count */
    mock_write_word(NULL, 0x30C, 0x600u);       /* descriptor: address */
    memset(&mock_mem[0x600], ' ', 64);
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.mon_number = 215u;                      /* 327B */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "the call succeeds");
    check(memcmp(&mock_mem[0x600], want, strlen(want)) == 0, "the full name lies where the descriptor points");
    check(mock_read_word(NULL, 0x308) == 64u && mock_read_word(NULL, 0x30C) == 0x600u,
          "the descriptor itself is not written over");
    mon_file_close((int)fno);
    unlink(path);
}

/* 66B InBufferSpace (MC27): 0 with nothing typed, 3 with "QWE", in the parameter and W1. */
static void test_inbufferspace_66B_as_sintran(void) {
    MonContext ctx;
    printf("== 66B InBufferSpace: the bytes waiting ==\n");
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 0xFFFFFFF9u);
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 54u;                       /* 66B */
    mon_clear_console_queue();
    mon_queue_console_input("QWE");
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "the call succeeds");
    check(mock_read_word(NULL, 0x304) == 3u && last_i1 == 3u, "3 bytes, as SINTRAN III gave for QWE");
    mon_clear_console_queue();
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0u,
          "0 with nothing typed, as SINTRAN III gave");
}

/* 307B and 36B No Wait (MC27): 1B with nothing typed then gives error 3. */
static MonResult call_nowait(MonContext* ctx, uint32_t mon, uint32_t flag) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 0u);
    mock_write_word(NULL, 0x308, flag);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->mon_number = mon;
    return mon_dispatch(ctx);
}

static MonResult call_inbt_empty(MonContext* ctx) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x310, 1u);
    mock_write_word(NULL, 0x314, 0xFFFFFFF9u);
    ctx->set_error_code = mock_w1_313;
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x310;
    ctx->arg_addresses[1] = 0x314;
    ctx->mon_number = 1u;                       /* 1B */
    return mon_dispatch(ctx);
}

/* APPQ5 (sintranx round sx104, ~/app-ue/sx104.txt): after LINKER-B01, which set echo strategy -1 with 3B and
 * ended with 0B, the next ND-500 program reads a line with 1B and makes no 3B. Lane 2 echoed the line
 * (~/app-l2/run14/session.log: "RONNY HELLO" shown); sintranx showed none. */
static void test_echo_after_previous_program_appq5(void) {
    MonContext ctx;
    printf("== APPQ5: 1B echo in a program after one that set echo strategy -1 ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_terminal_state_reset();
    mon_clear_console_queue();
    mon_queue_console_input("");
    check(mon_set_echo_strategy(1u, -1, NULL) >= 0, "the previous program: 3B strategy -1");
    mon_terminal_program_end();   /* its 0B */
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "APPQ5's 1B, nothing typed: waits");
    mon_queue_console_input("AB\r");
    int got = 0;
    for (int k = 0; k < 10 && got < 3; k++) {
        if (call_inbt_empty(&ctx) != MON_SUCCESS) break;
        if (!ctx.wait_requested) got++;
    }
    check(got == 3 && mon_get_console_output_len() >= 3u && memcmp(mon_get_console_output(), "AB\r", 3) == 0,
          "APPQ5: the line is echoed, as on lane 2");
    mon_console_read_wait_clear();
    mon_terminal_state_reset();
    mon_clear_console_queue();
}

static void test_nowait_307B_36B_as_sintran(void) {
    MonContext ctx;
    printf("== 307B TerminalNoWait and 36B NoWaitSwitch: InByte gives error 3 ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_clear_console_queue();
    mon_queue_console_input("");
    const uint32_t mons[2] = { 199u, 30u };     /* 307B, 36B */
    for (int i = 0; i < 2; i++) {
        check(call_nowait(&ctx, mons[i], 1u) == MON_SUCCESS && ctx.error_flag == 0, "No Wait on: no error");
        check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_END_OF_FILE,
              "1B with nothing typed: error 3, as SINTRAN III gave");
        check(mock_read_word(NULL, 0x314) == 0xFFFFFFF9u, "1B leaves the value alone");
        check(call_nowait(&ctx, mons[i], 0u) == MON_SUCCESS && ctx.error_flag == 0, "No Wait off: no error");
        check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "1B waits again");
    }
    mon_terminal_state_reset();
}

/* M7: 313B and 66B count the console in use, not the test queue. The stdio console
 * with a pipe on standard input, the way nd500x --monitor runs with bytes piped in:
 * "ABCDEFGHIJ" waiting gives 10 (the count SINTRAN III gives for the bytes waiting,
 * probes MC23, MC26, MC27), and the bytes are still read afterwards, in order. Before
 * the fix 313B and 66B gave 0 here (nd-lang probe MCB6 under nd500x). */
static void test_counts_on_stdio_pipe_M7(void) {
    MonContext ctx;
    int fds[2];
    int saved_stdin;
    char back[16];
    printf("== M7: 313B and 66B count the bytes waiting on a piped standard input ==\n");
    if (pipe(fds) != 0) { printf("FAIL: pipe() failed\n"); test_failures++; return; }
    if (write(fds[1], "ABCDEFGHIJ", 10) != 10) { printf("FAIL: write failed\n"); test_failures++; return; }
    saved_stdin = dup(STDIN_FILENO);
    dup2(fds[0], STDIN_FILENO);
    mon_clear_console_queue();
    mon_terminal_state_reset();
    mon_install_stdio_console();

    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 0xFFFFFFFAu);
    ctx.set_error_code = mock_w1_313;
    w1_313 = -5;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 203u;                      /* 313B */
    check(mon_dispatch(&ctx) == MON_SUCCESS && w1_313 == 10,
          "313B: NoInBuffer 10 for the 10 bytes waiting on the pipe");
    check(mock_read_word(NULL, 0x304) == 1u, "313B: no SetBreak, every character breaks: 1");
    mon_set_break_strategy(1u, 1, NULL, 0u);
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0u,
          "313B: SetBreak 1, no CR waiting: NoUntilBreak 0");
    mon_terminal_state_reset();

    init_ctx(&ctx);
    mock_write_word(NULL, 0x304, 0xFFFFFFF9u);
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 54u;                       /* 66B */
    check(mon_dispatch(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 10u && last_i1 == 10u,
          "66B: 10 in the parameter and in W1");

    ConsoleIO* con = mon_file_table_get_console();
    check(con && con->read_char(con->context) == 'A' && con->read_char(con->context) == 'B',
          "the counted bytes are still read, in order");
    check(mon_console_take_readahead(back, sizeof back) == 8u && memcmp(back, "CDEFGHIJ", 8) == 0,
          "the shell takes the other 8 back, in order");
    check(mon_console_take_readahead(back, sizeof back) == 0u, "and only once");

    dup2(saved_stdin, STDIN_FILENO);
    close(saved_stdin);
    close(fds[0]);
    close(fds[1]);
}

/* M7: a console that cannot show its waiting bytes makes 313B and 66B refused by name,
 * never a made-up 0. */
static int no_peek_read(void* c) { (void)c; return -1; }
static void no_peek_write(void* c, int ch) { (void)c; (void)ch; }
static void test_counts_refused_without_peek_M7(void) {
    static ConsoleIO no_peek = { .read_char = no_peek_read, .write_char = no_peek_write };
    MonContext ctx;
    printf("== M7: no peek_waiting: 313B and 66B are refused ==\n");
    mon_file_table_set_console(&no_peek);
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 1u);
    ctx.set_error_code = mock_w1_313;
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 203u;
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.halt_requested, "313B: refused, the run stops with a reason");
    init_ctx(&ctx);
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 54u;
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.halt_requested, "66B: refused, the run stops with a reason");
    mon_file_table_set_console(NULL);
}

/* 262B: the 24 bytes SINTRAN III gave (probe MC29). */
static void test_systeminfo_262B_as_sintran(void) {
    static const uint8_t want[24] = { 0, 100, 2, 2, 0, 0, 0, 110, 5, 76, 0, 0,
                                      0, 0, 0, 34, 0, 9, 0, 16, 0, 12, 7, 196 };
    MonContext ctx;
    printf("== 262B GetSystemInfo: the bytes SINTRAN III gave ==\n");
    init_ctx(&ctx);
    memset(mock_mem, 0x23, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, 0u);
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x400;
    ctx.mon_number = 178u;                      /* 262B */
    check(mon_dispatch(&ctx) == MON_SUCCESS && memcmp(&mock_mem[0x400], want, 24) == 0,
          "262B: the 24 bytes of MC29");
    check(mock_mem[0x400 + 24] == 0x23, "262B: nothing written after them");
}

/* 11B: 50 units a second from the clock (MC29: 101 units over 2 seconds). */
/* 11B counts from the system start (mon_init), not from its own first call: the first call of
 * a run 0.2 s after the start is about 10 units, not 0. SINTRAN III gives the time since its
 * start; 0 made the ND Linker write link lock 0 into every new :DOM. */
static void test_basictime_11B_from_system_start(void) {
    MonContext ctx;
    printf("== 11B GetBasicTime: counted from the system start ==\n");
    mon_clock_system_start();
    usleep(200000);                             /* 0.2 s = 10 units */
    init_ctx(&ctx);
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 0;
    ctx.cpu = &ctx;
    ctx.mon_number = 9u;                        /* 11B */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "11B: no error");
    check(last_i1 >= 9u && last_i1 <= 30u, "11B: the first call 0.2 s after the start gives about 10");
}

static void test_basictime_11B_clock(void) {
    MonContext ctx;
    printf("== 11B GetBasicTime: 50 units a second ==\n");
    init_ctx(&ctx);
    ctx.set_i1 = mock_set_i1;
    ctx.arg_count = 0;
    ctx.cpu = &ctx;                             /* any non-NULL CPU */
    ctx.mon_number = 9u;                        /* 11B */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "11B: no error");
    uint32_t t1 = last_i1;
    usleep(300000);                             /* 0.3 s = 15 units */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "11B again: no error");
    uint32_t d = last_i1 - t1;
    check(d >= 14u && d <= 30u, "11B: 0.3 s later it moved by about 15 units");
}

/* M15: one ND-500 call with one 32-bit argument word at 0x300 (and a second at 0x304). */
static MonResult call_m15(MonContext* ctx, uint32_t mon, uint32_t arg0, unsigned nargs) {
    init_ctx(ctx);
    memset(mock_mem, 0x23, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, arg0);
    mock_write_word(NULL, 0x304, 0123456u);
    ctx->arg_count = nargs;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = mon;
    return mon_dispatch(ctx);
}

/* M15: 43B, 16B, 71B, 72B as SINTRAN III answered a PLANC-500 program on the ND-5000
 * (nd-lang tests/moncall M43, M16, M71, M72, twice on two boots). */
static void test_m15_43B_16B_71B_72B_as_sintran(void) {
    static const uint32_t not_files[5] = { 0101u, 0777u, 0u, 1u, 0xFFFFFFFDu };
    static const uint32_t no_term[3] = { 0777u, 0100u, 0101u };
    MonContext ctx;
    int i;
    printf("== M15: 43B, 16B, 71B, 72B as SINTRAN III ==\n");
    for (i = 0; i < 5; i++) {
        check(call_m15(&ctx, 043u, not_files[i], 1) == MON_SUCCESS && ctx.error_code == 0,
              "43B to a number that is no open file (101B 777B 0 1 -3): normal return (M43 01-05)");
    }
    for (i = 0; i < 3; i++) {
        check(call_m15(&ctx, 016u, no_term[i], 2) == MON_ERROR &&
              ctx.error_code == MON_ERR_ND500_MON_CALL_ERROR &&
              mock_read_word(NULL, 0x304) == 0123456u,
              "16B to 777B, 100B, 101B: 1003B, type not written (M16 03-05)");
    }
    check(call_m15(&ctx, 016u, 0xFFFFFFFFu, 2) == MON_ERROR &&
          ctx.error_code == MON_ERR_ILLEGAL_PARAMETER && mock_read_word(NULL, 0x304) == 0123456u,
          "16B to -1: 174B, type not written (M16 06)");
    check(call_m15(&ctx, 016u, 0u, 2) == MON_SUCCESS && mock_read_word(NULL, 0x304) != 0123456u,
          "16B to device 0: the own terminal's type written (M16 02)");
    for (i = 0; i < 2; i++) {
        uint32_t mon = i == 0 ? 071u : 072u;
        check(call_m15(&ctx, mon, 0777u, 1) == MON_SUCCESS && call_m15(&ctx, mon, 0100u, 1) == MON_SUCCESS &&
              call_m15(&ctx, mon, 0u, 1) == MON_SUCCESS,
              "71B/72B to 0, 777B, 100B: normal return (M71/M72 02-04)");
        check(call_m15(&ctx, mon, 0xFFFFFFFFu, 1) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
              "71B/72B to -1: 174B (M71/M72 05)");
    }
    (void)call_m15(&ctx, 072u, 1u, 1);   /* leave ESCAPE enabled */
}

/* M17: 36B and 307B as SINTRAN III answered a PLANC-500 program (nd-lang tests/moncall M36,
 * M307, twice on two boots). call_m15 sets the first argument; the other two are set here. */
static MonResult call_m17(MonContext* ctx, uint32_t mon, uint32_t dev, uint32_t io, uint32_t fl) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, io);
    mock_write_word(NULL, 0x308, fl);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->mon_number = mon;
    return mon_dispatch(ctx);
}

static void test_m17_36B_307B_as_sintran(void) {
    MonContext ctx;
    int i;
    printf("== M17: 36B and 307B as SINTRAN III ==\n");
    for (i = 0; i < 2; i++) {
        uint32_t mon = i == 0 ? 036u : 0307u;
        check(call_m17(&ctx, mon, 1u, 1u, 1u) == MON_SUCCESS && call_m17(&ctx, mon, 1u, 1u, 0u) == MON_SUCCESS &&
              call_m17(&ctx, mon, 1u, 2u, 0u) == MON_SUCCESS,
              "36B/307B own terminal, IOFlag 1 and 2: normal return (M36/M307 03, 04, 09)");
        check(call_m17(&ctx, mon, 0u, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ND500_MON_CALL_ERROR &&
              call_m17(&ctx, mon, 0777u, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ND500_MON_CALL_ERROR &&
              call_m17(&ctx, mon, 0100u, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ND500_MON_CALL_ERROR,
              "36B/307B devices 0, 777B, 100B: 1003B (M36/M307 05-07)");
        check(call_m17(&ctx, mon, 0xFFFFFFFFu, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
              "36B/307B device -1: 174B (M36/M307 08)");
        check(call_m17(&ctx, mon, 1u, 0u, 0u) == MON_SUCCESS, "36B/307B No Wait off at the end");
    }
}

/* M18: 66B InBufferSpace answers devices other than the own terminal as SINTRAN III does
 * from a PLANC-500 program (nd-lang tests/moncall M66): 0, 777B, 100B, 101B give 240B,
 * -1 gives 174B; nothing is written to a second argument on an error. */
static MonResult call_m18_66B(MonContext* ctx, uint32_t dev) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, 0123456u);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = 066u;
    return mon_dispatch(ctx);
}

static void test_m18_66B_as_sintran(void) {
    MonContext ctx;
    static const uint32_t devs[4] = {0u, 0777u, 0100u, 0101u};
    int i;
    printf("== M18: 66B as SINTRAN III ==\n");
    for (i = 0; i < 4; i++) {
        check(call_m18_66B(&ctx, devs[i]) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_DEVICE_TYPE &&
                  !ctx.halt_requested && mock_read_word(NULL, 0x304) == 0123456u,
              "66B devices 0, 777B, 100B, 101B: 240B, nothing written (M66 02-05)");
    }
    check(call_m18_66B(&ctx, 0xFFFFFFFFu) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "66B device -1: 174B (M66 06)");
}

/* M18: 1B, 62B and 76B answer as SINTRAN III does from a PLANC-500 program (nd-lang
 * tests/moncall M1, M62, M76), with the scratch file open as 100B as at program start. */
static MonResult call_m18_2(MonContext* ctx, uint32_t mon, uint32_t a0, uint32_t a1) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, a0);
    mock_write_word(NULL, 0x304, a1);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->mon_number = mon;
    return mon_dispatch(ctx);
}

/* mon_request_halt keeps its own copy of the reason: a handler's buffer is gone (and may be
 * written over) before the front end reads ctx->halt_reason. */
static void test_halt_reason_is_copied(void) {
    MonContext ctx;
    char buffer[64];
    printf("== mon_request_halt copies the reason ==\n");
    init_ctx(&ctx);
    snprintf(buffer, sizeof buffer, "%s", "the first reason");
    mon_request_halt(&ctx, buffer);
    memset(buffer, 'X', sizeof buffer - 1u);
    buffer[sizeof buffer - 1u] = '\0';
    check(ctx.halt_requested && ctx.halt_reason != NULL && strcmp(ctx.halt_reason, "the first reason") == 0,
          "the reason survives its buffer being written over");
    mon_request_halt(&ctx, ctx.halt_reason);
    check(strcmp(ctx.halt_reason, "the first reason") == 0, "the copy given back again stays the same");
}

static void test_m18_1B_62B_76B_as_sintran(void) {
    MonContext ctx;
    int scratch;
    printf("== M18: 1B, 62B, 76B as SINTRAN III ==\n");
    mon_file_table_reset();
    scratch = mon_open_scratch_file("(SCRATCH)SCRATCH64", "DATA");
    check(scratch == 0100, "the scratch file opens as 100B");
    check(call_m18_2(&ctx, 01u, 0777u, 0123456u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ &&
              call_m18_2(&ctx, 01u, 0100u, 0123456u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ &&
              call_m18_2(&ctx, 01u, 0101u, 0123456u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_READ,
          "1B 777B, the scratch file 100B, 101B: 124B (M1 01-03)");
    check(call_m18_2(&ctx, 01u, 0xFFFFFFFFu, 0123456u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NUMBER_RANGE,
          "1B -1: 127B (M1 04)");
    check(call_m18_2(&ctx, 062u, 0100u, 0123456u) == MON_SUCCESS, "62B the scratch file: normal return (M62 01)");
    check(call_m18_2(&ctx, 062u, 0101u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN &&
              call_m18_2(&ctx, 062u, 0777u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN &&
              call_m18_2(&ctx, 062u, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN,
          "62B 101B, 777B, 0: 132B (M62 02-04)");
    check(call_m18_2(&ctx, 062u, 1u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE,
          "62B 1: 133B (M62 05)");
    check(call_m18_2(&ctx, 062u, 0xFFFFFFFFu, 0u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NUMBER_RANGE,
          "62B -1: 127B (M62 06)");
    check(call_m18_2(&ctx, 076u, 0100u, 01000u) == MON_SUCCESS && call_m18_2(&ctx, 076u, 0100u, 0u) == MON_SUCCESS &&
              call_m18_2(&ctx, 076u, 0100u, 04000u) == MON_SUCCESS,
          "76B the scratch file, 512, 0, 2048: normal return (M76 01, 02, 05)");
    check(call_m18_2(&ctx, 076u, 0100u, 1u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              call_m18_2(&ctx, 076u, 0100u, 0xFFFFFFFEu) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "76B sizes 1 and -2: 174B (M76 03, 04)");
    check(call_m18_2(&ctx, 076u, 0101u, 01000u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN &&
              call_m18_2(&ctx, 076u, 0777u, 01000u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN,
          "76B 101B, 777B: 132B (M76 06, 07)");
    check(call_m18_2(&ctx, 076u, 0xFFFFFFFFu, 01000u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NUMBER_RANGE,
          "76B -1: 127B (M76 08)");
    check(call_m18_2(&ctx, 076u, 0100u, 100000u) == MON_SUCCESS && call_m18_2(&ctx, 076u, 0100u, 65536u) == MON_SUCCESS &&
              call_m18_2(&ctx, 076u, 0100u, 131070u) == MON_SUCCESS,
          "76B 100000, 65536, 131070: normal return (M76 10, 12, 13)");
    check(call_m18_2(&ctx, 076u, 0100u, 65535u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              call_m18_2(&ctx, 076u, 0100u, 131071u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "76B 65535, 131071 (odd): 174B (M76 11, 14)");
    check(call_m18_2(&ctx, 076u, 0100u, 131072u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              call_m18_2(&ctx, 076u, 0100u, 1048576u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              call_m18_2(&ctx, 076u, 0100u, 2147483646u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "76B 131072, 1048576, 2147483646: 174B (M76 15, 16, 17)");
    mon_file_table_reset();
}

/* 117B and 120B from a PLANC-500 program: the buffer at an odd byte address is 1004B, an odd
 * count 1005B, the address first; nothing is moved and the position stays (nd-lang probe G120,
 * SINTRAN III VSX/500 L on lane 2). The scratch file 100B stands for G120's file; the buffer is
 * at 0x400 (even) or 0x401 (odd), the five parameter words at 0x300 to 0x310. */
static MonResult call_g120(MonContext* ctx, uint32_t mon, uint32_t buf, uint32_t block, uint32_t count) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, 0100u);
    mock_write_word(NULL, 0x304, 0u);
    mock_write_word(NULL, 0x30C, block);
    mock_write_word(NULL, 0x310, count);
    ctx->arg_count = 5;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = buf;
    ctx->arg_addresses[3] = 0x30C;
    ctx->arg_addresses[4] = 0x310;
    ctx->mon_number = mon;
    return mon_dispatch(ctx);
}

/* The terminal's scratch file (nd-lang probe MONSC and @LIST-OPEN-FILES on lane 2, terminal 1,
 * SCRATCH01; docs/measurements/nd100-compilers-shell-2026-11-30.md section 21): the next program
 * of the log-in reads on 100B what the program before wrote; after the log-out of a log-in that
 * wrote it, the next log-in reads 0 from it, its length kept; after a log-in that did not write
 * it, the old content is still there. PED-ENG-J reads blocks 0..2 of 100B and takes 1 off a word
 * when a read fails; on lane 2 they read. */
static void test_terminal_scratch_file_lasts(void) {
    MonContext ctx;
    printf("== the terminal's scratch file lasts between programs, a log-out clears it ==\n");
    int keep = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    mon_file_table_reset();
    check(mon_ensure_scratch_file() == 0100, "100B opened before the program");
    OpenFileEntry* e = mon_file_table_get(0100);
    char path[256] = "";
    if (e) snprintf(path, sizeof path, "%s", e->host_path);
    const size_t n = strlen(path);
    check(n > 22u && strcmp(path + n - 22u, "SCRATCH/SCRATCH01.DATA") == 0,
          "100B is the terminal's scratch file (SCRATCH)SCRATCH01:DATA");
    memset(mock_mem, 0, sizeof(mock_mem));
    memcpy(mock_mem + 0x400, "PAGE", 4u);
    check(call_g120(&ctx, 0120u, 0x400, 2u, 4u) == MON_SUCCESS, "120B block 2 written");
    mon_file_table_close_all_for_exit(NULL);   /* MON 0B: the program ends */
    check(mon_ensure_scratch_file() == 0100, "100B opened again for the next program");
    memset(mock_mem + 0x500, '.', 8u);
    check(call_g120(&ctx, 0117u, 0x500, 2u, 4u) == MON_SUCCESS && memcmp(mock_mem + 0x500, "PAGE", 4u) == 0,
          "the next program of the log-in, 117B block 2: what the program before wrote (MONSC 046106B)");

    mon_session_logout();                      /* the log-in wrote the file */
    long len = -1;
    int all_zero = 1;
    FILE* f = path[0] ? fopen(path, "rb") : NULL;
    if (f) {
        int c;
        len = 0;
        while ((c = fgetc(f)) != EOF) { len++; if (c != 0) all_zero = 0; }
        fclose(f);
    }
    check(f != NULL && len == 1028 && all_zero,
          "after the log-out: the file is there, its length kept (1028 bytes), every byte 0");
    check(mon_ensure_scratch_file() == 0100, "the next log-in: 100B opened");
    memset(mock_mem + 0x500, '.', 8u);
    check(call_g120(&ctx, 0117u, 0x500, 2u, 4u) == MON_SUCCESS && memcmp(mock_mem + 0x500, "\0\0\0\0", 4u) == 0,
          "117B block 2 reads, and gives 0 (lane 2: block 0 read 0 after LOGOUT and a new log-in)");

    mon_file_table_reset();                    /* a log-in that does not write the file */
    f = path[0] ? fopen(path, "r+b") : NULL;
    if (f) { fputs("MARK", f); fclose(f); }
    check(mon_ensure_scratch_file() == 0100, "a log-in that only reads: 100B opened");
    memset(mock_mem + 0x500, '.', 8u);
    (void)call_g120(&ctx, 0117u, 0x500, 0u, 4u);
    mon_session_logout();
    char got[5] = "";
    f = path[0] ? fopen(path, "rb") : NULL;
    if (f) { if (fread(got, 1, 4, f) != 4) got[0] = '\0'; fclose(f); }
    check(memcmp(mock_mem + 0x500, "MARK", 4u) == 0 && memcmp(got, "MARK", 4u) == 0,
          "its log-out leaves the content (lane 2: the boot log-in left 046105B)");
    mon_close_all_scratch_files();             /* the shell's exit path deletes no terminal file */
    f = path[0] ? fopen(path, "rb") : NULL;
    check(f != NULL, "after the shell's exit path the file is still there");
    if (f) fclose(f);
    mon_file_table_reset();
    if (path[0]) remove(path);   /* the test's own file */
    mon_config_set_auto_scratch_64(keep);
}

static void test_g120_odd_address_and_count(void) {
    MonContext ctx;
    OpenFileEntry* entry;
    uint32_t size = 0;
    int scratch;
    printf("== G120: 117B and 120B, odd buffer address and odd count ==\n");
    mon_file_table_reset();
    scratch = mon_open_scratch_file("(SCRATCH)SCRATCH64", "DATA");
    check(scratch == 0100, "the scratch file opens as 100B");
    entry = mon_file_table_get(0100);
    memset(mock_mem, 0, sizeof(mock_mem));
    for (uint32_t i = 0; i < 16u; i++) mock_mem[0x400 + i] = (uint8_t)('A' + i);
    check(call_g120(&ctx, 0120u, 0x400, 0u, 4u) == MON_SUCCESS, "120B even address, block 0, 4 bytes: written (G120 1)");
    check(call_g120(&ctx, 0120u, 0x401, 1u, 4u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTE_ADDRESS,
          "120B odd address, block 1, 4 bytes: 1004B (G120 2)");
    check(call_g120(&ctx, 0120u, 0x400, 2u, 3u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTECOUNT,
          "120B even address, block 2, 3 bytes: 1005B (G120 3)");
    check(call_g120(&ctx, 0120u, 0x401, 3u, 3u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTE_ADDRESS,
          "120B odd address and odd count: 1004B, the address first (G120 4)");
    check(call_g120(&ctx, 0120u, 0x400, 0xFFFFFFFFu, 2u) == MON_SUCCESS, "120B block -1, 2 bytes: written (G120 5)");
    check(entry != NULL && mon_file_size(entry, &size) == 0 && size == 6u,
          "the file holds 6 bytes: the failed writes wrote nothing and left the position (G120 6)");
    memset(mock_mem + 0x500, '.', 16u);
    check(call_g120(&ctx, 0117u, 0x500, 0u, 4u) == MON_SUCCESS && memcmp(mock_mem + 0x500, "ABCD", 4u) == 0,
          "117B even address, block 0, 4 bytes: ABCD (G120 7)");
    memset(mock_mem + 0x500, '.', 16u);
    check(call_g120(&ctx, 0117u, 0x501, 0u, 4u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTE_ADDRESS &&
              memcmp(mock_mem + 0x501, "....", 4u) == 0,
          "117B odd address: 1004B, the buffer unchanged (G120 8)");
    check(call_g120(&ctx, 0117u, 0x500, 0u, 3u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTECOUNT &&
              memcmp(mock_mem + 0x500, "...", 3u) == 0,
          "117B odd count: 1005B, the buffer unchanged (G120 9)");
    check(call_g120(&ctx, 0117u, 0x501, 0u, 3u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTE_ADDRESS,
          "117B odd address and odd count: 1004B (G120 10)");
    check(call_g120(&ctx, 0120u, 0x400, 0u, 1u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTECOUNT,
          "120B 1 byte: 1005B (G120 11)");
    check(call_g120(&ctx, 0120u, 0x401, 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTE_ADDRESS,
          "120B odd address, count 0: 1004B (G120 13)");
    check(mon_file_size(entry, &size) == 0 && size == 6u, "the file still holds 6 bytes (G120 12, 14)");
    mon_file_table_reset();
}

/* M21: 3B SetEcho answers as SINTRAN III does from a PLANC-500 program (nd-lang
 * tests/moncall M3): the device number is not looked at, strategy 8 is 174B. The table is
 * eight 16-bit words at 0x400, as the probe passes it. */
static MonResult call_m21_3(MonContext* ctx, uint32_t dev, uint32_t strategy) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, strategy);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x400;
    ctx->mon_number = 03u;
    return mon_dispatch(ctx);
}

static void test_m21_3B_as_sintran(void) {
    MonContext ctx;
    printf("== M21: 3B SetEcho as SINTRAN III ==\n");
    check(call_m21_3(&ctx, 1u, 0u) == MON_SUCCESS && call_m21_3(&ctx, 1u, 7u) == MON_SUCCESS &&
              call_m21_3(&ctx, 1u, 0xFFFFFFFFu) == MON_SUCCESS && call_m21_3(&ctx, 1u, 2u) == MON_SUCCESS,
          "3B own terminal, strategies 0, 7, -1, 2: normal return (M3 01-05)");
    check(call_m21_3(&ctx, 1u, 8u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "3B strategy 8: 174B (M3 06)");
    check(call_m21_3(&ctx, 0777u, 0u) == MON_SUCCESS && call_m21_3(&ctx, 0u, 0u) == MON_SUCCESS,
          "3B devices 777B and 0: normal return, the device is not looked at (M3 07, 08)");
    check(call_m21_3(&ctx, 1u, 9u) == MON_ERROR && ctx.halt_requested,
          "3B strategy 9: not measured, stops by name");
}

/* M23: 221B CreateFile as SINTRAN III (nd-lang tests/moncall M221). The name descriptor
 * at 0x108 (characters at 0x200), StartAddress at 0x300, NoOfPages at 0x304. */
static MonResult call_m23_221(MonContext* ctx, const char* name, uint32_t start, uint32_t pages) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    put_sintran_string(0x200, name);
    mock_write_word(NULL, 0x108, (uint32_t)strlen(name));
    mock_write_word(NULL, 0x10C, 0x200);
    mock_write_word(NULL, 0x300, start);
    mock_write_word(NULL, 0x304, pages);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x108;
    ctx->arg_addresses[1] = 0x300;
    ctx->arg_addresses[2] = 0x304;
    ctx->mon_number = 0221u;
    return mon_dispatch(ctx);
}

/* M23: 50B OpenFile and 221B CreateFile as SINTRAN III (nd-lang tests/moncall M50 and M221,
 * SINTRAN III VSX/500 L on nd100x, ND-500 and ND-100, twice on two boots). */
/* ---- 50B from an ND-100 program: X the name, A the default type, T the access code ---------- */
static uint16_t m50_mem[4096];
static uint16_t m50_read(void* cpu, uint16_t a) { (void)cpu; return m50_mem[a & 07777u]; }
static void m50_write(void* cpu, uint16_t a, uint16_t v) { (void)cpu; m50_mem[a & 07777u] = v; }

/* 76B size 0, and 1B on a file opened for random read (nd-lang probe M18C on lane 2, 2026-12-23, ndmonlib BUGS M18):
 * 76B 20B words then 117B block 1 read word 20B; 76B 0 took the skip return, and 117B block 1 then read word 0, so
 * size 0 is in force (every block starts at byte 0). 1B on the file opened with access 3: P+1 with 124B, twice. */
/* 236B SetPermanentOpen from an ND-100 program, measured on lane 2 (probes MHPOA and MHPOB, ndmonlib BUGS M215): an
 * open file is marked and the call skips; 43B -1 and the program's end leave it open and close a file not marked;
 * 77B (no file) and 1 (the terminal) skip with nothing done; -2 closes the marked file too (FCL1 070003B). */
static void test_236B_set_permanent_open(void) {
    printf("== 236B SetPermanentOpen, ND-100 form (M215) ==\n");
    make_file("MHP-A.DATA", 0);   /* made with CREATE-FILE before the probe on lane 2 */
    make_file("MHP-B.DATA", 0);
    const int fa = mon_file_open_ex("MHP-A", "DATA", 0, 0);
    const int fb = mon_file_open_ex("MHP-B", "DATA", 0, 0);
    check(fa > 0 && fb > 0, "236B: two files open (MHPOA cases a and f)");
    MonContext ctx;
    MonArgs_236B a;
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = fa;
    check(mon_work_236B_SetPermanentOpen(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested,
          "236B on an open file: success (MHPOA case b)");
    memset(&ctx, 0, sizeof ctx);
    check(mon_work_236B_SetPermanentOpen(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested,
          "236B on it again: success (case c)");
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = 077;
    check(mon_work_236B_SetPermanentOpen(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested,
          "236B 77B, no file: success, nothing done (case d)");
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = 1;
    check(mon_work_236B_SetPermanentOpen(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested,
          "236B 1, the terminal: success, nothing done (case e)");
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = 0400;
    (void)mon_work_236B_SetPermanentOpen(&ctx, &a);
    check(ctx.halt_requested, "236B 400B, not measured: stops by name");
    mon_file_table_close_all_but_scratch(NULL);
    const OpenFileEntry* ea = mon_file_table_get(fa);
    const OpenFileEntry* eb = mon_file_table_get(fb);
    check(ea && ea->in_use && eb && !eb->in_use,
          "43B -1 / program end: the marked file stays open, the other is closed (cases g h i, j k)");
    mon_file_table_close_all_for_exit(NULL);
    ea = mon_file_table_get(fa);
    check(ea && !ea->in_use, "43B -2: the marked file is closed too (FCL1 070003B: only -1 skips it)");
}

/* 251B CopyPage from an ND-100 program (nd-lang probe CPDLB, MON lane low's boot 23, 2026-12-25, WSL ~/mlow-keep/b23-*;
 * carve COPAG, NDInsight 391aa710): T the source ZQSRB (3 pages, opened for read), A the destination ZQDSB (new), D a
 * buffer, X the address of the double word 0,0. Back at P+2 (the source's end) with A 3, T 0, X 3 (the page after the
 * last copied), D as loaded; ZQDSB then read back all 3 pages of ZQSRB. The buffer at D is not written here: what it
 * holds after the call is not measured (BUGS M219). The ND-500 entries of 251B and 272B stop by name. */
extern MonResult mon_251B_CopyPage(MonContext* ctx);   /* the ND-500 entries (mon_registry.c) */
extern MonResult mon_272B_DeletePage(MonContext* ctx);
/* 252B BackupClose, ND-100 form (nd-lang probes CPDLA, MON lane low's boot 3, cases 10 and 11, and M252C, boot 35,
 * case 04, on lane 2): T a file open for write, A 0 or 1: skip, A and T as loaded, the file closed. A number that is
 * no open file is not measured and stops by name; so does the ND-500 entry. */
extern MonResult mon_252B_BackupClose(MonContext* ctx);   /* the ND-500 entry (mon_registry.c) */
static void test_nd100_252B_backup_close(void) {
    printf("== 252B BackupClose, ND-100 form (CPDLA, M252C) ==\n");
    static const uint16_t flags[] = {0, 1};
    for (int k = 0; k < 2; k++) {
        make_file(k == 0 ? "ZQBC0.DATA" : "ZQBC1.DATA", 0);
        const int fd = mon_file_open_ex(k == 0 ? "ZQBC0" : "ZQBC1", "DATA", 2, 0);
        MonNd100 c;
        MonContext ctx;
        memset(&c, 0, sizeof c);
        memset(&ctx, 0, sizeof ctx);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.t = (uint16_t)fd;
        c.a = flags[k];
        c.d = 1;
        c.x = 076;
        ctx.mon_number = 0252;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        const OpenFileEntry* e = mon_file_table_get(fd);
        check(fd > 0 && r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == flags[k] &&
                  c.t == (uint16_t)fd && c.d == 1 && c.x == 076 && (e == NULL || !e->in_use),
              k == 0 ? "252B T the file, A 0: skip, A 0, T kept, the file closed (CPDLA 10, M252C 04)"
                     : "252B T the file, A 1: skip, A 1, T kept, the file closed (CPDLA 11)");
    }
    {
        MonNd100 c;
        MonContext ctx;
        memset(&c, 0, sizeof c);
        memset(&ctx, 0, sizeof ctx);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.t = 0150;
        ctx.mon_number = 0252;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(ctx.halt_requested && strstr(ctx.halt_reason, "252B") != NULL,
              "252B with a number that is no open file: not measured, stops by name");
        memset(&ctx, 0, sizeof ctx);
        (void)mon_252B_BackupClose(&ctx);
        check(ctx.halt_requested && strstr(ctx.halt_reason, "ND-500") != NULL,
              "252B from an ND-500 program: no ND-500 form, stops by name");
    }
}

/* 272B DeletePage, ND-100 form (nd-lang probe M272D, MON lane low's boot 40, on lane 2; carve DELPG): T the file, A and
 * X the addresses of the first and the last page as double words. A number that is no open file: 132B at P+1 (case
 * 03); a last page before the first: 174B at P+1 (case 04). The delete itself (case 02: skip, A 0, D 1, 2 pages, the
 * byte count kept) cannot be kept in ndmonlib's files, whose byte count is the host file's size: it stops by name. */
static int dp_call(uint16_t t, uint32_t first, uint32_t last, MonContext* ctx, MonNd100* c) {
    for (int i = 0; i < 4096; i++) m50_mem[i] = 0;
    m50_mem[0100] = (uint16_t)(first >> 16);
    m50_mem[0101] = (uint16_t)first;
    m50_mem[0102] = (uint16_t)(last >> 16);
    m50_mem[0103] = (uint16_t)last;
    memset(c, 0, sizeof *c);
    memset(ctx, 0, sizeof *ctx);
    c->read_word = m50_read;
    c->write_word = m50_write;
    c->skip = -1;
    c->t = t;
    c->a = 0100;
    c->x = 0102;
    c->d = 0;
    ctx->mon_number = 0272;
    return (int)mon_nd100_dispatch(ctx, c);
}
static void test_nd100_272B_delete_page(void) {
    printf("== 272B DeletePage, ND-100 form (M272D) ==\n");
    MonContext ctx;
    MonNd100 c;
    (void)dp_call(0150, 0, 0, &ctx, &c);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0132,
          "272B with a number that is no open file: 132B at P+1 (M272D 03)");
    make_file("ZQDPA.DATA", 6144);
    const int fd = mon_file_open_ex("ZQDPA", "DATA", 2, 0);
    (void)dp_call((uint16_t)fd, 1, 0, &ctx, &c);
    check(fd > 0 && !ctx.halt_requested && c.skip == 0 && c.a == 0174,
          "272B with the last page before the first: 174B at P+1 (M272D 04)");
    (void)dp_call((uint16_t)fd, 2, 2, &ctx, &c);
    check(ctx.halt_requested && strstr(ctx.halt_reason, "272B") != NULL,
          "272B of the last page: the byte count cannot be kept, stops by name (M272D 02)");
    mon_file_table_close_all_for_exit(NULL);
    check(size_of("ZQDPA.DATA") == 6144, "272B: the stop leaves the file as it was");
}

static void test_nd100_251B_copy_page(void) {
    printf("== 251B CopyPage, ND-100 form (CPDLB) ==\n");
    char path[1024];
    host_path_of(path, sizeof path, "ZQSRB.DATA");
    FILE* f = fopen(path, "wb");
    for (int b = 0; f && b < 12; b++)
        for (int w = 0; w < 256; w++) { fputc(0125, f); fputc(b, f); }   /* every word of block n 052500B + n */
    if (f) fclose(f);
    make_file("ZQDSB.DATA", 0);
    const int fs = mon_file_open_ex("ZQSRB", "DATA", 3, 0);
    const int fd = mon_file_open_ex("ZQDSB", "DATA", 2, 0);
    check(fs > 0 && fd > 0, "251B: source opened for read, destination for write (CPDLB 01-04)");
    MonContext ctx;
    MonArgs_251B a;
    memset(&ctx, 0, sizeof ctx);
    memset(&a, 0, sizeof a);
    a.SourceFile = (uint32_t)fs;
    a.DestFile = (uint32_t)fd;
    a.Buffer = 01677u;
    a.FirstPage = 0;
    check(mon_work_251B_CopyPage(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested && a.Skip == 1 && a.Status == 3 &&
              a.PageHigh == 0 && a.PageLow == 3,
          "251B from page 0: P+2, A 3, T 0, X 3 (CPDLB 05)");
    mon_file_table_close_all_for_exit(NULL);
    check(size_of("ZQDSB.DATA") == 6144, "251B: the destination holds the source's 3 pages");
    char dpath[1024];
    host_path_of(dpath, sizeof dpath, "ZQDSB.DATA");
    FILE* g = fopen(dpath, "rb");
    int same = g != NULL;
    for (int b = 0; g && b < 12 && same; b++)
        for (int w = 0; w < 256 && same; w++) same = fgetc(g) == 0125 && fgetc(g) == b;
    if (g) fclose(g);
    check(same, "251B: block n of the destination reads 052500B + n (CPDLB 05 read-back)");
    /* The buffer at D after the call (MON lane low's boot 28, probe CPDLX = CPDLB linked fresh, WSL
     * ~/mlow-keep/b28-dump272.bin): BUFC filled with 031463B before 251B still held 031463B in all 1024 words at the
     * next MON, in I and D space. So 251B leaves the caller's buffer as it was. */
    make_file("ZQDSC.DATA", 0);
    const int fs2 = mon_file_open_ex("ZQSRB", "DATA", 3, 0);
    const int fd2 = mon_file_open_ex("ZQDSC", "DATA", 2, 0);
    for (int i = 0; i < 4096; i++) m50_mem[i] = 0;
    for (int i = 0; i < 1024; i++) m50_mem[01677 + i] = 031463u;
    MonNd100 c;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.t = (uint16_t)fs2;
    c.a = (uint16_t)fd2;
    c.d = 01677u;
    c.x = 0;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0251;
    const MonResult r2 = mon_nd100_dispatch(&ctx, &c);
    int kept = 1;
    for (int i = 0; i < 1024; i++) kept = kept && m50_mem[01677 + i] == 031463u;
    check(fs2 > 0 && fd2 > 0 && r2 == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && kept,
          "251B: the buffer at D still holds 031463B in all 1024 words after the call (CPDLX, boot 28)");
    mon_file_table_close_all_for_exit(NULL);
    memset(&ctx, 0, sizeof ctx);
    (void)mon_251B_CopyPage(&ctx);
    check(ctx.halt_requested, "251B from an ND-500 program: not measured, stops by name (not error -1)");
    memset(&ctx, 0, sizeof ctx);
    (void)mon_272B_DeletePage(&ctx);
    check(ctx.halt_requested, "272B from an ND-500 program: not measured, stops by name (not error -1)");
}

/* 50B of "(:)NAME" (the NOTIS lane, RG install, lane 2 run ~/notis-lane/l2/nrg1, call at 103325B):
 * (:)INST-RG-100-C:PROG, not there, gave P+1 with A 56B (NO SUCH FILE NAME) and the install went on. "(:)" is the
 * logged-in user's own directory (mon_path.c, L07 carve SEPOB). A file that is there is opened, as by its plain name
 * (the same rule 70B DELETE-FILE (:)NAME follows, lane B). */
static void test_50B_colon_own_directory(void) {
    printf("== 50B (:)NAME ==\n");
    check(mon_file_open_ex("(:)M50NOSUCH", "PROG", 0, 0) == -MON_ERR_NO_SUCH_FILE_NAME,
          "50B (:)M50NOSUCH:PROG, not there: NO SUCH FILE NAME (lane 2, RG install)");
    make_file("M50COL.DATA", 16);
    const int fn = mon_file_open_ex("(:)M50COL", "DATA", 0, 0);
    check(fn > 0, "50B (:)M50COL:DATA: the own file opened");
    if (fn > 0) mon_file_close(fn);
}

static void test_m18c_76B_size_0_1B_access_3(void) {
    printf("== 76B size 0, 1B on access 3 (probe M18C) ==\n");
    make_file("M18CD.DATA", 128);
    MonContext ctx;
    MonNd100 c;
    int fn = mon_file_open_ex("M18CD", "DATA", 2, 0);
    check(fn > 0, "M18C: access 2");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = (uint16_t)fn; c.a = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 076;
    const OpenFileEntry* e = mon_file_table_get(fn);
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && e && e->block_size == 0,
          "M18C 06: 76B 0, the skip return, block size 0 in force (07: block 1 read from byte 0)");
    mon_file_close(fn);
    fn = mon_file_open_ex("M18CD", "DATA", 3, 0);
    check(fn > 0, "M18C 12: access 3");
    for (int k = 0; k < 2; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = (uint16_t)fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0124,
              "M18C 13, 14: 1B on a file opened for random read: P+1, 124B");
    }
    mon_file_close(fn);
}

/* 62B after a sequential-write open (access 0) of a file that holds bytes: 0, before anything is written and after
 * the close (nd-lang probe MOWZ on lane 2, 2026-12-23, ndmonlib BUGS M16): ten bytes written, then access 1 gave 12B
 * bytes; access 0 gave 0 at once; access 1 and 2 after it gave 0 too. */
static void test_62B_after_sequential_write_open(void) {
    printf("== 62B after a sequential-write open (probe MOWZ) ==\n");
    make_file("MOWZD.DATA", 10);
    MonContext ctx;
    MonNd100 c;
    int fn = mon_file_open_ex("MOWZD", "DATA", 1, 0);
    check(fn > 0, "MOWZ 02: access 1");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = (uint16_t)fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 012,
          "MOWZ 02: 62B 12B bytes");
    mon_file_close(fn);
    fn = mon_file_open_ex("MOWZD", "DATA", 0, 0);
    check(fn > 0, "MOWZ 03: access 0");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = (uint16_t)fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0,
          "MOWZ 03: 62B after the access-0 open, nothing written: 0 bytes");
    mon_file_close(fn);
    fn = mon_file_open_ex("MOWZD", "DATA", 1, 0);
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = (uint16_t)fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
    check(fn > 0 && mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0,
          "MOWZ 04: access 1 after it: 0 bytes");
    mon_file_close(fn);
}
/* the starter the 70B ND-100 test registers (mon_set_start_program) */
static int m70_answer;
static char m70_name[64], m70_args[96];
static int m70_start(const char* name, const char* args) {
    snprintf(m70_name, sizeof m70_name, "%s", name);
    snprintf(m70_args, sizeof m70_args, "%s", args);
    return m70_answer;
}

static void m50_text(uint16_t at, const char* s) {   /* MAC text: two bytes a word, left first */
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i += 2)
        m50_mem[at + i / 2] = (uint16_t)(((uint8_t)s[i] << 8) | (i + 1 < n ? (uint8_t)s[i + 1] : 0u));
}
static MonResult nd100_open(MonContext* ctx, MonNd100* c, const char* name, const char* type, uint16_t access) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    memset(m50_mem, 0, sizeof m50_mem);
    if (name) { m50_text(0100, name); c->x = 0100; }
    m50_text(0200, type); c->a = 0200;
    c->t = access; c->d = 0123456;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 050;
    return mon_nd100_dispatch(ctx, c);
}

/* 35B OutNumber from an ND-100 program: T the format, A the number (nd-lang probe ON35N on
 * lane 2, docs/measurements/moncall-35b-nd100-2026-12-11.md). Format 8: a blank, the 16 bits
 * without sign in 6 octal digits right-aligned with blanks, B. Format 10: a blank, a minus or
 * a blank, the value without sign in 5 decimal digits right-aligned with blanks. Every other
 * format measured (16, 2, 0, 1, 3, 7, 9, 17) printed nothing. Back at P+1. */
static const char* nd100_outnumber(MonContext* ctx, MonNd100* c, uint16_t format, uint16_t number) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->t = format; c->a = number; c->d = 0123456;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 035;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    (void)mon_nd100_dispatch(ctx, c);
    mon_file_table_set_console(NULL);
    return out_text;
}

static void test_outnumber_35B_nd100(void) {
    MonContext ctx;
    MonNd100 c;
    printf("== 35B OutNumber from the ND-100 (probe ON35N) ==\n");
    check(strcmp(nd100_outnumber(&ctx, &c, 8u, 42u), "     52B") == 0 && !ctx.halt_requested && c.skip == 0,
          "format 8, 42: '     52B', back at P+1");
    check(strcmp(nd100_outnumber(&ctx, &c, 10u, 42u), "     42") == 0, "format 10, 42: '     42'");
    check(strcmp(nd100_outnumber(&ctx, &c, 8u, 0177777u), " 177777B") == 0, "format 8, -1: ' 177777B'");
    check(strcmp(nd100_outnumber(&ctx, &c, 10u, 0177777u), " -    1") == 0, "format 10, -1: ' -    1'");
    check(strcmp(nd100_outnumber(&ctx, &c, 10u, 0u), "      0") == 0, "format 10, 0");
    check(strcmp(nd100_outnumber(&ctx, &c, 10u, 32767u), "  32767") == 0, "format 10, 32767");
    check(strcmp(nd100_outnumber(&ctx, &c, 10u, 0100000u), " -32768") == 0, "format 10, -32768");
    check(strcmp(nd100_outnumber(&ctx, &c, 8u, 0100000u), " 100000B") == 0, "format 8, -32768");
    static const uint16_t none[] = {16u, 2u, 0u, 1u, 3u, 7u, 9u, 17u};
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
        char what[64];
        snprintf(what, sizeof what, "format %u prints nothing", (unsigned)none[i]);
        check(strcmp(nd100_outnumber(&ctx, &c, none[i], 5u), "") == 0 && !ctx.halt_requested, what);
    }
}

/* 334B from an ND-100 program for the numbers above 377B in metadata/sintran_334b_texts_high.txt
 * (nd-lang probes MON3H and MON3I on lane 2): the skip return, A as loaded, and in the buffer the
 * bytes SINTRAN wrote, up to and with the apostrophe, or 64 bytes with none. What follows the apostrophe is
 * checked by test_334B_nd100_tails (probes MONH2, MONH3). 7600B (SINTRAN wrote bytes of its own memory) stops by
 * name. */
/* 334B from an ND-100 program: the bytes after the apostrophe (nd-lang probes MONH2 and MONH3 on lane 2, 2026-12-23,
 * the buffer filled with 177777B; 0 and 177777B from MONGA; data metadata/sintran_334b_tails.txt). SINTRAN copies
 * whole words, ((apostrophe index + 1) >> 1) + 1 of them (L07 025-S3IRPIT 107526B-107574B), so 0 to 2 bytes of its
 * text table (014-S3ERRP) follow the apostrophe, and the word after them keeps its 177777B (ndmonlib BUGS M30). */
static void test_334B_nd100_tails(void)
{
    FILE *f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_334b_tails.txt", "r");
    char line[200];
    int seen = 0, same = 0;
    printf("== 334B from the ND-100: the bytes after the apostrophe (probes MONH2, MONH3) ==\n");
    check(f != NULL, "metadata/sintran_334b_tails.txt opens");
    if (!f)
        return;
    while (fgets(line, sizeof line, f))
    {
        MonContext ctx;
        MonNd100 c;
        unsigned tail[2], nt = 0;
        if (line[0] == '#')
            continue;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        const uint16_t no = (uint16_t)strtoul(line, NULL, 8);
        char *p = tab + 1;
        while (*p && *p != '\n' && *p != '\r' && *p != '-' && nt < 2u)
        {
            tail[nt++] = (unsigned)strtoul(p, &p, 8);
            while (*p == ' ')
                p++;
        }
        seen++;
        for (unsigned w = 0; w < 0100; w++)
            m50_mem[0700 + w] = 0177777u;
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = no;
        c.d = 022;
        c.t = 033;
        c.x = 0700;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0334;
        MonResult rr = mon_nd100_dispatch(&ctx, &c);
        int ok = rr == MON_SUCCESS && !ctx.halt_requested && c.skip == 1;
        size_t ap = 0;
        while (ok && ap < 64u)
        {
            const uint16_t w = m50_mem[0700 + ap / 2];
            if (((ap & 1u) ? (w & 0377u) : (w >> 8)) == 047u)
                break;
            ap++;
        }
        if (ap >= 64u)
            ok = 0;
        for (unsigned i = 0; ok && i < nt; i++)
        {
            const size_t at = ap + 1u + i;
            const uint16_t w = m50_mem[0700 + at / 2];
            if (((at & 1u) ? (w & 0377u) : (w >> 8)) != tail[i])
                ok = 0;
        }
        /* whole words: the text, the apostrophe and the tail end on a word, and the next word is not written */
        if (ok && ((ap + 1u + nt) & 1u))
            ok = 0;
        if (ok && m50_mem[0700 + (ap + 1u + nt) / 2] != 0177777u)
            ok = 0;
        if (ok)
            same++;
        else
            printf("  %sB: not as measured\n", line);
    }
    fclose(f);
    check(seen > 1700, "the tail file holds the measured numbers");
    check(same == seen,
          "every number gives the bytes after the apostrophe SINTRAN III wrote, whole words");
}

static void test_334B_nd100_above_377B(void) {
    FILE* f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_334b_texts_high.txt", "r");
    char line[200];
    int seen = 0, same = 0;
    printf("== 334B from the ND-100 above 377B (probes MON3H, MON3I) ==\n");
    check(f != NULL, "metadata/sintran_334b_texts_high.txt opens");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        MonContext ctx;
        MonNd100 c;
        size_t n = strlen(line);
        if (line[0] == '#') continue;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        char* tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        const char* text = tab + 1;
        const size_t len = strlen(text);
        const uint16_t no = (uint16_t)strtoul(line, NULL, 8);
        seen++;
        for (unsigned w = 0; w < 0100; w++) m50_mem[0700 + w] = 0177777u;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = no; c.d = 022; c.t = 033; c.x = 0700;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0334;
        MonResult rr = mon_nd100_dispatch(&ctx, &c);
        int ok = rr == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == no && c.x == 0700;
        for (size_t i = 0; ok && i < len; i++) {
            uint16_t w = m50_mem[0700 + i / 2];
            unsigned b = (i & 1u) ? (w & 0377u) : (w >> 8);
            if (b != (unsigned char)text[i]) ok = 0;
        }
        if (ok) same++;
        else printf("  %sB: not as measured\n", line);
    }
    fclose(f);
    check(seen > 1400, "the data file holds the measured numbers");
    check(same == seen, "every number gives the bytes SINTRAN III wrote (MON3H, MON3I)");
    {
        MonContext ctx;
        MonNd100 c;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 07600; c.x = 0700;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0334;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(ctx.halt_requested, "7600B stops by name (SINTRAN wrote bytes of its own memory)");
    }
}

/* 1B device 0 from an ND-100 program (nd-lang probe MONPN, two runs on lane 2): the rest of
 * the command line from the space after the name, then CR, each byte with even parity in bit 7;
 * with no text after the name, CR at once. */
static MonResult nd100_inbt0(MonContext* ctx, MonNd100* c) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->t = 0;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 01;
    return mon_nd100_dispatch(ctx, c);
}

/* mon_ensure_scratch_file: the scratch file is 100B at each program start, opened again after
 * a program's end has closed it. */
static void test_ensure_scratch(void) {
    printf("== the scratch file 100B before each program ==\n");
    int keep = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    mon_file_table_init();
    check(mon_ensure_scratch_file() == 64, "not open: opened as 100B");
    check(mon_ensure_scratch_file() == 64, "already open: 100B, nothing opened again");
    mon_file_table_init();
    check(mon_file_table_get(64) == NULL || !mon_file_table_get(64)->in_use, "after a reset 100B is closed");
    check(mon_ensure_scratch_file() == 64, "opened again as 100B");
    mon_config_set_auto_scratch_64(0);
    mon_file_table_init();
    check(mon_ensure_scratch_file() == -1, "not configured: nothing opened");
    mon_config_set_auto_scratch_64(keep);
    mon_file_table_init();
}

/* A program that closes the terminal's scratch file itself (43B with 100B): lane 2, MON lane low's boot 1
 * (nd-lang tools/image/lane2-commands/MLB1.cmds, probe MSCL; transcript kept in WSL ~/mlow-b1/run):
 * 43B on 100B gave the skip return, then 62B on 100B gave 132B NO FILE OPEN WITH THIS NUMBER, and
 * @LIST-OPEN-FILES after the program listed no file. It stayed closed for the rest of that log-in: the
 * next program (MONSC) got 132B on 100B, and RT-LOADER answered "NO SCRATCH FILE OPENED WITH FILE NO. 100".
 * A new log-in opens it again (FILE-STATISTICS of SCRATCH01: OPENED 145, 146, 147, 148 TIMES, one more at
 * each log-in, the same across the programs of one log-in). */
static void test_scratch_closed_by_program_stays_closed(void) {
    MonContext ctx;
    printf("== a program closes 100B with 43B: closed for the rest of the log-in ==\n");
    int keep = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    mon_file_table_reset();
    check(mon_ensure_scratch_file() == 0100, "100B opened before the program");
    memset(&ctx, 0, sizeof ctx);
    MonArgs_43B a;
    memset(&a, 0, sizeof a);
    a.FileNumber = 0100;
    check(mon_work_43B_CloseFile(&ctx, &a) == MON_SUCCESS, "43B on 100B: the normal return");
    check(mon_file_table_get(0100) == NULL || !mon_file_table_get(0100)->in_use, "100B is closed");
    mon_file_table_close_all_for_exit(NULL);   /* MON 0B: the program ends */
    check(mon_ensure_scratch_file() == -1, "the next program of the log-in: 100B not opened again (MSCL, then MONSC 132B)");
    check(mon_file_table_get(0100) == NULL || !mon_file_table_get(0100)->in_use, "100B still closed");
    mon_session_logout();
    check(mon_ensure_scratch_file() == 0100, "the next log-in: 100B opened again");
    mon_file_table_close_all_for_exit(NULL);
    check(mon_ensure_scratch_file() == 0100, "and for each program of that log-in");
    mon_config_set_auto_scratch_64(keep);
    mon_file_table_reset();
}

/* 27B GetRTDescr from an ND-100 program (nd-lang probe MONRA on lane 2; PLANC-100-A-I01 and
 * -B-I01, nd-lang docs/measurements/nd100-compilers-shell-2026-11-30.md section 16): A the list
 * (address of RTProgram, the buffer); back at P+1, A the connected devices. The core keeps RSEGM
 * (0) of the terminal's background RT description; U20 gets it, U21 the constant 0, and every
 * word from state the core does not keep is left as it was (BUGS.md M43). */
/* Page table 2 for the 27B test after MON 33B: read_list_word and write_list_word go here when c27_hook is set. */
static uint16_t c27_alt[01000];
static int c27_hook;
static uint16_t c27_alt_read(void *cpu, uint16_t a)
{
    (void)cpu;
    return a < 01000u ? c27_alt[a] : 0;
}
static void c27_alt_write(void *cpu, uint16_t a, uint16_t v)
{
    (void)cpu;
    if (a < 01000u)
        c27_alt[a] = v;
}

static MonResult nd100_rtdsc(MonContext* ctx, MonNd100* c, uint16_t rt_address) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    if (c27_hook)
    {
        c->read_list_word = c27_alt_read;
        c->write_list_word = c27_alt_write;
    }
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = rt_address;      /* RTProgram */
    m50_mem[0100] = 0300;            /* the list: address of RTProgram, */
    m50_mem[0101] = 0400;            /*           the buffer */
    for (unsigned i = 0; i < 29u; i++) m50_mem[0400 + i] = 052525u;
    c->a = 0100; c->d = 01111; c->t = 02222; c->x = 03333;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 027;
    return mon_nd100_dispatch(ctx, c);
}

/* 220B DirectOpen from an ND-100 program: the register form of 50B (X the name, A the default
 * type, T the access code; the number in A on the skip return). SINTRAN III enters one shared
 * OPEN body from DOPEN and from OPFIL (50B) (NDInsight L07 carve mon-analysis/220B-DirectOpen),
 * and on lane 2 220B answered as 50B (nd-lang probe G220). For SYSTEM and RT the manual gives
 * the owner's rights: on SYSTEM's own file those are its own; another user's file was not
 * measured and stops by name. */
static void make_user_file(const char* user, const char* name);
static void test_nd100_220B(void) {
    MonContext ctx; MonNd100 c;
    char sysdir[600];
    printf("== 220B DirectOpen, ND-100 form ==\n");
    snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
    mkdir(sysdir, 0700);
    mon_config_set_current_user("SYSTEM");
    nd100_open(&ctx, &c, "\"M220-A\"'", "DATA'", 0);
    const uint16_t fa = c.a;
    check(c.skip == 1 && fa >= 0100, "ND-100 50B makes M220-A:DATA for SYSTEM");
    mon_file_close((int)fa);
    memset(&ctx, 0, sizeof ctx);
    nd100_open(&ctx, &c, "M220-A'", "DATA'", 1);
    mon_file_close((int)c.a);
    c.skip = -1; c.t = 1; c.d = 0123456; c.a = 0200; c.x = 0100;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0220;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1
              && c.a >= 0100 && c.d == 0123456 && c.t == 1,
          "ND-100 220B SYSTEM's own file, access 1: skip, the file number in A (as 50B)");
    mon_file_close((int)c.a);
    c.skip = -1; c.t = 1; c.a = 0200; c.x = 0100;
    m50_text(0100, "M220-NONE'");
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0220;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 056,
          "ND-100 220B a file that does not exist: P+1, 056B in A (as 50B)");
    /* Another user's files, as nd-lang probe MONDA on lane 2 (SYSTEM, user RT and an RT program
     * gave the same answers; docs/measurements/moncall-220b-other-user-2026-12-10.md): 220B takes
     * the file's own tier, 50B the public tier. H2F own RW public N, H2G own N public R, H2N all
     * N. Each case: MON number, file, access code, 1 opened (skip) or the error number. */
    static const struct { uint16_t mon; const char* name; uint16_t acc; uint16_t want; } dc[] = {
        {0220, "(OTHER)H2F'", 1, 1},     {050, "(OTHER)H2F'", 1, 0111},  /* A B */
        {0220, "(OTHER)H2F'", 0, 1},     {050, "(OTHER)H2F'", 0, 0106},  /* C D */
        {0220, "(OTHER)H2G'", 1, 0111},  {050, "(OTHER)H2G'", 1, 1},     /* E F */
        {0220, "(OTHER)H2G'", 0, 0106},  {050, "(OTHER)H2G'", 0, 0106},  /* G H */
        {0220, "(OTHER)H2N'", 1, 0111},  {050, "(OTHER)H2N'", 1, 0111},  /* I J */
        {0220, "(OTHER)H2F'", 2, 1},     {0220, "(OTHER)H2F'", 5, 0110}, /* K L */
    };
    static const char* const users[2] = {"SYSTEM", "RT"};
    char hp[700], why[256];
    make_user_file("OTHER", "H2F.DATA");
    make_user_file("OTHER", "H2G.DATA");
    make_user_file("OTHER", "H2N.DATA");
    snprintf(hp, sizeof hp, "%s/OTHER/H2F.DATA", root);
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, MON_RIGHT_R | MON_RIGHT_W), why, sizeof why) == 0,
          "OTHER's H2F:DATA public N friend N own RW");
    snprintf(hp, sizeof hp, "%s/OTHER/H2G.DATA", root);
    check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_R, 0, 0), why, sizeof why) == 0,
          "OTHER's H2G:DATA public R friend N own N");
    snprintf(hp, sizeof hp, "%s/OTHER/H2N.DATA", root);
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, 0), why, sizeof why) == 0,
          "OTHER's H2N:DATA all N");
    for (int u = 0; u < 2; u++) {
        mon_config_set_current_user(users[u]);
        for (size_t i = 0; i < sizeof dc / sizeof dc[0]; i++) {
            char msg[160];
            memset(m50_mem, 0, sizeof m50_mem);
            memset(&c, 0, sizeof c);
            c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            m50_text(0100, dc[i].name); c.x = 0100;
            m50_text(0200, "DATA'"); c.a = 0200;
            c.t = dc[i].acc; c.d = 0123456;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = dc[i].mon;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            snprintf(msg, sizeof msg, "ND-100 %s %03oB %s access %u: %s (MONDA %c)", users[u],
                     (unsigned)dc[i].mon, dc[i].name, (unsigned)dc[i].acc,
                     dc[i].want == 1 ? "opened" : "refused", (char)('A' + i));
            if (dc[i].want == 1) {
                check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a >= 0100, msg);
                if (c.skip == 1) mon_file_close((int)c.a);
            } else {
                check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == dc[i].want, msg);
            }
        }
    }
    /* The owner on its own files, as nd-lang probe MONDA run as LANE2 on lane 2 (command file DOP2,
     * 2026-12-22): 220B answered exactly as 50B, the own tier for both (manual: for other users 220B
     * is 50B). Same order as above, A to L. */
    static const uint16_t own[] = {1, 1, 1, 1, 0111, 0111, 0106, 0106, 0111, 0111, 1, 0110};
    mon_config_set_current_user("OTHER");
    for (size_t i = 0; i < sizeof dc / sizeof dc[0]; i++)
    {
        char msg[160];
        memset(m50_mem, 0, sizeof m50_mem);
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        m50_text(0100, dc[i].name);
        c.x = 0100;
        m50_text(0200, "DATA'");
        c.a = 0200;
        c.t = dc[i].acc;
        c.d = 0123456;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = dc[i].mon;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        snprintf(msg, sizeof msg, "ND-100 the owner %03oB %s access %u: %s (MONDA as LANE2 %c)",
                 (unsigned)dc[i].mon, dc[i].name, (unsigned)dc[i].acc,
                 own[i] == 1 ? "opened" : "refused", (char)('A' + i));
        if (own[i] == 1)
        {
            check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a >= 0100, msg);
            if (c.skip == 1)
                mon_file_close((int)c.a);
        }
        else
        {
            check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == own[i], msg);
        }
    }
    mon_config_set_current_user("TESTUSER");
}

/* One ND-100 220B or 50B on name with access code acc; 1 opened (closed again), the error number
 * in A on P+1, or 0 when the call stopped by name. */
static unsigned nd100_open_case(uint16_t mon, const char* name, uint16_t acc) {
    MonContext ctx; MonNd100 c;
    memset(m50_mem, 0, sizeof m50_mem);
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    m50_text(0100, name); c.x = 0100;
    m50_text(0200, "DATA'"); c.a = 0200;
    c.t = acc; c.d = 0123456;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = mon;
    const MonResult r = mon_nd100_dispatch(&ctx, &c);
    if (ctx.halt_requested) return 0;
    if (r == MON_SUCCESS && c.skip == 1 && c.a >= 0100) {
        mon_file_close((int)c.a);
        return 1;
    }
    return (r == MON_ERROR && c.skip == 0) ? c.a : 07777u;
}

/* 220B with a name that has 0 bytes before the apostrophe, the names DS-BSSEG-D04 gives (nd-lang probe MDSB on
 * lane 2, as SYSTEM, docs/measurements/220b-dsbsseg-lane2-2026-12-17.md): each case P+1 with 021B (ILLEGAL
 * CHARACTER IN PARAMETER) in A, where ndmonlib gave 057B (empty name) and 056B (a name of one "). */
static void test_nd100_220B_zero_bytes(void) {
    printf("== 220B DirectOpen: 0 bytes in the name (probe MDSB) ==\n");
    static const struct { uint16_t w[12]; uint16_t type; uint16_t acc; const char* what; } zc[] = {
        {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 023400}, 023400, 3, "MDSB A: 22 bytes 0, then the apostrophe, T 3"},
        {{021000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 042, 023401}, 023440, 2, "MDSB B: a quote, bytes 0, a quote, T 2"},
        {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 023442, 0}, 023440, 2, "MDSB C: 20 bytes 0, then the apostrophe, T 2"},
        {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 023442, 0}, 023440, 3, "MDSB D: as C, T 3"},
    };
    mon_config_set_current_user("SYSTEM");
    for (size_t i = 0; i < sizeof zc / sizeof zc[0]; i++) {
        MonContext ctx; MonNd100 c;
        memset(m50_mem, 0, sizeof m50_mem);
        for (unsigned w = 0; w < 12; w++) m50_mem[0100 + w] = zc[i].w[w];
        m50_mem[0200] = zc[i].type;
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.x = 0100; c.a = 0200; c.t = zc[i].acc; c.d = 1;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0220;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        const int ok = r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 021 && c.d == 1 &&
                       c.x == 0100 && c.t == zc[i].acc;
        if (!ok) printf("     got r %d skip %d A %o halt %d\n", (int)r, c.skip, c.a, ctx.halt_requested);
        check(ok, zc[i].what);
    }
    /* A 0 byte after other characters (nd-lang probe M2ZN, lane 2, as SYSTEM, with M2ZQ:SYMB there, A the type
     * ':SYMB'', T 2): "M2ZQ" 0 0 ', "M2ZQ" 0 ', "M2" 0 "ZQ" ' and "ABC" 0 ' each gave 021B at P+1, through 220B
     * and through 50B alike. So any 0 byte before the apostrophe is an illegal character. */
    static const struct
    {
        uint16_t w[4];
        const char *what;
    } zn[] = {
        {{046462, 055121, 0, 023400}, "M2ZQ, 0, 0, apostrophe"},
        {{046462, 055121, 000047, 0}, "M2ZQ, 0, apostrophe"},
        {{046462, 000132, 050447, 0}, "M2, 0, ZQ, apostrophe"},
        {{040502, 041400, 023400, 0}, "ABC, 0, apostrophe"},
    };
    make_file("M2ZQ.SYMB", 10); /* a file of that name; the answer comes before any look-up */
    static const uint16_t mons[2] = {0220, 050};
    for (size_t m = 0; m < 2; m++)
        for (size_t i = 0; i < sizeof zn / sizeof zn[0]; i++)
        {
            MonContext ctx;
            MonNd100 c;
            char what[120];
            memset(m50_mem, 0, sizeof m50_mem);
            for (unsigned w = 0; w < 4; w++)
                m50_mem[0100 + w] = zn[i].w[w];
            m50_mem[0200] = 035123;
            m50_mem[0201] = 054515;
            m50_mem[0202] = 041047; /* ':SYMB'' */
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.x = 0100;
            c.a = 0200;
            c.t = 2;
            c.d = 1;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = mons[m];
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            const int ok = r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 021;
            if (!ok)
                printf("     got r %d skip %d A %o halt %d\n", (int)r, c.skip, c.a,
                       ctx.halt_requested);
            snprintf(what, sizeof what, "M2ZN %s: %s gives 021B at P+1",
                     mons[m] == 050 ? "50B" : "220B", zn[i].what);
            check(ok, what);
        }
    /* A comma in a name from an ND-100 program's memory (nd-lang probe MR50C, lane 2, as SYSTEM, A the type 'SYMB'',
     * T 1, D 17B as NOTIS-BG-SW-B02, 2026-12-23, WSL ~/laneB-keep/qmr50c): "LIST-FILES:PLOTG,TERMINAL", "ZZQ,R:SYMB",
     * "ZZQ:SY,MB" and "ZZQ," each gave 021B at P+1, D T as loaded; "ZZQ:SYMB" gave 056B. 220B DirectOpen gets the
     * same by the L07 carve (BUGS.md M156): 220B and 50B share one body, and every mode passes the name through
     * FLPAR (006-S3FS 103176B), whose character loop sends a comma to 021B at 047031B with no skip. */
    static const struct
    {
        uint16_t w[7];
        const char *what;
    } cm[] = {
        {{055132, 050454, 051072, 051531, 046502, 023400, 0}, "ZZQ,R:SYMB"},
        {{055132, 050472, 051531, 026115, 041047, 0, 0}, "ZZQ:SY,MB"},
        {{055132, 050454, 023400, 0, 0, 0, 0}, "ZZQ,"},
    };
    for (size_t i = 0; i < 2u * (sizeof cm / sizeof cm[0]); i++)
    {
        MonContext ctx;
        MonNd100 c;
        char what[120];
        const uint16_t mon = i < sizeof cm / sizeof cm[0] ? 050u : 0220u;
        const size_t ci = i % (sizeof cm / sizeof cm[0]);
        memset(m50_mem, 0, sizeof m50_mem);
        for (unsigned w = 0; w < 7; w++)
            m50_mem[0100 + w] = cm[ci].w[w];
        m50_mem[0200] = 051531;
        m50_mem[0201] = 046502;
        m50_mem[0202] = 023400; /* 'SYMB'' */
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.x = 0100;
        c.a = 0200;
        c.t = 1;
        c.d = 017;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = mon;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        const int ok = r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 021 && c.d == 017 && c.t == 1;
        if (!ok)
            printf("     got r %d skip %d A %o halt %d\n", (int)r, c.skip, c.a, ctx.halt_requested);
        snprintf(what, sizeof what, "MR50C %s: %s gives 021B at P+1", mon == 050u ? "50B" : "220B", cm[ci].what);
        check(ok, what);
    }
    /* 220B with a user part in the name, as SYSTEM (nd-lang probe MR22U, MON lane low's run 8a on lane 2, WSL
     * ~/mlow-keep/b8a-transcript.txt; BUGS.md M156): SYSTEM's ZQP1:SYMB there, A the type 'SYMB'', T 1, D 17B. Each
     * open that skipped gave A 101B, the file number, D T as loaded, and was closed again before the next:
     * 01 (SYSTEM)ZQP1, 02 ZQP1, 04 (PACK-ONE:SYSTEM)ZQP1 and 06 ()ZQP1 opened the file; 03 (QQNOUSER)ZQP1 gave 047B and
     * 05 (A:B:SYSTEM)ZQP1 gave 021B, at P+1. */
    {
        static const struct
        {
            const char *name;
            int skip;
            unsigned a;
        } uc[] = {
            {"(SYSTEM)ZQP1'", 1, 0}, {"ZQP1'", 1, 0}, {"(QQNOUSER)ZQP1'", 0, 047},
            {"(PACK-ONE:SYSTEM)ZQP1'", 1, 0}, {"(A:B:SYSTEM)ZQP1'", 0, 021}, {"()ZQP1'", 1, 0},
        };
        /* SYSTEM's own folder with ZQP1.SYMB in it, and a USERS.JSON naming SYSTEM; both put back as they were. */
        char sysdir[1024], sysfile[1100], ujson[1024];
        snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
        snprintf(sysfile, sizeof sysfile, "%s/ZQP1.SYMB", sysdir);
        snprintf(ujson, sizeof ujson, "%s/" MON_CONFIG_USER_FILE, root);
        const int had_dir = access(sysdir, F_OK) == 0;
        const int had_json = access(ujson, F_OK) == 0;
        if (!had_dir) (void)mkdir(sysdir, 0755);
        if (!had_json)
        {
            FILE *uf = fopen(ujson, "w");
            if (uf)
            {
                fputs("{ \"users\": [\n  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 }\n] }\n", uf);
                fclose(uf);
            }
        }
        mon_config_set_current_user("SYSTEM");
        for (size_t i = 0; i < sizeof uc / sizeof uc[0]; i++)
        {
            MonContext ctx;
            MonNd100 c;
            char what[120];
            mon_file_table_reset();
            FILE *zf = fopen(sysfile, "wb");
            if (zf)
            {
                fputs("xxxxxxxxxx", zf);
                fclose(zf);
            }
            memset(m50_mem, 0, sizeof m50_mem);
            const size_t len = strlen(uc[i].name);
            for (size_t b = 0; b < len; b++)
                m50_mem[0100 + b / 2] |= (uint16_t)((uint8_t)uc[i].name[b] << ((b & 1u) ? 0 : 8));
            m50_mem[0200] = 051531;
            m50_mem[0201] = 046502;
            m50_mem[0202] = 023400; /* 'SYMB'' */
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.x = 0100;
            c.a = 0200;
            c.t = 1;
            c.d = 017;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0220;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            const int ok = uc[i].skip ? (!ctx.halt_requested && c.skip == 1 && c.a >= 0100 && c.a <= 0177 &&
                                         c.d == 017 && c.t == 1)
                                      : (r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == uc[i].a &&
                                         c.d == 017 && c.t == 1);
            if (!ok)
                printf("     got r %d skip %d A %o D %o T %o halt %d %s\n", (int)r, c.skip, c.a, c.d, c.t,
                       ctx.halt_requested, ctx.halt_reason ? ctx.halt_reason : "");
            snprintf(what, sizeof what, "MR22U 220B as SYSTEM: %s", uc[i].name);
            check(ok, what);
        }
        mon_file_table_reset();
        (void)unlink(sysfile);
        if (!had_dir) (void)rmdir(sysdir);
        if (!had_json) (void)unlink(ujson);
    }
    mon_config_set_current_user("TESTUSER");
}

/* 235B ScratchOpen from an ND-100 program (MON lane high probe M235A on lane 2, boot 10, as SYSTEM, 2026-12-25): X
 * "ZQSCR'", A "DATA'", T 2 on a closed file: the skip with A the file number (101B there, 100B being the terminal's
 * scratch file); the same again while it is open: P+1 with 105B; "ZQNOSC'", no such file: P+1 with 056B. */
static MonResult call_235B_nd100(MonNd100* c, const uint16_t* name, unsigned n)
{
    MonContext ctx;
    memset(m50_mem, 0, sizeof m50_mem);
    for (unsigned w = 0; w < n; w++) m50_mem[0100 + w] = name[w];
    m50_mem[0200] = 042101;
    m50_mem[0201] = 052101;
    m50_mem[0202] = 023400; /* 'DATA'' */
    memset(c, 0, sizeof *c);
    c->read_word = m50_read;
    c->write_word = m50_write;
    c->skip = -1;
    c->x = 0100;
    c->a = 0200;
    c->t = 2;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0235;
    const MonResult r = mon_nd100_dispatch(&ctx, c);
    if (ctx.halt_requested) printf("     235B stopped: %s\n", ctx.halt_reason ? ctx.halt_reason : "");
    return ctx.halt_requested ? MON_ERROR : r;
}

static void test_nd100_235B_scratch_open(void)
{
    static const uint16_t zqscr[3] = {055121, 051503, 051047};          /* ZQSCR' */
    static const uint16_t zqnosc[4] = {055121, 047117, 051503, 023400}; /* ZQNOSC' */
    MonNd100 c;
    printf("== 235B ScratchOpen, ND-100 form (M235A) ==\n");
    mon_file_table_reset();
    make_file("ZQSCR.DATA", 0);
    MonResult r = call_235B_nd100(&c, zqscr, 3);
    const uint16_t fno = c.a;
    check(r == MON_SUCCESS && c.skip == 1 && fno >= 0100u && mon_file_table_get(fno) != NULL,
          "235B ZQSCR, access 2: the skip, A the file number (M235A 02)");
    r = call_235B_nd100(&c, zqscr, 3);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0105u, "235B ZQSCR again while open: P+1, A 105B (M235A 04)");
    r = call_235B_nd100(&c, zqnosc, 4);
    check(r == MON_ERROR && c.skip == 0 && c.a == 056u, "235B ZQNOSC, no such file: P+1, A 056B (M235A 07)");
    if (fno >= 0100u) (void)mon_file_close((int)fno);
    mon_file_table_reset();
}

/* The two cases of BUGS.md M95 that 2d17aec answered without a measurement, measured with nd-lang
 * probe MONDB on lane 2 (docs/measurements/moncall-220b-access-rt-2026-12-10.md). */
static void test_nd100_220B_rt_and_codes(void) {
    printf("== 220B DirectOpen: RT programs, access codes 3, 4, 6 to 9 (probe MONDB) ==\n");
    char hp[700], why[256], msg[200];
    /* 1. RT programs. MONDA (moncall-220b-other-user-2026-12-10.md) and MONDB: an RT program
     * started by SYSTEM or by user RT got the own tier with 220B and user RT's answers with 50B.
     * The files of the 220B test above: H2F own RW public N, H2G own N public R. */
    static const struct { uint16_t mon; const char* name; uint16_t acc; unsigned want; } rc[] = {
        {0220, "(OTHER)H2F'", 1, 1},     {050, "(OTHER)H2F'", 1, 0111},
        {0220, "(OTHER)H2G'", 1, 0111},  {050, "(OTHER)H2G'", 1, 1},
        {0220, "(OTHER)H2F'", 5, 0110},
    };
    static const char* const starters[2] = {"SYSTEM", "RT"};
    MonRtProgram rt;
    memset(&rt, 0, sizeof rt);
    snprintf(rt.name, sizeof rt.name, "MONDB");
    MonSession* s = mon_session();
    MonRtProgram* const rt_before = s->rt_program;
    s->rt_program = &rt;
    /* The session of an RT program has no logged-in user of its own (sintranx nd100.c). */
    mon_config_set_current_user("TESTUSER");
    for (int u = 0; u < 2; u++) {
        snprintf(rt.started_by, sizeof rt.started_by, "%s", starters[u]);
        for (size_t i = 0; i < sizeof rc / sizeof rc[0]; i++) {
            const unsigned got = nd100_open_case(rc[i].mon, rc[i].name, rc[i].acc);
            snprintf(msg, sizeof msg, "ND-100 RT program started by %s: %03oB %s access %u gives %o (got %o)",
                     starters[u], (unsigned)rc[i].mon, rc[i].name, (unsigned)rc[i].acc, rc[i].want, got);
            check(got == rc[i].want, msg);
        }
    }
    /* RT is a command of SYSTEM and RT only (LANE2 got PROTECTED COMMAND): a program another user
     * started was never seen, so 220B stops by name; 50B goes on as user RT. */
    snprintf(rt.started_by, sizeof rt.started_by, "LANE2");
    check(nd100_open_case(0220, "(OTHER)H2F'", 1) == 0,
          "ND-100 220B from an RT program another user started: stops by name");
    check(nd100_open_case(050, "(OTHER)H2G'", 1) == 1,
          "ND-100 50B from that RT program: user RT's answer (public R opened)");
    s->rt_program = rt_before;

    /* 2. Access codes 3, 4, 6, 7, 10B, 11B with the own tier, as SYSTEM with 220B on OTHER's files.
     * K1 indexed own RW, K2 indexed own RWA, K3 contiguous own RW, K4 contiguous own RWAC, K5
     * contiguous own R, K6 contiguous own N public RWAC. */
    static const struct { const char* file; unsigned own, pub; int contiguous; unsigned want[6]; } kc[] = {
        {"K1", MON_RIGHT_R | MON_RIGHT_W, 0, 0, {1, 1, 0112, 0114, 0102, 0113}},
        {"K2", MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A, 0, 0, {1, 1, 0112, 0114, 0102, 1}},
        {"K3", MON_RIGHT_R | MON_RIGHT_W, 0, 1, {1, 1, 0112, 0114, 1, 0113}},
        {"K4", MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C, 0, 1, {1, 1, 1, 1, 1, 1}},
        {"K5", MON_RIGHT_R, 0, 1, {1, 0113, 0112, 0114, 0113, 0113}},
        {"K6", 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C, 1, {0111, 0113, 0112, 0114, 0113, 0113}},
    };
    static const uint16_t codes[6] = {3, 4, 6, 7, 8, 9};
    mon_config_set_current_user("SYSTEM");
    for (size_t f = 0; f < sizeof kc / sizeof kc[0]; f++) {
        char file[32], name[32];
        snprintf(file, sizeof file, "%s.DATA", kc[f].file);
        make_user_file("OTHER", file);
        snprintf(hp, sizeof hp, "%s/OTHER/%s", root, file);
        check(mon_rights_set(hp, MON_RIGHTS_WORD(kc[f].pub, 0, kc[f].own), why, sizeof why) == 0
                  && mon_xat_set_number(hp, MON_XAT_FILE_TYPE_FLAGS_KEY,
                                        kc[f].contiguous ? FILETYPE_CONTIGUOUS : FILETYPE_INDEXED, why,
                                        sizeof why) == 0,
              "OTHER's K file: access word and file kind in the side file");
        snprintf(name, sizeof name, "(OTHER)%s'", kc[f].file);
        for (int k = 0; k < 6; k++) {
            const unsigned got = nd100_open_case(0220, name, codes[k]);
            snprintf(msg, sizeof msg, "ND-100 220B %s access %u gives %o (got %o)", kc[f].file,
                     (unsigned)codes[k], kc[f].want[k], got);
            check(got == kc[f].want[k], msg);
        }
    }
    /* A file whose kind the side file does not say (no flags, a page count): code 10B depends on it,
     * so it stops by name. */
    make_user_file("OTHER", "K7.DATA");
    snprintf(hp, sizeof hp, "%s/OTHER/K7.DATA", root);
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C), why,
                         sizeof why) == 0
              && mon_xat_set_number(hp, MON_XAT_PAGES_IN_FILE_KEY, 2, why, sizeof why) == 0,
          "OTHER's K7:DATA own RWAC, a page count and no file kind");
    check(nd100_open_case(0220, "(OTHER)K7'", 8) == 0, "ND-100 220B access 10B on a file of unknown kind: stops by name");
    check(nd100_open_case(0220, "(OTHER)K7'", 6) == 1, "ND-100 220B access 6 with own RWAC does not look at the kind: opened");
    check(nd100_open_case(0220, "(OTHER)K7'", 9) == 1, "ND-100 220B access 11B needs no file kind: opened");
    mon_config_set_current_user("TESTUSER");
}

static void test_nd100_27B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 27B GetRTDescr, ND-100 form (probe MONRA, PLANC-100-A/B) ==\n");
    mon_program_load(MON_CPU_ND100, "PLANC-100-A-I01:PROG", 0);
    for (int pass = 0; pass < 2; pass++) {
        const uint16_t addr = pass == 0 ? 0u : 023337u;  /* 0 the own program; BAK01 (30B) */
        MonResult r = nd100_rtdsc(&ctx, &c, addr);
        /* D T X as loaded (probe MR27, each register stored alone, lane 2 2026-12-23, WSL ~/laneB-keep/qmr27) */
        check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && c.d == 01111 && c.t == 02222 && c.x == 03333,
              pass == 0 ? "ND-100 27B own program: P+1, A 0 connected devices, D T X as loaded"
                        : "ND-100 27B BAK01 023337B: the same");
        check(m50_mem[0400 + 20] == 0 && m50_mem[0400 + 21] == 0,
              "ND-100 27B: word 20 RSEGM 0 (no reentrant segment), word 21 0");
        /* U18: STATUS bit 0 (5BACKGR) and ACTPRI 045616B of an active BAKnn: 100016B (lane 2, MON lane low q27 run2:
         * BAK01 at C-T: had STATUS 100007B, INIPR and ACTPR 045616B; lane B's NFS-PLACE 27B U18 on terminal 39 was
         * 100016B) */
        check(m50_mem[0400 + 18] == 0100016u, "ND-100 27B: word 18 100016B (background, ACTPRI 045616B)");
        int left = 1;
        for (unsigned i = 0; i < 29u; i++)
            if (i != 18u && i != 20u && i != 21u) left &= m50_mem[0400 + i] == 052525u;
        check(left, "ND-100 27B: words from state the core does not keep, and 23..28, left as they were");
    }
    check(nd100_rtdsc(&ctx, &c, 012345u) == MON_ERROR,
          "ND-100 27B an RT description the core does not keep: stops by name");
    /* After MON 33B the description goes behind page table 2 (nd-lang probe M2RD on lane 2, 2026-12-22: words 0
     * and 25B (U21) 0 there, 27B (U23) kept 2222B there, the own pages kept 1111B; ndmonlib BUGS M183). The list is
     * there too; the own pages keep 052525B. */
    memset(c27_alt, 0, sizeof c27_alt);
    c27_alt[0100] = 0300;
    c27_alt[0101] = 0400;
    for (unsigned i = 0; i < 29u; i++)
        c27_alt[0400 + i] = 02222u;
    c27_hook = 1;
    MonResult r27 = nd100_rtdsc(&ctx, &c, 0u);
    c27_hook = 0;
    check(r27 == MON_SUCCESS && c27_alt[0400 + 20] == 0 && c27_alt[0400 + 21] == 0 &&
              c27_alt[0400 + 23] == 02222u && m50_mem[0400 + 21] == 052525u,
          "ND-100 27B after MON 33B: the description goes behind page table 2, the own pages "
          "untouched (M2RD)");
}

/* 323B from an ND-100 program (nd-lang probe MONSO on lane 2, 2026-12-02): SegmentNo 0 with
 * both areas inside pages 0..200B came back at P+1, A T X as loaded; a first page of 201B
 * stopped the program with ERROR 15. PLANC-100-A-I01 gives (0, 0, 100B, 104B, 23B, 1). */
/* A second memory behind read_list_word: the words the alternative page table maps. */
static uint16_t m50_alt[01000];
static uint16_t m50_alt_read(void* cpu, uint16_t a) {
    (void)cpu;
    return a < 01000u ? m50_alt[a] : 0;
}

static void m50_alt_write(void *cpu, uint16_t a, uint16_t v)
{
    (void)cpu;
    if (a < 01000u)
        m50_alt[a] = v;
}

/* 120B and 117B from a 1-bank ND-100 program after MON 33B (lane B, probe LBWA and UE-INSTALL-C01 at P=103626B on
 * lane 2, 2026-12-22; BUGS.md M183): SINTRAN reads the list, the words it points to and the buffer behind page
 * table 2, the write is taken (P+1, A 0), and 117B puts the read words behind page table 2. Here m50_alt is page
 * table 2 and m50_mem the program's own pages; the list is the installer's: 44B 45B 254B (the buffer address
 * itself) 51B 52B at 53B. */
static void test_page_table_switch_120B(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 120B and 117B after the page-table switch (M183, LBWA, UE-INSTALL-C01) ==\n");
    mon_program_load(MON_CPU_ND100, "PT", 0);
    check(!mon_program()->alternative_page_table, "a program starts on its normal page table");
    const uint16_t fw =
        (uint16_t)(nd100_open(&ctx, &c, "\"PTW-A\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
    check(fw >= 0100, "ND-100 50B PTW-A, access 2");
    mon_program_page_table_switched(true);
    check(mon_program()->alternative_page_table,
          "after 33B the host says: the alternative page table");
    static const uint16_t list[] = {044, 045, 0254, 051, 052};
    memset(m50_alt, 0, sizeof m50_alt);
    for (unsigned i = 0; i < 5u; i++)
    {
        m50_alt[053 + i] = list[i];
        m50_mem[053 + i] = (uint16_t)(0700 + i);
    }
    m50_alt[044] = fw;
    m50_alt[045] = 0;
    m50_alt[051] = 0;
    m50_alt[052] = 4;
    for (unsigned w = 0; w < 4u; w++)
    {
        m50_alt[0254 + w] = 04444;
        m50_mem[0254 + w] = 03333;
    }
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.read_list_word = m50_alt_read;
    c.skip = -1;
    c.a = 053;
    c.d = 0177777;
    c.t = 020254;
    c.x = 053;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0120;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 0 && c.d == 0177777 && c.t == 020254 && c.x == 053,
          "ND-100 120B after 33B: P+1, A 0, D T X as loaded (LBWA, UE-INSTALL-C01)");
    {
        char path[1024];
        unsigned char got[8] = {0};
        host_path_of(path, sizeof path, "PTW-A.DATA");
        FILE *f = fopen(path, "rb");
        const size_t n = f ? fread(got, 1, sizeof got, f) : 0;
        if (f)
            fclose(f);
        check(n == 8 && got[0] == 0x09 && got[1] == 0x24 && got[6] == 0x09 && got[7] == 0x24,
              "ND-100 120B after 33B: the file holds the words behind page table 2 (4444B), not "
              "the own 3333B");
    }
    /* 117B, the same list: the words read go behind page table 2, the own pages are left (LBWA) */
    for (unsigned w = 0; w < 4u; w++)
        m50_alt[0254 + w] = 0;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.read_list_word = m50_alt_read;
    c.write_list_word = m50_alt_write;
    c.skip = -1;
    c.a = 053;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0117;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.a == 0 &&
              m50_alt[0254] == 04444 && m50_alt[0257] == 04444 && m50_mem[0254] == 03333 &&
              m50_mem[0257] == 03333,
          "ND-100 117B after 33B: the words read go behind page table 2, the own pages untouched "
          "(LBWA)");
    mon_file_close(fw);
    mon_program_page_table_switched(false);
    check(!mon_program()->alternative_page_table, "after 34B: the normal page table again");
    mon_program_page_table_switched(true);
    mon_program_load(MON_CPU_ND100, "PT", 0);
    check(!mon_program()->alternative_page_table, "a new program: the normal page table");
}

/* SegmentNo 0 with RSEGM 0 writes the program's swap copy (WSEGX 071134B): a host hook that counts it */
static unsigned splre_swap_writes;
static int splre_swap_write(void* cpu, char* why, size_t why_max) {
    (void)cpu; (void)why; (void)why_max;
    splre_swap_writes++;
    return 0;
}

static MonResult nd100_splre(MonContext* ctx, MonNd100* c, const uint16_t w[6]) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    memset(m50_mem, 0, sizeof m50_mem);
    for (unsigned i = 0; i < 6u; i++) {
        m50_mem[0100 + i] = (uint16_t)(0300 + i);
        m50_mem[0300 + i] = w[i];
    }
    c->a = 0100; c->d = 01111; c->t = 02222; c->x = 03333;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0323;
    ctx->nd100_swap_write = splre_swap_write;
    return mon_nd100_dispatch(ctx, c);
}

/* 205B DEBUG from an ND-100 program (NDInsight L07 carve mon-analysis/205B-Debug; nd-lang
 * docs/measurements/round28-lane2-2026-12-13.md section 1, moncall-331b-205b-nd100-2026-12-10.md
 * section 2, error-device-report-faults-lane2-2026-12-11.md section 3). The page tables are a test
 * array behind the hooks. */
static uint32_t t205_pit[3][64];
static void t205_pit_write(void* cpu, unsigned pit, unsigned page, uint16_t protect, uint32_t phys) {
    (void)cpu;
    t205_pit[pit][page] = ((uint32_t)protect << 16) | phys;
}
static uint32_t t205_pit_read(void* cpu, unsigned pit, unsigned page) {
    (void)cpu;
    return t205_pit[pit][page];
}
static MonResult nd100_debug(MonContext* ctx, MonNd100* c, uint16_t t, bool hooks) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 0; c->d = 0124; c->t = t; c->x = 024;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0205;
    ctx->session = mon_session(); /* the terminal the test serves */
    if (hooks) {
        ctx->nd100_pit_read = t205_pit_read;
        ctx->nd100_pit_write = t205_pit_write;
    }
    return mon_nd100_dispatch(ctx, c);
}

static void test_nd100_205B(void) {
    MonContext ctx; MonNd100 c;
    char text[160], why[200];
    printf("== 205B Debug, ND-100 form (DEBUGGER:PROG, probes MONHB, MONHC, ERDB) ==\n");
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    memset(t205_pit, 0, sizeof t205_pit);
    for (unsigned page = 0; page < 4u; page++) {
        t205_pit[1][page] = (0160000u << 16) | (0100u + page);   /* the program's pages, RPM WPM FPM */
        t205_pit[2][page] = (0160000u << 16) | (0200u + page);
    }
    memset(&ctx, 0, sizeof ctx);
    check(mon_nd100_page_fault(&ctx, 0100100u, 7u, text, sizeof text, why, sizeof why) == 0,
          "ND-100 page fault with no 205B made: not the active-segment routine's (0)");
    MonResult r = nd100_debug(&ctx, &c, 0374u, true);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0 && c.d == 0124 && c.t == 0374u && c.x == 024 &&
              !ctx.halt_requested,
          "ND-100 205B function 374B: P+1, A D T X as loaded, no stop (MONHC)");
    r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0124 && c.t == 0 && c.x == 024 &&
              !ctx.halt_requested,
          "ND-100 205B function 0: P+2, no register changed (round 28: saved P 6 -> 7)");
    int gone = 1;
    for (unsigned page = 0; page < 4u; page++) gone &= ((t205_pit[1][page] >> 16) & 0160000u) == 0u;
    check(gone, "ND-100 205B function 0: the old first segment's pages leave page table 1 (lane 2: no word at 0-37B)");
    check(t205_pit[2][0] == ((0160000u << 16) | 0200u), "ND-100 205B function 0: page table 2 as it was");
    check(mon_program()->debug_act1seg == 01063u, "ND-100 205B function 0: first active segment 1063B (SGNUM 1062B + slot 1)");
    memset(&ctx, 0, sizeof ctx);
    check(mon_nd100_page_fault(&ctx, 0100100u, 7u, text, sizeof text, why, sizeof why) == 1 &&
              strcmp(text, "\n  ERROR 14 AT      7; OUTSIDE SEGMENT BOUNDS\nPAGE NO.:     100") == 0,
          "ND-100 fetch fault on page 100B after 205B function 0: ERROR 14 AT 7, PAGE NO. 100 (DEBUGGER, round 28)");
    check(mon_nd100_page_fault(&ctx, 0100100u, 012u, text, sizeof text, why, sizeof why) == 1 &&
              strcmp(text, "\n  ERROR 14 AT     12; OUTSIDE SEGMENT BOUNDS\nPAGE NO.:     100") == 0,
          "ND-100 the same at 12B: AT     12 (ERDB bytes)");
    /* The error device's block for ERROR 14 (nd-lang docs/measurements/error-device-report-faults-lane2-2026-12-11.md
     * section 3, ERDB on terminal 1; DEBUGGER-F01:BPUN the same, lane 2 M2DBU 2026-12-22): CR LF, ERROR 15B:16B, the
     * date, BAK01 and the address of the fault, then Runtime System, Outside segment bounds and the page, for the
     * host to print after its @ (mon_error_report_take). The last fault's block is the one kept. */
    {
        char rep[400];
        const size_t rn = mon_error_report_take(rep, sizeof rep);
        static const char tail[] =
            " * BAK01.12B\r\n          SINTRAN III Runtime System\r\n"
            "          Outside segment bounds\r\n          Page number...........100B\r\n";
        check(rn > 0 && strncmp(rep, "\r\nERROR   * 15B:16B * ", 22) == 0 && rn > sizeof tail &&
                  strcmp(rep + rn - (sizeof tail - 1u), tail) == 0 &&
                  rn == 22u + 19u + sizeof tail - 1u,
              "ND-100 ERROR 14 after 205B: the error device's block 15B:16B, BAK01.12B, Outside "
              "segment bounds, "
              "Page number...........100B (ERDB)");
        check(mon_error_report_take(rep, sizeof rep) == 0, "the block is given once");
    }
    check(mon_nd100_page_fault(&ctx, 0100102u, 02000u, text, sizeof text, why, sizeof why) == -1 && why[0] != '\0',
          "ND-100 fetch fault on page 102B after 205B function 0: not measured, stops by name");
    check(mon_nd100_page_fault(&ctx, 0000100u, 7u, text, sizeof text, why, sizeof why) == -1,
          "ND-100 data fault on page 100B after 205B function 0: not measured, stops by name");
    r = nd100_debug(&ctx, &c, 3, true);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 205B function 3: not measured, stops by name");
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    check(mon_program()->debug_act1seg == 0, "a new program: no active-segment change");
    r = nd100_debug(&ctx, &c, 0, false);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 205B function 0 on a host without page tables: stops by name");
}

/* 205B function 0 from three terminals. Lane 2 (nd-lang lane2-commands/LB7S.cmds, docs/measurements/
 * lane-b-round7-2026-12-14.md section 3): DEBUGGER on terminal 1 (SYSTEM), then on terminal 39 (LANE2),
 * then again on each: every run ERROR 14 AT 7, PAGE NO. 100, so terminal 39 got a slot of its own while
 * terminal 1's was still taken (NPL GETDSEG: slots 1..MXSDB-1, freed only by RELDSEG, function 5). A
 * third terminal was not measured. */
static void test_nd100_205B_slots(void) {
    MonContext ctx; MonNd100 c;
    printf("== 205B Debug, ND-100 form, slots on two terminals (LB7S) ==\n");
    static MonSession s39, s40;
    mon_session_init(&s39);
    mon_session_init(&s40);
    check(mon_session_add(&s39, 43) == 43 && mon_session_add(&s40, 44) == 44, "terminals 43 and 44");
    s39.logged_in = true;
    s40.logged_in = true;
    check(mon_session_rt(&s39) != NULL && mon_session_rt(&s40) != NULL && mon_session_rt(&s39) != mon_session_rt(&s40),
          "terminals 43 and 44 each have a background RT description of their own");
    for (unsigned page = 0; page < 4u; page++) t205_pit[1][page] = (0160000u << 16) | (0100u + page);
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    MonResult r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested && mon_program()->debug_act1seg == 01063u,
          "ND-100 205B function 0 on terminal 1: slot 1, segment 1063B");
    MonSession* before = mon_session_serve(&s39);
    for (unsigned page = 0; page < 4u; page++) t205_pit[1][page] = (0160000u << 16) | (0100u + page);
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested && mon_program()->debug_act1seg == 01064u,
          "ND-100 205B function 0 on terminal 39 while terminal 1 holds slot 1: slot 2, segment 1064B (LB7S)");
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_SUCCESS && mon_program()->debug_act1seg == 01064u,
          "ND-100 205B function 0 again on terminal 39: its own slot 2 again (LB7S, NPL GETDSEG)");
    (void)mon_session_serve(&s40);
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 205B function 0 on a third terminal: not measured, stops by name");
    (void)mon_session_serve(before);
    mon_program_load(MON_CPU_ND100, "DEBUGGER:PROG", 0);
    r = nd100_debug(&ctx, &c, 0, true);
    check(r == MON_SUCCESS && mon_program()->debug_act1seg == 01063u,
          "ND-100 205B function 0 again on terminal 1: its slot 1 again");
    mon_session_remove(&s40);
    mon_session_remove(&s39);
}

static void test_nd100_323B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 323B SegmentOverlay, ND-100 form (probe MONSO, PLANC-100-A/B) ==\n");
    mon_program_load(MON_CPU_ND100, "PLANC-100-A-I01:PROG", 0);
    static const uint16_t ok[5][6] = {
        { 0, 0, 0100, 0104, 023, 1 }, { 0, 0, 0100, 0104, 023, 0 }, { 0, 0, 0, 0, 0, 0 },
        { 0, 0177, 1, 0, 0, 0 }, { 0, 0, 0101, 0, 0, 0 } };
    int good = 1;
    for (unsigned k = 0; k < 5u; k++)
        good &= nd100_splre(&ctx, &c, ok[k]) == MON_SUCCESS && c.skip == 0 && c.a == 0100 &&
                c.t == 02222 && c.x == 03333;
    check(good, "ND-100 323B SegmentNo 0, areas inside 0..200B: P+1, A T X as loaded (MONSO cases 1-5)");
    check(mon_session_rt(mon_session())->w[MON_RT_RSEGM] == 0, "ND-100 323B: RSEGM 0");
    /* SegmentNo 1 (LEGSEG: A = 1 goes to ERRIL, R15ERRD, 9ERRA #15). Lane 2 (MON lane low boot 68, probe M2E15, MON
     * lane high's M184A row, 2026-12-25): "  ERROR 15 AT      4; ILLEGAL SEGMENT NUMBER", "SEGMENT NO.:       1", an
     * empty line, @, then on the console "ERROR   * 15B:17B * <date> * BAK01.4B", "SINTRAN III Runtime System",
     * "Illegal segment number", "Segment...............1B". The program ends, and ESCAPE stays off until the
     * log-out (boots 68 and 69, ndmonlib BUGS M184). */
    {
        MonSession* sv = mon_session();
        const bool in_was = sv->logged_in;
        sv->logged_in = true;
        mon_set_escape_enabled(1u, true);
        static const uint16_t one[6] = { 1, 0, 1, 0, 0, 0 };
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        memset(m50_mem, 0, sizeof m50_mem);
        for (unsigned i = 0; i < 6u; i++) { m50_mem[0100 + i] = (uint16_t)(0300 + i); m50_mem[0300 + i] = one[i]; }
        c.a = 0100;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0323;
        ctx.nd100_swap_write = splre_swap_write;
        ctx.return_address = 4;
        out_len = 0; out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        const MonResult r1 = mon_nd100_dispatch(&ctx, &c);
        mon_file_table_set_console(NULL);
        /* MON_ERROR: the program has ended; a success would let mon_work_323B_SegmentOverlay turn ESCAPE on */
        check(r1 == MON_ERROR && ctx.program_ended &&
                  strcmp(out_text, "\r\n  ERROR 15 AT      4; ILLEGAL SEGMENT NUMBER\r\nSEGMENT NO.:       1\r\n\r\n") == 0,
              "ND-100 323B SegmentNo 1: ERROR 15 AT 4; ILLEGAL SEGMENT NUMBER / SEGMENT NO.: 1, the program ends (M2E15)");
        check(!mon_get_escape_enabled(1u), "ND-100 323B ERROR 15: ESCAPE stays off after the end (M184A)");
        char rep[512];
        const size_t n = mon_error_report_take(rep, sizeof rep);
        static const char head[] = "\r\nERROR   * 15B:17B * ";
        static const char tail[] = "\r\n          SINTRAN III Runtime System\r\n          Illegal segment number\r\n"
                                   "          Segment...............1B\r\n";
        char bak[24];
        snprintf(bak, sizeof bak, " * BAK%02u.4B", (unsigned)mon_session()->background_no);
        const size_t hl = sizeof head - 1u, bl = strlen(bak), tl = sizeof tail - 1u;
        check(n == hl + 19u + bl + tl && strncmp(rep, head, hl) == 0 && strncmp(rep + hl + 19u, bak, bl) == 0 &&
                  strcmp(rep + n - tl, tail) == 0,
              "ND-100 323B ERROR 15: the error device's report, 15B:17B, BAKnn.4B, Segment...............1B (M2E15)");
        check(mon_session()->last_error.code == 030465u && mon_session()->last_error.rerpr == 4u,
              "ND-100 323B ERROR 15: the next program's 321B function 7 gets \"15\" and the address");
        mon_set_escape_enabled(1u, true);
        sv->logged_in = in_was;
        mon_program_load(MON_CPU_ND100, "PLANC-100-A-I01:PROG", 0);
    }
    static const uint16_t e15[6] = { 0, 0201, 0, 0, 0, 0 };
    check(nd100_splre(&ctx, &c, e15) == MON_ERROR, "ND-100 323B first page 201B: stops (ERROR 15 on lane 2)");
    static const uint16_t seg[6] = { 5, 0, 1, 0, 0, 0 };
    check(nd100_splre(&ctx, &c, seg) == MON_ERROR, "ND-100 323B segment 5: stops by name");
    /* A segment no segment table holds: "ERROR 16 AT 4; SEGMENT NOT LOADED / SEGMENT NO.: 300" on lane 2 (nd-lang probe
     * M2E16, ndmonlib BUGS M184), told apart from ERROR 15 by name */
    static const uint16_t e16[6] = {0300, 0, 1, 0, 0, 0};
    check(nd100_splre(&ctx, &c, e16) == MON_ERROR && ctx.halt_reason != NULL &&
              strstr(ctx.halt_reason, "ERROR 16 SEGMENT NOT LOADED") != NULL,
          "ND-100 323B segment 300B, in no table: ERROR 16 SEGMENT NOT LOADED, by name (M2E16)");
    static const uint16_t big[6] = { 0, 0, 0201, 0, 0, 0 };
    /* CCHLIMS 071027B-071037B in the L07 carve (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/
     * re/segments-ref/025-S3IRPIT/025-S3IRPIT.asm): T is LDT 25 = word 071057B = 000200B, so an end above
     * page 200B is ERROR 15 like a first page above it (ndmonlib BUGS M45). */
    check(nd100_splre(&ctx, &c, big) == MON_ERROR && ctx.halt_reason != NULL &&
              strstr(ctx.halt_reason, "ERROR 15") != NULL,
          "ND-100 323B area end above 200B: ERROR 15 (CCHLIMS, T = 200B)");
    static const uint16_t big2[6] = { 0, 0, 0, 0177, 2, 0 };
    check(nd100_splre(&ctx, &c, big2) == MON_ERROR && ctx.halt_reason != NULL &&
              strstr(ctx.halt_reason, "ERROR 15") != NULL,
          "ND-100 323B area 2 (177B, 2) ends above 200B: ERROR 15");
    static const uint16_t end200[6] = { 0, 0, 0200, 0, 0, 0 };
    check(nd100_splre(&ctx, &c, end200) == MON_SUCCESS && c.skip == 0, "ND-100 323B area (0, 200B): P+1");

    /* The parameter list is read through the list hook when the host gives one: SINTRAN's GET6 reads
     * it with LDA I ,B n and status bit 0 set, so through the alternative page table (L07 resident
     * 000645B-000673B; nd-lang probes ESPLG, ESPLH, ESPLI, docs/measurements/core-round30-2026-12-14.md).
     * Here the list hook's memory holds first page 201B, read_word's memory a good list. */
    (void)nd100_splre(&ctx, &c, ok[2]);
    memset(m50_alt, 0, sizeof m50_alt);
    for (unsigned i = 0; i < 6u; i++) m50_alt[0100 + i] = (uint16_t)(0300 + i);
    m50_alt[0301] = 0201;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.read_list_word = m50_alt_read; c.skip = -1;
    for (unsigned i = 0; i < 6u; i++) { m50_mem[0100 + i] = (uint16_t)(0300 + i); m50_mem[0300 + i] = 0; }
    c.a = 0100;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0323;
    ctx.nd100_swap_write = splre_swap_write;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_reason != NULL &&
              strstr(ctx.halt_reason, "ERROR 15") != NULL,
          "ND-100 323B: the list is read through read_list_word (the alternative page table)");
}

/* 60B N500M from an ND-100 program (nd-lang probes MRVA-MRVG on lane 2, docs/measurements/
 * moncall-60b-104b-users-monb2-2026-12-14.md section 3). The list at 300B: 310B (the function), 311B
 * (the register for 0B). D T X loaded 2 3 4. */
static MonResult nd100_n500m(MonContext* ctx, MonNd100* c, uint16_t func, uint16_t p1) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = 0310; m50_mem[0301] = 0311;
    m50_mem[0310] = func; m50_mem[0311] = p1;
    c->a = 0300; c->d = 2; c->t = 3; c->x = 4;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 060;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    const MonResult r = mon_nd100_dispatch(ctx, c);
    mon_file_table_set_console(NULL);
    return r;
}

/* The list at 300B: 310B (the function), then 320B, 330B, 340B (parameters of two words, the third an area). */
/* What nd100_n500m_list puts in words 2-7 of its second area (0 unless a test sets it). */
static uint16_t m50_p2_fill;

static MonResult nd100_n500m_list(MonContext* ctx, MonNd100* c, uint16_t func, const uint16_t p1[2],
                                  const uint16_t p2[2], uint16_t d, uint16_t t) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = 0310; m50_mem[0301] = 0320; m50_mem[0302] = 0330; m50_mem[0303] = 0340;
    m50_mem[0310] = func;
    m50_mem[0320] = p1[0]; m50_mem[0321] = p1[1]; m50_mem[0330] = p2[0]; m50_mem[0331] = p2[1];
    for (unsigned i = 2; i < 8u; i++) m50_mem[0330 + i] = m50_p2_fill;   /* the rest of the second area */
    for (unsigned i = 0; i < 12u; i++) m50_mem[0340 + i] = 0125252;
    c->a = 0300; c->d = d; c->t = t; c->x = 4;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 060;
    return mon_nd100_dispatch(ctx, c);
}

static int area_untouched(unsigned except) {
    for (unsigned i = 0; i < 12u; i++)
        if (i != except && m50_mem[0340 + i] != 0125252) return 0;
    return 1;
}

static int n500_setting_checks(void) {
    MonContext ctx; MonNd100 c;
    int ok = 1;
    const uint16_t cs0[2] = {0, 0}, cs7777[2] = {0, 07777}, cs1[2] = {0, 1}, nine[2] = {0, 011}, eight[2] = {0, 010};
    char why[120];
    int model = 0; unsigned micro = 0;
    mon_config_get_nd500_machine(&model, &micro);
    ok &= model == 5800 && micro == 11930u;   /* the default: the lane-2 machine */
    /* 23B at cell 0 and 7777B, nine words, as SYSTEM-CONFIG reads: P+2, A D 0, word 6 the microprogram number,
     * no other word written (MRVI: skip, A D 0) */
    ok &= nd100_n500m_list(&ctx, &c, 023, cs0, nine, 011, 4) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 011 &&
          c.t == 4 && m50_mem[0346] == 11930u && area_untouched(6);
    ok &= nd100_n500m_list(&ctx, &c, 023, cs7777, nine, 011, 4) == MON_SUCCESS && c.skip == 1 &&
          m50_mem[0346] == 11930u && area_untouched(6);
    /* another cell, or another count: no word to give, stops by name */
    ok &= nd100_n500m_list(&ctx, &c, 023, cs1, nine, 011, 4) == MON_ERROR && ctx.halt_requested;
    ok &= nd100_n500m_list(&ctx, &c, 023, cs0, eight, 010, 4) == MON_ERROR && ctx.halt_requested;
    /* 170B: CPU type 0 3 and version 000070B 11930 (MRVJ, MRVK); D 7 in, D 7 back (probe MR70, which stores D alone
     * after the call, lane 2 2026-12-23, WSL ~/laneB-keep/qmr70; MRVJ's "D" column was A: it stored with STD) */
    ok &= nd100_n500m_list(&ctx, &c, 0170, cs1, cs1, 7, 7) == MON_SUCCESS && c.skip == 1 &&
          c.a == 0 && c.d == 7 && m50_mem[0320] == 0 && m50_mem[0321] == 3 &&
          m50_mem[0330] == 070 && m50_mem[0331] == 11930u;
    /* 25B at address 0 (SYSTEM-CONFIG's): P+2, A D 0, the area not written (MRVK); another address stops */
    ok &= nd100_n500m_list(&ctx, &c, 025, cs0, cs0, 0, 2) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0 &&
          area_untouched(99) && m50_mem[0330] == 0;
    ok &= nd100_n500m_list(&ctx, &c, 025, cs1, cs0, 0, 2) == MON_ERROR && ctx.halt_requested;
    /* 25B with D 5: D 5 back (M2VKD, D stored alone, lane 2 2026-12-23, nd-lang e6b7880c8) */
    ok &= nd100_n500m_list(&ctx, &c, 025, cs0, cs0, 5, 2) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 5;
    /* another microprogram number: 23B gives it; 170B was measured only with 11930, so it stops */
    ok &= mon_config_set_nd500_machine(5800, 11931u, why, sizeof why) == 0;
    ok &= nd100_n500m_list(&ctx, &c, 023, cs0, nine, 011, 4) == MON_SUCCESS && m50_mem[0346] == 11931u;
    ok &= nd100_n500m_list(&ctx, &c, 0170, cs1, cs1, 7, 7) == MON_ERROR && ctx.halt_requested;
    ok &= mon_config_set_nd500_machine(5900, 11930u, why, sizeof why) == -1 && strstr(why, "5900") != NULL;
    ok &= mon_config_set_nd500_machine(5800, 0u, why, sizeof why) == -1;
    ok &= mon_config_set_nd500_machine(5800, 11930u, why, sizeof why) == 0;
    return ok;
}

static void test_nd100_60B(void) {
    /* 37B (load the control store) and 54B (start the swapper), as ND FORTRAN-500-K02 calls them (ND-500 lane on lane
     * 2, 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md sections 13 and 14): 37B with A the list,
     * D 177777B, T 011077B; 54B with D 0, T 051000B. Both back at P+2 with A 0 and D T X as loaded, the list and its
     * areas not written. Ronny 2026-12-23 (plan page question 60): sintranx emulates the ND-500 at a high level, so
     * both act as done: the control store loaded and the swapper placed, no file read. */
    {
        MonContext c37; MonNd100 r37;
        const uint16_t z[2] = {0, 0};
        MonNd500Cpu* cpu0 = mon_nd500_cpu(0u);
        cpu0->control_store_loaded = false;
        cpu0->swapper_placed = false;
        check(nd100_n500m_list(&c37, &r37, 037, z, z, 0177777, 011077) == MON_SUCCESS && r37.skip == 1 &&
                  r37.a == 0 && r37.d == 0177777 && r37.t == 011077 && r37.x == 4 && area_untouched(99) &&
                  m50_mem[0300] == 0310 && m50_mem[0310] == 037 && cpu0->control_store_loaded,
              "ND-100 60B 37B: P+2, A 0, D T X as loaded, nothing written; the control store loaded");
        check(nd100_n500m_list(&c37, &r37, 054, z, z, 0, 051000) == MON_SUCCESS && r37.skip == 1 && r37.a == 0 &&
                  r37.d == 0 && r37.t == 051000 && r37.x == 4 && area_untouched(99) && cpu0->swapper_placed,
              "ND-100 60B 54B: P+2, A 0, D T X as loaded, nothing written; the swapper placed");
    }
    MonContext ctx; MonNd100 c;
    printf("== 60B N500M, ND-100 form: the ND-500 started state (MRVA-MRVG) ==\n");
    mon_nd500_forget();
    /* A 002007B is EILREG, ILLEGAL REGISTER NUMBER (5P-P2-MON60.NPL line 47), at the first use too (MRVB's :PROG
     * alone under the debugger, qdbg0b-a; MRVB then MR30, qmrvb-b). The 002324B of one lane-2 boot is "PLSWAPPER:
     * Error in linking the pages for SWAPPER:DSEG out of SINTRAN III's memory map" (ND-05.017.01 error table), the
     * swapper's placing failing in that boot: not the call's answer (BUGS M193). */
    check(nd100_n500m(&ctx, &c, 0, 5) == MON_SUCCESS && c.skip == 0 && c.a == 02007 && c.d == 2 &&
              c.t == 3 && c.x == 4 &&
              strcmp(out_text, "\r\n\r\n> Loading Control Store\r\n> Loading Swapper") == 0,
          "60B 0B register 5 as the first ND-500 use: the two load lines, P+1, A 002007B EILREG (qdbg0b-a)");
    check(mon_nd500_cpu(0)->started, "60B: CPU 0 started");
    mon_nd500_forget();
    check(!mon_nd500_cpu(0)->started && mon_nd500_cpu(3) != NULL && mon_nd500_cpu(4) == NULL,
          "a new system: no CPU started; CPUs 0-3 kept");
    /* D 2 in, D 2 back: MRVA's "D 0" was A (it stored with STD); MR70's 15B stored D alone: as loaded (lane 2
     * 2026-12-23, WSL ~/laneB-keep/qmr70) */
    check(nd100_n500m(&ctx, &c, 015, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 2 && c.t == 3 &&
              c.x == 4 && strcmp(out_text, "\r\n") == 0,
          "60B 15B as the first ND-500 use: CR LF, P+2, A 0, D as loaded (MRVA run 1, MR70)");
    check(nd100_n500m(&ctx, &c, 015, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && out_len == 0,
          "60B 15B again: nothing printed, P+2 (MRVC)");
    check(nd100_n500m(&ctx, &c, 016, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 2 && out_len == 0,
          "60B 16B: P+2, A D 0 (MRVA)");
    check(nd100_n500m(&ctx, &c, 016, 0) == MON_SUCCESS && c.skip == 1 && out_len == 0,
          "60B 16B with nothing reserved: P+2 (MRVC)");
    check(nd100_n500m(&ctx, &c, 0, 5) == MON_SUCCESS && c.skip == 0 && c.a == 02007 && c.d == 2 &&
              out_len == 0,
          "60B 0B register 5 after 15B and 16B: P+1, A D 002007B (MRVB run 1)");
    check(nd100_n500m(&ctx, &c, 2, 0) == MON_ERROR && ctx.halt_requested, "60B function 2: not measured, stops by name");
    /* ND-500-MON-J's calls for ND TEST-REAL, ND BM-FILERE-B02 and ND NC-A06 on lane 2 (lane B 2026-12-22, debugger at
     * its MON 60 146256B, WSL ~/laneB-keep/nd60dbg3): 130B PLADOM gave P+1 with A 002113B, 142B DEFINF and 55B SPLAC
     * the skip return with A 0; D T X came back as loaded every time, and no parameter area was written. */
    {
        const uint16_t name[2] = {047103, 0}, zero[2] = {0, 0};
        /* 15B with ND-500-MON-J's list (a first parameter, then an area): from the area's first byte on, the nine
         * bytes "88. 8.17'" (lane B, the debugger at 146256B: 000112B held 000000 000003 " 6. 6'" before), then a zero
         * byte; the word after is not touched (MR15V, lane 2 2026-12-23: area filled with 125252B, the same ten bytes
         * on the first 15B after the boot and on a second one after a 16B) */
        m50_p2_fill = 0125252u;
        check(nd100_n500m_list(&ctx, &c, 015, zero, zero, 012, 0112) == MON_SUCCESS &&
                  c.skip == 1 && c.a == 0 && c.d == 012 && m50_mem[0330] == 0x3838u && m50_mem[0331] == 0x2e20u &&
                  m50_mem[0332] == 0x382eu && m50_mem[0333] == 0x3137u &&
                  m50_mem[0334] == 0x2700u && m50_mem[0335] == 0125252u,
              "60B 15B with a second parameter: \"88. 8.17'\" and a zero byte written there (MR15V)");
        m50_p2_fill = 0u;
        check(nd100_n500m_list(&ctx, &c, 0130, name, zero, 5, 020051) == MON_SUCCESS && c.skip == 0 &&
                  c.a == 02113 && c.d == 5 && c.t == 020051 && c.x == 4 && area_untouched(99) &&
                  m50_mem[0320] == 047103 && m50_mem[0330] == 0,
              "60B 130B: P+1, A 002113B, D T X as loaded, nothing written");
        check(nd100_n500m_list(&ctx, &c, 0142, zero, name, 010, 0101) == MON_SUCCESS && c.skip == 1 &&
                  c.a == 0 && c.d == 010 && c.t == 0101 && area_untouched(99) && m50_mem[0330] == 047103,
              "60B 142B: P+2, A 0, D T X as loaded, nothing written");
        check(nd100_n500m_list(&ctx, &c, 055, zero, zero, 037, 6) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
                  c.d == 037 && c.t == 6 && area_untouched(99),
              "60B 55B: P+2, A 0, D T X as loaded, nothing written");
    }
    /* 23B, 170B and 25B: answered from the ND-500 machine setting (Ronny 2026-12-18, "high level, version only";
     * BUGS M167, M168; nd-lang probes MRVH-MRVK). */
    {
        /* 23B before the ND-500 has been started since the boot: P+1, A 002034B, D T X as loaded, the area not
         * written, at both cells and again (probe MR23 as the first program after a boot, D stored alone; and the
         * skip with the words after MRVB's 0B had loaded the control store in the same boot: lane 2 2026-12-23,
         * WSL ~/laneB-keep/qmr23 and qmr23b, BUGS M193) */
        MonContext x; MonNd100 c23;
        const uint16_t z[2] = {0, 0}, c7[2] = {0, 07777}, nn[2] = {0, 011};
        const bool was = mon_nd500_cpu(0)->started;
        mon_nd500_cpu(0)->started = false;
        int ok23 = nd100_n500m_list(&x, &c23, 023, z, nn, 011, 4) == MON_SUCCESS && c23.skip == 0 &&
                   c23.a == 02034 && c23.d == 011 && c23.t == 4 && c23.x == 4 && area_untouched(99);
        ok23 &= nd100_n500m_list(&x, &c23, 023, c7, nn, 011, 4) == MON_SUCCESS && c23.skip == 0 && c23.a == 02034 &&
                c23.d == 011 && area_untouched(99) && !mon_nd500_cpu(0)->started;
        mon_nd500_cpu(0)->started = true;
        check(ok23, "60B 23B before the ND-500 is started: P+1, A 002034B, D T X as loaded, nothing written (MR23)");
        mon_nd500_cpu(0)->started = was;
    }
    {
        const bool was = mon_nd500_cpu(0)->started;
        mon_nd500_cpu(0)->started = true;   /* the words come from a loaded control store (MR23 after MRVB) */
        check(n500_setting_checks(), "60B 23B, 170B, 25B from the ND-500 machine setting");
        mon_nd500_cpu(0)->started = was;
    }
    mon_nd500_forget();
    check(nd100_n500m(&ctx, &c, 016, 0) == MON_ERROR && ctx.halt_requested,
          "60B 16B as the first ND-500 use: not measured, stops by name");
    mon_nd500_forget();
}

/* ND NC-A06 through ND-500-MON-J on lane 2 (lane B 2026-12-22, the debugger at the MON 60 146256B, WSL
 * ~/laneB-keep/q42/laneB-q42-calls.txt): 130B, 160B twice, 56B, 10B, 1B, 12B RUNN, with a pretend host in place of
 * sintranx's domain placing (mon_nd500_domain.h). */
static struct {
    char name[80];
    uint32_t start;
    uint32_t run_regs[MON_ND500_REGS];
    int      places, runs, polls;
    int      std_given;     /* place() was given a standard-domain record */
    char std_name[32], std_pseg[96], std_dseg[96], std_dom[96];
    uint32_t std_p, std_tha;
    const char* place_fail;   /* not NULL: place() refuses with this text */
} d60;

static int d60_place(void* ctx, MonSession* s, const char* name, uint32_t start, const MonNd500StandardDomain* std,
                     uint32_t regs[MON_ND500_REGS], char* why, size_t whyn) {
    (void)ctx; (void)s;
    if (d60.place_fail != NULL) {
        snprintf(why, whyn, "%s", d60.place_fail);
        return -1;
    }
    d60.std_given = std != NULL;
    if (std != NULL) {
        snprintf(d60.std_name, sizeof d60.std_name, "%s", std->name);
        snprintf(d60.std_pseg, sizeof d60.std_pseg, "%s", std->pseg ? std->pseg : "(none)");
        snprintf(d60.std_dseg, sizeof d60.std_dseg, "%s", std->dseg ? std->dseg : "(none)");
        snprintf(d60.std_dom, sizeof d60.std_dom, "%s", std->dom ? std->dom : "(none)");
        d60.std_p = std->p;
        d60.std_tha = std->tha;
    }
    snprintf(d60.name, sizeof d60.name, "%s", name);
    d60.start = start;
    d60.places++;
    memset(regs, 0, MON_ND500_REGS * sizeof regs[0]);
    regs[0] =
        start; /* P where the domain starts (NC-A06: 08000004, its 56B start); PS as lane 2's 10B gave */
    regs[18] = 0x4C48000Au;
    return 0;
}

static int d60_run(void* ctx, MonSession* s, const uint32_t regs[MON_ND500_REGS], char* why, size_t whyn) {
    (void)ctx; (void)s; (void)why; (void)whyn;
    memcpy(d60.run_regs, regs, sizeof d60.run_regs);
    d60.runs++;
    return 0;
}

static MonWaitResult d60_wait(void* context, uint64_t ticket, int64_t timeout_ms) {
    (void)context; (void)ticket; (void)timeout_ms;
    return MON_WAIT_WOKEN;
}

static MonNd500DomainState d60_poll(void* ctx, MonSession* s, uint32_t regs[MON_ND500_REGS], MonNd500DomainEnd* how,
                                    MonCallWait* wait, char* why, size_t whyn) {
    (void)ctx; (void)s; (void)why; (void)whyn;
    if (d60.polls++ == 0) {
        const MonCallWait w = {d60_wait, NULL, 0u, "test domain", -1};
        *wait = w;
        return MON_ND500_DOMAIN_RUNNING;
    }
    regs[0] = 0x08001234u;
    *how = MON_ND500_END_PROGRAM;
    return MON_ND500_DOMAIN_STOPPED;
}

static const MonNd500DomainHost d60_host = {NULL, d60_place, d60_run, d60_poll};

/* The list at 300B: 310B (the function) and the three entries given. Memory is left as the caller set it. */
static MonResult n500_raw(MonContext* ctx, MonNd100* c, uint16_t func, uint16_t e1, uint16_t e2, uint16_t e3,
                          uint16_t d) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    m50_mem[0300] = 0310; m50_mem[0301] = e1; m50_mem[0302] = e2; m50_mem[0303] = e3;
    m50_mem[0310] = func;
    c->a = 0300; c->d = d; c->t = 052100; c->x = 4;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 060;
    return mon_nd100_dispatch(ctx, c);
}

/* The ESC restart address (SGBRKADR) that 60B function 15B sets: SINTRAN keeps the address of the first parameter
 * (5P-P2-MON60.NPL line 1899, 5P1=:SGBRKADR), and an ESC then restarts the ND-100 program there (S3SM5 150240B-150344B,
 * lane 2, MON lane high 2026-12-23: ND-500-MON-J, list entry 000011B, went on at 000011B after an ESC). The registers at
 * the restart are not measured, so an ESC with the address set stops by name. */
static void test_nd100_60B_break_address(void)
{
    MonContext ctx;
    MonNd100 c;
    const uint16_t zero[2] = {0, 0};
    printf("== 60B 15B: the ESC restart address ==\n");
    mon_nd500_forget();
    check(mon_nd500_cpu(0)->break_addr == 0u, "a new system: no ESC restart address");
    memset(&ctx, 0, sizeof ctx);
    check(mon_nd500_escape_break_stop(&ctx) == 0 && !ctx.halt_requested,
          "ESC with no restart address: not taken here");
    check(nd100_n500m_list(&ctx, &c, 015, zero, zero, 0, 0) == MON_SUCCESS && c.skip == 1 &&
              mon_nd500_cpu(0)->break_addr == 0320u,
          "60B 15B: the address of its first parameter is kept as the ESC restart address");
    /* The restart registers (lane B 2026-12-23, write watch on 166006B-166015B, WSL ~/laneB-keep/qmonjrec): every
     * 60B call MOVEWs the caller's P X T A D L S B into the record at 165777B+7 (034465B), the return steps P to the
     * skip (141571B MIN ,X 7) and stores the answered A (141631B STA ,X 12); the MON 1B wait leaves it; the ESC puts
     * SGBRK there as P (150344B, 141571B). So the program goes on at the address with the registers of its last 60B. */
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    m50_mem[0322] = 0336;
    m50_mem[0323] = 0400;
    m50_mem[0324] = 0404;
    m50_mem[0336] = 0170;
    c.a = 0322;
    c.d = 7;
    c.t = 7;
    c.x = 0337;
    c.l = 010626;
    c.b = 0515;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0u,
          "60B 170B (ND-500-MON-J's last 60B on lane 2): the skip, A 0");
    memset(&ctx, 0, sizeof ctx);
    check(mon_nd500_escape_break_stop(&ctx) == 1 && ctx.halt_requested && !ctx.escape_to_handler,
          "ESC with the restart address set, host that cannot set B: stops by name");
    memset(&ctx, 0, sizeof ctx);
    ctx.escape_b_host = 1;
    check(mon_nd500_escape_break_stop(&ctx) == 1 && !ctx.halt_requested && ctx.escape_to_handler &&
              ctx.escape_p == 0320u && ctx.escape_a == 0u && ctx.escape_t == 7u &&
              ctx.escape_x == 0337u && ctx.escape_l == 010626u && ctx.escape_set_d &&
              ctx.escape_d == 7u && ctx.escape_set_b && ctx.escape_b == 0515u,
          "ESC with the restart address set: the program goes on there with the registers of its "
          "last 60B");
    {
        /* An ESCAPE on another terminal is not restarted (lane 2 2026-12-23, MON lane high, WSL
         * ~/laneH-keep/m2-leak: ND-500-MON-J on terminal 1 made 60B 15B (emulator.err line 100709) and 170B, stayed
         * at "ND-5000:"; PLANC-100-C on terminal 39 then answered its ESCAPE with "USER BREAK AT 2176B"). */
        const uint16_t own = mon_session()->terminal_no;
        mon_session()->terminal_no = (uint16_t)(own + 1u);
        memset(&ctx, 0, sizeof ctx);
        ctx.escape_b_host = 1;
        check(
            mon_nd500_escape_break_stop(&ctx) == 0 && !ctx.halt_requested && !ctx.escape_to_handler,
            "ESC on another terminal than the one that made 60B 15B: not restarted (a user break)");
        mon_session()->terminal_no = own;
    }
    /* After ND-500-MON-J's EXIT, a program on the same terminal is not restarted either (lane 2 2026-12-23, MON lane
     * high, WSL ~/laneH-keep/m2-same: ND-500-MON-J, EXIT, PLANC-100-C, HELP, ESCAPE gave "USER BREAK AT 2176B"). The
     * EXIT made 60B 16B (RELES): the debugger at the MON (146256B) read list 374B -> 410B, function word 000016. The
     * address is SGBRK = DASEG+1, a word of the ND-500 process's data segment (5P-P2-MON60.NPL lines 157, 1899),
     * so it goes with the process 16B gives back. */
    check(nd100_n500m_list(&ctx, &c, 016, zero, zero, 0, 0) == MON_SUCCESS && c.skip == 1,
          "60B 16B after the 15B: the skip");
    memset(&ctx, 0, sizeof ctx);
    ctx.escape_b_host = 1;
    check(mon_nd500_escape_break_stop(&ctx) == 0 && !ctx.halt_requested && !ctx.escape_to_handler,
          "ESC after 60B 16B gave the ND-500 process back: not restarted (a user break)");
    mon_nd500_forget();
}

/* ND ADA through ND-500-MON-J on lane 2 (ND-500 lane 2026-12-23, section 16 of nd-lang
 * docs/measurements/nd500-registers-2026-12-23.md, WSL ~/n500-lane/ad7): ADA is a standard domain, so 130B takes the
 * skip return with A 0, D T X as loaded, and writes the domain's start P (004000 037551 = 08003F69) into words 0-1
 * of its second area, the rest of that area unchanged; no 55B, 6B or 56B follow, and the 10B places the domain from
 * its file (PACK-ONE:ADA-COMMON)ADA-COMPILER-A00. SINTRAN keeps the standard domains in a segment on the pack (the
 * entries in SEGFIL0 at 0x42612E: name, P, THA), so they last over a restart; ndmonlib keeps them in
 * SINTRANX/STANDARD-DOMAINS.json. */
static void test_nd100_60B_standard_domain(void)
{
    MonContext ctx;
    MonNd100 c;
    char dir[1100], path[1200];
    FILE *f;
    printf("== 60B 130B: a standard domain (ND ADA) ==\n");
    mon_nd500_forget();
    memset(&d60, 0, sizeof d60);
    memset(m50_mem, 0, sizeof m50_mem);
    MonHostServices hs;
    memset(&hs, 0, sizeof hs);
    hs.nd500_domain = &d60_host;
    mon_host_services_set(&hs);
    snprintf(dir, sizeof dir, "%s/SINTRANX", root);
    mkdir(dir, 0700);
    snprintf(path, sizeof path, "%s/STANDARD-DOMAINS.json", dir);
    f = fopen(path, "wb");
    check(f != NULL, "the standard-domain file can be written");
    if (f == NULL)
        return;
    /* P 08003F69 and THA 0804224E, as 127B kept them for ADA on lane 2 */
    fputs("{\"domains\": [{\"name\": \"ADA\", \"file\": \"(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00\", "
          "\"p\": 134233961, \"tha\": 134488654}]}\n",
          f);
    fclose(f);
    /* "ADA'" (word 3 of lane 2's list held 2, the length less one, as COBOL-85-K01's held 13B) */
    m50_mem[0400] = 040504;
    m50_mem[0401] = 040447;
    m50_mem[0602] = 0177751;
    check(n500_raw(&ctx, &c, 0130, 0400, 0600, 0700, 2) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              c.d == 2,
          "60B 130B for a standard domain: the skip, A 0, D as loaded");
    check(m50_mem[0600] == 004000 && m50_mem[0601] == 037551 && m50_mem[0602] == 0177751,
          "60B 130B for a standard domain: its P in words 0-1 of the second area, the rest "
          "unchanged");
    check(n500_raw(&ctx, &c, 010, 01000, 0, 0, 077) == MON_SUCCESS && c.skip == 1 &&
              d60.places == 1 && strcmp(d60.name, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00") == 0 &&
              d60.start == 0x08003F69u && m50_mem[01000] == 004000 && m50_mem[01001] == 037551,
          "60B 10B after it, with no 56B: the domain placed from its file at its P");
    check(d60.std_given && strcmp(d60.std_name, "ADA") == 0 &&
              strcmp(d60.std_pseg, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:PSEG") == 0 &&
              strcmp(d60.std_dseg, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:DSEG") == 0 && d60.std_p == 0x08003F69u &&
              d60.std_tha == 0x0804224Eu,
          "60B 10B for a standard domain: place() is given its record (name, :PSEG, :DSEG, P, THA)");
    check(strcmp(d60.std_dom, "(none)") == 0,
          "60B 10B for a standard domain of a :PSEG and :DSEG: no :DOM file");
    /* a name that is no standard domain: as before */
    mon_nd500_forget();
    m50_mem[0400] = 047103;
    m50_mem[0401] = 026501;
    m50_mem[0402] = 030066;
    m50_mem[0403] = 023455;
    check(n500_raw(&ctx, &c, 0130, 0400, 0600, 0700, 5) == MON_SUCCESS && c.skip == 0 &&
              c.a == 02113,
          "60B 130B for a name that is no standard domain: P+1, A 002113B");
    remove(path);
    memset(&hs, 0, sizeof hs);
    mon_host_services_set(&hs);
    mon_nd500_forget();
}

/* 60B 132B (LISYDOM, LIST-STANDARD-DOMAINS in the ND-500 monitor). 5P-P2-MON60.NPL: no parameters (PARANT 10B,
 * line 316), nothing copied in (5IFUNC 5NOPAR, line 1331) and nothing copied back (FUNCS RET5, line 1939): the ND-500
 * system monitor prints the list on the terminal. Lane 2, MON lane low boot 253 (WSL ~/mlow-keep/b253-dbg.txt): the
 * call at 146256B with list A 000365 (000401 042055 000000 042053, function word 132B) took the skip return with A 0,
 * D T X as loaded, and nothing read changed. The bytes from boot 200 (WSL ~/mlow-keep/b200-session.log): after the
 * program's own CR LF, for each domain two CR LF, the name in 20 places and "(Standard domain is initialized)" CR LF,
 * the program segment line CR LF and the data segment line with no line end; the program's CR LF and "ND-5000: "
 * follow. Here two of boot 200's four domains, one :DOM and one :PSEG/:DSEG pair. */
static void test_nd100_60B_list_standard_domains(void)
{
    MonContext ctx;
    MonNd100 c;
    char path[1200], upath[1200];
    char *saved_users = NULL;
    long saved_len = 0;
    FILE *f;
    printf("== 60B 132B: LIST-STANDARD-DOMAINS ==\n");
    snprintf(upath, sizeof upath, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(upath, "rb");
    if (f != NULL) {   /* keep the users another test left, to put them back */
        fseek(f, 0, SEEK_END);
        saved_len = ftell(f);
        fseek(f, 0, SEEK_SET);
        saved_users = malloc((size_t)saved_len + 1u);
        if (saved_users != NULL && fread(saved_users, 1, (size_t)saved_len, f) != (size_t)saved_len) saved_len = 0;
        fclose(f);
    }
    f = fopen(upath, "wb");
    check(f != NULL, "60B 132B: the user file can be written");
    if (f == NULL) return;
    fputs("{ \"users\": [\n"
          "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
          "  { \"name\": \"DOMAIN-USER\", \"directory_index\": 0, \"user_index\": 12 }\n"
          "] }\n", f);
    fclose(f);
    snprintf(path, sizeof path, "%s/SINTRANX", root);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/SINTRANX/STANDARD-DOMAINS.json", root);
    remove(path);
    mon_nd500_forget();
    check(nd100_n500m(&ctx, &c, 015, 0) == MON_SUCCESS && c.skip == 1, "60B 132B: the 15B before it");
    /* no standard domain at all: not measured, stops by name */
    check(nd100_n500m(&ctx, &c, 0132, 0) == MON_ERROR && ctx.halt_requested && out_len == 0,
          "60B 132B with no standard domain: not measured, stops by name, nothing printed");
    f = fopen(path, "wb");
    check(f != NULL, "60B 132B: the standard-domain file can be written");
    if (f == NULL) return;
    /* the P and THA lane 2's 127B and 161B kept for them (n500-lane m14-f6 root) */
    fputs("{\"domains\": [{\"name\": \"CAT-CAT5-B\", \"file\": \"(SYSTEM)CAT-CAT5-B06\", \"p\": 134217732, "
          "\"tha\": 134362492, \"dom\": true}, {\"name\": \"LINKAGE-LOADER\", \"file\": "
          "\"(DOMAIN-USER)LINKAGE-LOAD-H02\", \"p\": 2952793553, \"tha\": 2954973968}]}\n", f);
    fclose(f);
    check(nd100_n500m(&ctx, &c, 0132, 0) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0 &&
              c.d == 2 && c.t == 3 && c.x == 4 && m50_mem[0300] == 0310 && m50_mem[0310] == 0132 &&
              m50_mem[0311] == 0,
          "60B 132B: the skip return, A 0, D T X as loaded, nothing written back (boot 253)");
    /* The program prints CR LF itself after the call returns (boot 253's MON trace: MON 2B 15B and 12B at 176274B
     * after the GRET of this 60B), then "ND-5000: ". So the list ends without a line end: m23 printed one CR LF
     * too many there (byte 763 of boot 200's 772, ND-500 lane 2026-12-26). */
    check(strcmp(out_text,
                 "\r\n\r\nCAT-CAT5-B          (Standard domain is initialized)\r\n"
                 "    Program segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1\r\n"
                 "    Data    segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1"
                 "\r\n\r\nLINKAGE-LOADER      (Standard domain is initialized)\r\n"
                 "    Program segment  22 : (PACK-ONE:DOMAIN-USER)LINKAGE-LOAD-H02:PSEG;1\r\n"
                 "    Data    segment  22 : (PACK-ONE:DOMAIN-USER)LINKAGE-LOAD-H02:DSEG;1") == 0,
          "60B 132B: the list as boot 200 printed it, with no line end after the last line");
    /* DEFINE-STANDARD-DOMAIN with the file's :DOM typed (MON lane low boot 472, new-planc row MLB-DSD18B, lane 2, WSL
     * ~/mlow-keep/b472-transcript.txt): DSDTYPED (SYSTEM)CAT-CAT5-B06:DOM and DSDBARE (SYSTEM)CAT-CAT5-B06 both
     * listed as "(PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1" on both lines, the type once. */
    f = fopen(path, "wb");
    if (f != NULL) {
        fputs("{\"domains\": [{\"name\": \"DSDTYPED\", \"file\": \"(SYSTEM)CAT-CAT5-B06:DOM\", \"p\": 134217732, "
              "\"tha\": 134362492, \"dom\": true}]}\n", f);
        fclose(f);
    }
    out_len = 0;
    out_text[0] = '\0';
    check(nd100_n500m(&ctx, &c, 0132, 0) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              strcmp(out_text,
                     "\r\n\r\nDSDTYPED            (Standard domain is initialized)\r\n"
                     "    Program segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1\r\n"
                     "    Data    segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1") == 0,
          "60B 132B: a :DOM domain defined with :DOM typed lists the type once (boot 472)");
    /* another type typed on a :DOM domain, or any type on a :PSEG/:DSEG pair: not measured, stops by name */
    f = fopen(path, "wb");
    if (f != NULL) {
        fputs("{\"domains\": [{\"name\": \"DSDPSEG\", \"file\": \"(SYSTEM)CAT-CAT5-B06:PSEG\", \"p\": 134217732, "
              "\"tha\": 134362492, \"dom\": true}]}\n", f);
        fclose(f);
    }
    out_len = 0;
    out_text[0] = '\0';
    ctx.halt_requested = 0;
    check(nd100_n500m(&ctx, &c, 0132, 0) == MON_ERROR && ctx.halt_requested && out_len == 0,
          "60B 132B: a :DOM domain whose file has another type typed: not measured, stops by name");
    ctx.halt_requested = 0;
    /* a short user name in the file (as DEFINE-STANDARD-DOMAIN may be given it): how SINTRAN prints it is not
     * measured, so it stops by name before anything is printed */
    f = fopen(path, "wb");
    if (f != NULL) {
        fputs("{\"domains\": [{\"name\": \"LL\", \"file\": \"(D-U)LINKAGE-LOAD-H02\", \"p\": 2952793553, "
              "\"tha\": 2954973968}]}\n", f);
        fclose(f);
    }
    check(nd100_n500m(&ctx, &c, 0132, 0) == MON_ERROR && ctx.halt_requested && out_len == 0,
          "60B 132B with a user name that is not a whole user: not measured, stops by name, nothing printed");
    remove(path);
    if (saved_users != NULL && saved_len > 0) {
        f = fopen(upath, "wb");
        if (f != NULL) { fwrite(saved_users, 1, (size_t)saved_len, f); fclose(f); }
    } else {
        remove(upath);
    }
    free(saved_users);
    mon_nd500_forget();
}

/* DEFINE-STANDARD-DOMAIN PLANC2,(DOMAIN-USER)PLANC-500-G00 in ND-500-MON-J on lane 2 (ND-500 lane 2026-12-23, nd-lang
 * docs/measurements/nd500-registers-2026-12-23.md section 20, nd-lang 51a968a01, WSL ~/n500-lane/pdd0 and pdd8): a
 * standard domain that is one :DOM file is defined by 60B 161B ("define standard domain (new format)"), list 002565:
 * 002601 (161B) 000525 011101 000000 000031 000722. Word 1 is the record: "PLANC2'" at word 0, words 4-5 1 and 3,
 * words 6-8 0, P 0800065C at words 9-10, THA 080D91AE at words 11-12, as in 127B's record. Word 2 is the domain file,
 * ended by an apostrophe (in 127B it is word 4). The answer: the skip, A 0. LIST-STANDARD-DOMAINS then gave program
 * and data segment both (PACK-ONE:DOMAIN-USER)PLANC-500-G00:DOM;1. */
static void test_nd100_60B_define_standard_domain_dom(void)
{
    MonContext ctx;
    MonNd100 c;
    char path[1200];
    static const uint16_t rec[] = {050114, 040516, 041462, 023404, 000001, 000003,  000000,
                                   000000, 000000, 004000, 003134, 004015, 0110656, 000000};
    static const uint16_t file[] = {024104, 047515, 040511, 047055, 052523, 042522, 024520,
                                    046101, 047103, 026465, 030060, 026507, 030060, 023400};
    printf("== 60B 161B: DEFINE-STANDARD-DOMAIN of a :DOM ==\n");
    mon_nd500_forget();
    memset(&d60, 0, sizeof d60);
    memset(m50_mem, 0, sizeof m50_mem);
    snprintf(path, sizeof path, "%s/SINTRANX", root);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/SINTRANX/STANDARD-DOMAINS.json", root);
    remove(path);
    m50_mem[02565] = 02601;
    m50_mem[02566] = 0525;
    m50_mem[02567] = 011101;
    m50_mem[02570] = 0;
    m50_mem[02571] = 031;
    m50_mem[02572] = 0722;
    m50_mem[02601] = 0161;
    memcpy(&m50_mem[0525], rec, sizeof rec);
    memcpy(&m50_mem[011101 & 07777], file, sizeof file); /* the test memory masks to 12 bits */
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 02565;
    c.d = 0;
    c.t = 0177777;
    c.x = 02602;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060;
    MonResult r = mon_nd100_dispatch(&ctx, &c);
    if (ctx.halt_requested)
        printf("  stopped: %s\n", ctx.halt_reason);
    check(r == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.t == 0177777 && c.x == 02602 &&
              !ctx.halt_requested,
          "60B 161B: the skip, A 0, T X as loaded");
    /* 130B PLANC2, then 10B: the domain is placed from its one :DOM file */
    MonHostServices hs;
    memset(&hs, 0, sizeof hs);
    hs.nd500_domain = &d60_host;
    mon_host_services_set(&hs);
    m50_mem[0400] = 050114;
    m50_mem[0401] = 040516;
    m50_mem[0402] = 041462;
    m50_mem[0403] = 023400;
    check(n500_raw(&ctx, &c, 0130, 0400, 0600, 0700, 5) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              m50_mem[0600] == 004000 && m50_mem[0601] == 003134,
          "60B 130B for the name 161B defined: the skip, its P");
    check(n500_raw(&ctx, &c, 010, 01000, 0, 0, 077) == MON_SUCCESS && c.skip == 1 &&
              d60.places == 1 && d60.std_given && strcmp(d60.std_name, "PLANC2") == 0 &&
              strcmp(d60.std_dom, "(DOMAIN-USER)PLANC-500-G00:DOM") == 0 &&
              strcmp(d60.std_pseg, "(none)") == 0 && strcmp(d60.std_dseg, "(none)") == 0 &&
              d60.std_p == 0x0800065Cu && d60.std_tha == 0x080D91AEu,
          "60B 10B for a standard domain of one :DOM: place() is given the :DOM file, no :PSEG or "
          ":DSEG, P, THA");
    memset(&hs, 0, sizeof hs);
    mon_host_services_set(&hs);
    /* A 14-character name, its apostrophe the high byte of word 7 (MON lane low boot 481, new-planc row MLB-DSD19,
     * lane 2: DSD14CHARNAMEX on (SYSTEM)CAT-CAT5-B06:DOM gave the skip, A 0, and it was listed). The record is
     * m26's (LINKAGE-LOADER', word 7 023400B, word 8 0): the real record words were not seen (no debugger). BUGS M249. */
    static const uint16_t name14[8] = {046111, 047113, 040507, 042455, 046117, 040504, 042522, 023400};
    mon_nd500_forget();
    remove(path);
    memcpy(&m50_mem[0525], name14, sizeof name14);
    m50_mem[0525 + 8] = 0;
    memcpy(&m50_mem[011101 & 07777], file, sizeof file); /* the 10B above used that memory */
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 02565;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060;
    r = mon_nd100_dispatch(&ctx, &c);
    if (ctx.halt_requested)
        printf("  stopped: %s\n", ctx.halt_reason);
    check(r == MON_SUCCESS && c.skip == 1 && c.a == 0 && !ctx.halt_requested,
          "60B 161B with a 14-character name, the apostrophe in word 7: the skip, A 0 (boot 481)");
    /* the byte after that apostrophe not 0: not measured, stops by name */
    mon_nd500_forget();
    remove(path);
    m50_mem[0525 + 7] = 023401;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 02565;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060;
    r = mon_nd100_dispatch(&ctx, &c);
    check(ctx.halt_requested, "60B 161B with a 14-character name and a byte not 0 after it: stops by name");
    memcpy(&m50_mem[0525], rec, sizeof rec);
    /* record words 7-8 other than the 0 0 measured: not measured, stops by name */
    mon_nd500_forget();
    remove(path);
    m50_mem[0525 + 7] = 016523;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 02565;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060;
    r = mon_nd100_dispatch(&ctx, &c);
    check(ctx.halt_requested, "60B 161B with record words 7-8 not 0 0: stops by name");
    remove(path);
    mon_nd500_forget();
}

/* DEFINE-STANDARD-DOMAIN ADA2,(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00 in ND-500-MON-J on lane 2 (ND-500 lane
 * 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md section 16, nd-lang 9c43dffd7, WSL
 * ~/n500-lane/defc8): 60B 127B with the list 003525 000630 000066 000065 001151. Word 1 is a record: the name ended by
 * an apostrophe at word 0, P at words 9-10, THA at words 11-12. Word 4 is the domain file, ended by an apostrophe.
 * The answer: the skip, A 0, D T X as loaded; the domain is then a standard domain, also after a restart (SEGFIL0).
 * The same name again: P+1, A 002102B (the monitor prints "Name already used" itself). */
static void test_nd100_60B_define_standard_domain(void)
{
    MonContext ctx;
    MonNd100 c;
    char path[1200];
    static const uint16_t rec[] = {040504, 040462, 023560, 000663, 010626, 0120203, 000000,
                                   016523, 000102, 004000, 037551, 004004, 021116,  000000};
    static const uint16_t file[] = {024120, 040503, 045455, 047516, 042472, 040504, 040455,
                                    041517, 046515, 047516, 024501, 042101, 026503, 047515,
                                    050111, 046105, 051055, 040460, 030047};
    printf("== 60B 127B: DEFINE-STANDARD-DOMAIN ==\n");
    mon_nd500_forget();
    memset(&d60, 0, sizeof d60);
    memset(m50_mem, 0, sizeof m50_mem);
    snprintf(path, sizeof path, "%s/SINTRANX", root);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/SINTRANX/STANDARD-DOMAINS.json", root);
    remove(path);
    m50_mem[03511] = 03525;
    m50_mem[03512] = 0630;
    m50_mem[03513] = 066;
    m50_mem[03514] = 065;
    m50_mem[03515] = 01151;
    m50_mem[03525] = 0127;
    m50_mem[065] = 010626;
    m50_mem[066] = 0112127;
    memcpy(&m50_mem[0630], rec, sizeof rec);
    memcpy(&m50_mem[01151], file, sizeof file);
    for (int k = 0; k < 2; k++)
    {
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = 03511;
        c.d = 0;
        c.t = 0177777;
        c.x = 03526;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 060;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        if (k == 0)
            check(r == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0 && c.t == 0177777 &&
                      c.x == 03526 && !ctx.halt_requested,
                  "60B 127B: the skip, A 0, D T X as loaded");
        else
            check(r == MON_SUCCESS && c.skip == 0 && c.a == 02102 && c.d == 0 &&
                      !ctx.halt_requested,
                  "60B 127B with a name already defined: P+1, A 002102B");
    }
    /* the name defined is a standard domain now: 130B finds it, with the P of the record */
    MonHostServices hs;
    memset(&hs, 0, sizeof hs);
    hs.nd500_domain = &d60_host;
    mon_host_services_set(&hs);
    m50_mem[0400] = 040504;
    m50_mem[0401] = 040462;
    m50_mem[0402] = 023400;
    check(n500_raw(&ctx, &c, 0130, 0400, 0600, 0700, 3) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              m50_mem[0600] == 004000 && m50_mem[0601] == 037551 &&
              strcmp(mon_nd500_cpu(0)->domain, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00") == 0,
          "60B 130B for the name 127B defined: the skip, its P, its file kept for the place");
    /* A name over the record's words 0-6 (ND-500 lane 2026-12-23, ~/n500-lane/lla and llb, dumps ll-dump-a.bin and
     * ll-dump-b.bin): DEFINE-STANDARD-DOMAIN LINK-LOAD-ADA,(ADA-COMMON)LINK-LOAD-ADA gave the record 046111 047113
     * 026514 047501 042055 040504 040447 016523 000102 004000 053623 004006 011050: "LINK-LOAD-ADA'" with the
     * apostrophe in the low byte of word 6, P 08005793 at words 9-10, THA 08061228 at words 11-12. */
    {
        static const uint16_t ll[] = {046111, 047113, 026514, 047501, 042055, 040504, 040447,
                                      016523, 000102, 004000, 053623, 004006, 011050, 000000};
        static const uint16_t llf[] = {024101, 042101, 026503, 047515, 046517, 047051, 046111,
                                       047113, 026514, 047501, 042055, 040504, 040447};
        memcpy(&m50_mem[0630], ll, sizeof ll);
        memset(&m50_mem[01151], 0, 40);
        memcpy(&m50_mem[01151], llf, sizeof llf);
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = 03511;
        c.d = 0;
        c.t = 0177777;
        c.x = 03526;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 060;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
                  !ctx.halt_requested,
              "60B 127B with LINK-LOAD-ADA (name over words 0-6): the skip, A 0");
        MonStandardDomain sd;
        char w[160];
        check(mon_standard_domain_find("LINK-LOAD-ADA", &sd, w, sizeof w) == 1 &&
                  sd.p == 0x08005793u && sd.tha == 0x08061228u &&
                  strcmp(sd.file, "(ADA-COMMON)LINK-LOAD-ADA") == 0,
              "60B 127B with LINK-LOAD-ADA: kept with its P, THA and file");
    }
    /* A name of 14 characters (MON lane low boot 376, MLB-DSD16 on NLL.IMG, WSL ~/mlow-keep/b376-dbg.txt):
     * DEFINE-STANDARD-DOMAIN COBOL-85-K01XY (SYSTEM)COBOL-85-K01 gave the record 434F 424F 4C2D 3835 2D4B 3031 5859
     * 2753 0042 0800 03D0 0801 F4E4 (hex): the name fills words 0-6 and its apostrophe is the high byte of word 7
     * (1D53 there for the 12-character COBOL-85-K01 in the same run), P 080003D0 at words 9-10, THA 0801F4E4 at
     * words 11-12, the domain file "(PACK-ONE:SYSTEM)COBOL-85-K01'". The answer was the skip, A 0, and
     * LIST-STANDARD-DOMAINS then showed COBOL-85-K01XY (boot 367). */
    {
        static const uint16_t k14[] = {0041517, 0041117, 0046055, 0034065, 0026513, 0030061, 0054131, 0023523, 0000102, 0004000, 0001720, 0004001, 0172344, 0000000};
        static const uint16_t k14f[] = {0024120, 0040503, 0045455, 0047516, 0042472, 0051531, 0051524, 0042515, 0024503, 0047502, 0047514, 0026470, 0032455, 0045460, 0030447};
        memcpy(&m50_mem[0630], k14, sizeof k14);
        memset(&m50_mem[01151], 0, 40);
        memcpy(&m50_mem[01151], k14f, sizeof k14f);
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = 03511;
        c.d = 0;
        c.t = 0177777;
        c.x = 03526;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 060;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
                  !ctx.halt_requested,
              "60B 127B with COBOL-85-K01XY (14 characters, apostrophe in word 7): the skip, A 0");
        MonStandardDomain sd;
        char w[160];
        check(mon_standard_domain_find("COBOL-85-K01XY", &sd, w, sizeof w) == 1 &&
                  sd.p == 0x080003D0u && sd.tha == 0x0801F4E4u &&
                  strcmp(sd.file, "(PACK-ONE:SYSTEM)COBOL-85-K01") == 0,
              "60B 127B with COBOL-85-K01XY: kept with its P, THA and file");
    }
    /* A name of 17 characters (MON lane low boot 497, MLB-DSD17 on NLL.IMG, WSL ~/mlow-keep/b497-dbg.txt):
     * DEFINE-STANDARD-DOMAIN COBOL-85-K01XYZWV gave the record 041517 041117 046055 034065 026513 030061 054131
     * 055127 053047 004000 001720 004001 172344: the name fills bytes 0-16 and its apostrophe is byte 17 (the low
     * byte of word 8); no 016523 000102 words then, and P and THA are still at words 9-12. The answer was the skip,
     * A 0, and LIST-REENTRANT showed COBOL-85-K01XYZWV. */
    {
        static const uint16_t k17[] = {0041517, 0041117, 0046055, 0034065, 0026513, 0030061, 0054131, 0055127, 0053047, 0004000, 0001720, 0004001, 0172344, 0000000};
        static const uint16_t k17f[] = {0024120, 0040503, 0045455, 0047516, 0042472, 0051531, 0051524, 0042515, 0024503, 0047502, 0047514, 0026470, 0032455, 0045460, 0030447};
        memcpy(&m50_mem[0630], k17, sizeof k17);
        memset(&m50_mem[01151], 0, 40);
        memcpy(&m50_mem[01151], k17f, sizeof k17f);
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = 03511;
        c.d = 0;
        c.t = 0177777;
        c.x = 03526;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 060;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
                  !ctx.halt_requested,
              "60B 127B with COBOL-85-K01XYZWV (17 characters, apostrophe in byte 17): the skip, A 0");
        MonStandardDomain sd;
        char w[160];
        check(mon_standard_domain_find("COBOL-85-K01XYZWV", &sd, w, sizeof w) == 1 &&
                  sd.p == 0x080003D0u && sd.tha == 0x0801F4E4u &&
                  strcmp(sd.file, "(PACK-ONE:SYSTEM)COBOL-85-K01") == 0,
              "60B 127B with COBOL-85-K01XYZWV: kept with its P, THA and file");
    }
    remove(path);
    memset(&hs, 0, sizeof hs);
    mon_host_services_set(&hs);
    mon_nd500_forget();
}

/* ND (ADA-COMMON)ADA-COMPILER-A00, the file form of the start, on lane 2 (MON lane low 2026-12-24, copy of the
 * application lane's adahi-run.img, user ADA-TEST, ND100X_GUEST_MON_TRACE and a dump at the 7th and 8th MON 60): the
 * 16 calls of ND-500-MON-J by list address were 272 322 365 365 374 272, then 001231B four times (55B, 6B, 6B, 56B by
 * their D 040300 11 11 77, the same as sintranx's MON log; the dumps showed 55B at the 7th and 6B at the 8th, P1
 * "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00'"), then 326 (10B) 317 304 463 (12B) 304 301. No 130B: the domain is named by
 * the 6B's P1, and its start by 56B (004000 037551). */
static void test_nd100_60B_domain_file_form(void) {
    MonContext ctx; MonNd100 c;
    printf("== 60B N500M, ND (ADA-COMMON)ADA-COMPILER-A00: no 130B, the 6B names the domain ==\n");
    mon_nd500_forget();
    memset(&d60, 0, sizeof d60);
    memset(m50_mem, 0, sizeof m50_mem);
    MonHostServices hs;
    memset(&hs, 0, sizeof hs);
    hs.nd500_domain = &d60_host;
    mon_host_services_set(&hs);
    check(n500_raw(&ctx, &c, 055, 0500, 0, 0, 040300) == MON_SUCCESS && c.skip == 1 && c.a == 0,
          "60B 55B with no 130B before: P+2, A 0");
    const char* nm = "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00'";
    for (unsigned i = 0; nm[2 * i] != '\0'; i++)
        m50_mem[0700 + i] = (uint16_t)(((uint8_t)nm[2 * i] << 8) | (uint8_t)nm[2 * i + 1]);
    for (int k = 0; k < 2; k++)
        check(n500_raw(&ctx, &c, 06, 0700, 0720, 0, 011) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 011 &&
                  strcmp(mon_nd500_cpu(0)->domain, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00") == 0,
              "60B 6B with no 130B before: P+2, A 0; its P1 names the domain (lane 2, the file form)");
    m50_mem[0600] = 004000; m50_mem[0601] = 037551;
    check(n500_raw(&ctx, &c, 056, 0600, 0, 077, 077) == MON_SUCCESS && c.skip == 1 && mon_nd500_cpu(0)->have_start,
          "60B 56B: the start kept");
    check(n500_raw(&ctx, &c, 010, 01000, 0, 077, 077) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              d60.places == 1 && !d60.std_given &&
              strcmp(d60.name, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00") == 0 && d60.start == 0x08003F69u,
          "60B 10B after 55B 6B 6B 56B: the host is asked to place (PACK-ONE:ADA-COMMON)ADA-COMPILER-A00 at its start");
    mon_host_services_set(NULL);
    mon_nd500_forget();
}

static void test_nd100_60B_domain_nca06(void) {
    MonContext ctx; MonNd100 c;
    printf("== 60B N500M, ND NC-A06: place, registers, RUNN through the domain host ==\n");
    mon_nd500_forget();
    memset(&d60, 0, sizeof d60);
    memset(m50_mem, 0, sizeof m50_mem);
    /* no host: 10B and 12B stop by name */
    check(n500_raw(&ctx, &c, 010, 01000, 0, 0, 077) == MON_ERROR && ctx.halt_requested,
          "60B 10B with no domain host: stops by name");
    MonHostServices hs;
    memset(&hs, 0, sizeof hs);
    hs.nd500_domain = &d60_host;
    mon_host_services_set(&hs);
    /* 130B: the name "NC-A06'" (lane 2: 047103 026501 030066 023455 ...) */
    m50_mem[0400] = 047103; m50_mem[0401] = 026501; m50_mem[0402] = 030066; m50_mem[0403] = 023455;
    check(n500_raw(&ctx, &c, 0130, 0400, 0, 0, 5) == MON_SUCCESS && c.skip == 0 && c.a == 02113 &&
              strcmp(mon_nd500_cpu(0)->domain, "NC-A06") == 0,
          "60B 130B: P+1, A 002113B; the name NC-A06 kept");
    /* 160B twice: the skip return, A 0, D as loaded, its areas not written */
    m50_mem[0500] = 0101; m50_mem[0501] = 0; m50_mem[0502] = 040000;
    check(n500_raw(&ctx, &c, 0160, 0500, 0510, 0, 036) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 036 &&
              m50_mem[0500] == 0101 && m50_mem[0502] == 040000,
          "60B 160B: P+2, A 0, nothing written");
    /* 6B, the same job in the old format (ND FORTRAN-500-K02 on lane 2, lane B 2026-12-23, WSL ~/laneB-keep/q60b6):
     * twice, between 55B and 56B: the skip, A 0, D T X B L as loaded, the list and the first words of every area
     * unchanged. P1 is the domain name "(PACK-ONE:DOMAIN-USER)FORTRAN-500-K02'". */
    m50_mem[0700] = 024120;
    m50_mem[0701] = 040503;
    m50_mem[0720] = 0;
    check(n500_raw(&ctx, &c, 06, 0700, 0720, 0, 011) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              c.d == 011 && c.t == 052100 && c.x == 4 && m50_mem[0700] == 024120 &&
              m50_mem[0701] == 040503 && m50_mem[0720] == 0,
          "60B 6B: P+2, A 0, D as loaded, nothing written");
    /* 56B: its area holds the start address 004000 000004 */
    m50_mem[0600] = 004000; m50_mem[0601] = 000004;
    check(n500_raw(&ctx, &c, 056, 0600, 0, 077, 077) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              mon_nd500_cpu(0)->have_start && mon_nd500_cpu(0)->start == 0x08000004u,
          "60B 56B: P+2, A 0, the start address kept");
    /* 10B refused by the host: the stop gives the host's whole reason, not its first 60 characters (sintranx's
     * placing texts name a file path and a cause, often past 60) */
    {
        static const char long_why[] =
            "the domain file (PACK-ONE:DOMAIN-USER)SOME-LONG-DOMAIN-NAME:DOM could not be read: page 17 is past the end";
        d60.place_fail = long_why;
        check(n500_raw(&ctx, &c, 010, 01000, 0, 077, 077) == MON_ERROR && ctx.halt_requested &&
                  ctx.halt_reason != NULL && strstr(ctx.halt_reason, long_why) != NULL,
              "60B 10B refused by the host: the stop text holds the host's whole reason");
        d60.place_fail = NULL;
    }
    /* 10B: the block at 052100-style buffer (here 01000): 53 registers, high word first */
    for (unsigned i = 0; i < 0160u; i++) m50_mem[01000 + i] = 0125252;
    check(n500_raw(&ctx, &c, 010, 01000, 0, 077, 077) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              d60.places == 1 && !d60.std_given && strcmp(d60.name, "NC-A06") == 0 && d60.start == 0x08000004u &&
              m50_mem[01000] == 004000 && m50_mem[01001] == 000004 && m50_mem[01044] == 046110 &&
              m50_mem[01045] == 000012 && m50_mem[01002] == 0 && m50_mem[01151] == 0 &&
              m50_mem[01152] == 0125252,
          "60B 10B: the placed domain's block, 53 registers of two words (P 004000 000004, PS 046110 000012)");
    /* 1B: register 47B := 5 (lane 2's ND-500-MON-J writes 0) */
    m50_mem[0700] = 0; m50_mem[0701] = 047; m50_mem[0710] = 0; m50_mem[0711] = 5;
    check(n500_raw(&ctx, &c, 1, 0700, 0710, 0, 047) == MON_SUCCESS && c.skip == 1 && c.a == 0 &&
              mon_nd500_cpu(0)->regs[047] == 5u,
          "60B 1B: register 47B written");
    /* 12B RUNN: started with the block, the call waits; made again after the wait, the skip return, A 0, the stop
     * reason 0 0 */
    m50_mem[0720] = 015331; m50_mem[0721] = 031;
    check(n500_raw(&ctx, &c, 012, 0720, 0730, 0, 0) == MON_SUCCESS && ctx.wait_requested == 1 && d60.runs == 1 &&
              d60.run_regs[0] == 0x08000004u && d60.run_regs[047] == 5u && m50_mem[0720] == 015331,
          "60B 12B RUNN: the domain started with the block, the call waits");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1; c.a = 0300;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 060; ctx.wait_retry = 1;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.wait_requested && c.skip == 1 && c.a == 0 &&
              m50_mem[0720] == 0 && m50_mem[0721] == 0 && d60.runs == 1 && mon_nd500_cpu(0)->regs[0] == 0x08001234u,
          "60B 12B RUNN after the domain ended: P+2, A 0, stop reason 0 0");
    mon_host_services_set(NULL);
    mon_nd500_forget();
}

static void test_nd100_1B_device0(void) {
    MonContext ctx; MonNd100 c;
    printf("== 1B InByte device 0, ND-100 form (nd-lang probe MONPN) ==\n");
    static const uint16_t want[] = { 0240, 0110, 0305, 0314, 0314, 0317, 0072, 0303, 0215 };
    mon_set_command_buffer(" HELLO:C");
    int ok = 1;
    for (size_t k = 0; k < sizeof want / sizeof want[0]; k++)
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == want[k];
    check(ok, "ND-100 1B T 0 after PMONPN HELLO:C: 240 110 305 314 314 317 072 303 215");
    mon_set_command_buffer("");
    check(nd100_inbt0(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0215,
          "ND-100 1B T 0 with nothing after the name: CR with parity, 215");

    /* 12B from an ND-100 program, then 1B T 0 (nd-lang probe MONP8): P+1, the registers as
     * they were; device 0 then reads the terminal, not the text and not a CR. With no console
     * here the terminal read gives 003B. */
    mon_set_command_buffer("");
    m50_text(0100, "HELLO-THERE'");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 0100; c.d = 1; c.t = 2; c.x = 3;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 012;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == 0100 && c.d == 1 &&
              c.t == 2 && c.x == 3,
          "ND-100 12B: P+1, A D T X as they were (MONP8)");
    ConsoleIO* keep = mon_file_table_get_console();
    mon_file_table_set_console(NULL);
    check(nd100_inbt0(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 03,
          "ND-100 1B T 0 after 12B: the terminal (no console here: 003B), not the text, not a CR (MONP8)");
    mon_file_table_set_console(keep);
}

/* 1B on device 0 from an ND-500 program (nd-lang probe G0CB on lane 2, SINTRAN III VSX/500 L,
 * 2026-12-02): "ND G0CB" with nothing after the name gave CR as 215B; "ND G0CB AB" gave 240B,
 * 101B, 102B: every command-buffer byte with an even-parity bit in bit 7, as from an ND-100
 * program (MONPN). Lane 1 gave 015B and 040B before. */
/* A host shell gives back the bytes after a command line it took from the stdio console's
 * read-ahead; they come out again first and in order (mon_console_give_back_readahead). */
static void test_stdio_give_back_readahead(void) {
    printf("== the stdio console: bytes given back come first, in order ==\n");
    ConsoleIO* keep = mon_file_table_get_console();
    char out[16];
    mon_install_stdio_console();
    (void)mon_console_take_readahead(out, sizeof out);
    check(mon_console_give_back_readahead("RONNY\r", 6) == 6, "6 bytes given back");
    check(mon_console_give_back_readahead("AB", 2) == 2, "2 more given back, in front");
    size_t n = mon_console_take_readahead(out, sizeof out);
    check(n == 8 && memcmp(out, "ABRONNY\r", 8) == 0, "taken again: ABRONNY CR");
    mon_console_stdio_restore();
    mon_file_table_set_console(NULL);
    check(mon_console_give_back_readahead("X", 1) == 0, "another console: nothing given back");
    mon_file_table_set_console(keep);
}
extern MonResult mon_1B_InByte(MonContext* ctx);

/* 12B from an ND-500 program, then 1B on device 0 (nd-lang probes G12X and G12E on lane 2,
 * 2026-12-02): with the text XY and with an empty text alike, device 0 then read the terminal
 * (QZ typed: 321B 132B 215B), not the text and not a CR, as from an ND-100 program (MONP8). */
static void test_nd500_12B_then_device0(void) {
    MonContext ctx;
    MonArgs_12B a;
    printf("== 12B from an ND-500 program, then 1B device 0 (nd-lang probes G12X, G12E) ==\n");
    static const char* texts[] = { "XY'", "'" };
    for (int k = 0; k < 2; k++) {
        mon_set_command_buffer("");
        (void)mon_read_command_buffer_char();          /* the command line's CR is read */
        init_ctx(&ctx);
        memset(&a, 0, sizeof a);
        a.Command_len = (uint32_t)strlen(texts[k]);
        memcpy(a.Command, texts[k], a.Command_len);
        check(mon_work_12B_SetCommandBuffer(&ctx, &a) == MON_SUCCESS && ctx.error_flag == 0,
              k == 0 ? "ND-500 12B XY: normal return" : "ND-500 12B empty text: normal return");
        check(mon_read_command_buffer_char() == -1,
              k == 0 ? "ND-500 12B XY: device 0 gives neither the text nor a CR (G12X)"
                     : "ND-500 12B empty text: device 0 gives no CR (G12E)");
    }
    mon_set_command_buffer("");
}
static void test_nd500_1B_device0(void) {
    MonContext ctx;
    printf("== 1B InByte device 0, ND-500 form (nd-lang probe G0CB) ==\n");
    static const uint32_t want[] = { 0240, 0101, 0102 };
    mon_set_command_buffer(" AB");
    int ok = 1;
    for (size_t k = 0; k < sizeof want / sizeof want[0]; k++) {
        init_ctx(&ctx);
        mock_write_word(NULL, 0x300, 0u);
        mock_write_word(NULL, 0x304, 0xFFFFFFFFu);
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304;
        ok &= mon_1B_InByte(&ctx) == MON_SUCCESS && ctx.error_flag == 0 &&
              mock_read_word(NULL, 0x304) == want[k];
    }
    check(ok, "ND-500 1B device 0 after ND G0CB AB: 240 101 102 (even parity)");
    mon_set_command_buffer("");
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 0u);
    mock_write_word(NULL, 0x304, 0xFFFFFFFFu);
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304;
    check(mon_1B_InByte(&ctx) == MON_SUCCESS && ctx.error_flag == 0 &&
              mock_read_word(NULL, 0x304) == 0215u,
          "ND-500 1B device 0 with nothing after the name: CR with parity, 215");
}
/* 327B FileSystemFunction from an ND-100 program: T the function, A the file number; skip on
 * success, the code in A at P+1, D T X as loaded. nd-lang probes MONWA (two runs) and MONWB on
 * lane 2 (docs/measurements/nd100-calling-forms-batch2-2026-12-09.md): on QQWA:DATA open as 101B
 * function 1 gave A as loaded and function 2 400B (the block size in words); function 2 with
 * A 0 132B, A 1, 2 and 77B 133B, A 116B (not open) 132B; function 1 with A 0 132B. Function 3 is
 * not built for the ND-100 and stops by name (BUGS M103). */
static MonResult nd100_327(MonContext* ctx, MonNd100* c, uint16_t func, uint16_t fno) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = fno; c->t = func; c->d = 022; c->x = 0556;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0327;
    return mon_nd100_dispatch(ctx, c);
}

static void test_nd100_327B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 327B FileSystemFunction, ND-100 form (nd-lang MONWA, MONWB) ==\n");
    check(nd100_open(&ctx, &c, "\"QQWA\"'", "DATA'", 2) == MON_SUCCESS && c.skip == 1, "ND-100 50B make QQWA:DATA, access 2");
    const uint16_t f = c.a;
    check(nd100_327(&ctx, &c, 1, f) == MON_SUCCESS && c.skip == 1 && c.a == f && c.d == 022 && c.t == 1 && c.x == 0556,
          "ND-100 327B function 1 on an open file: skip, A D T X as loaded (MONWA g)");
    check(nd100_327(&ctx, &c, 2, f) == MON_SUCCESS && c.skip == 1 && c.a == 0400 && c.d == 022 && c.t == 2 && c.x == 0556,
          "ND-100 327B function 2 on an open file: skip, 400B in A (MONWA h)");
    check(nd100_327(&ctx, &c, 2, 0) == MON_ERROR && c.skip == 0 && c.a == 0132 && c.d == 022 && c.t == 2 && c.x == 0556,
          "ND-100 327B function 2, A 0: P+1, 132B (MONWA j)");
    check(nd100_327(&ctx, &c, 2, 1) == MON_ERROR && c.skip == 0 && c.a == 0133, "ND-100 327B function 2, A 1: 133B (MONWA k)");
    check(nd100_327(&ctx, &c, 2, 2) == MON_ERROR && c.skip == 0 && c.a == 0133, "ND-100 327B function 2, A 2: 133B (MONWB h)");
    /* (UTILITY)ZSB0001 on lane 2 as SYSTEM (MON lane high, 2026-12-22, guest MON trace): after its 1B on 101B gave
     * end of file, 327B at 15141B with A 2, D 7000B, T 2, X 44714B came back at P+1 with A 133B and D T X kept */
    check(nd100_327(&ctx, &c, 2, 2) == MON_ERROR && c.skip == 0 && c.a == 0133 && c.d == 022 &&
              c.t == 2 && c.x == 0556,
          "ND-100 327B function 2, A 2: D T X kept (ZSB0001 on lane 2)");
    check(nd100_327(&ctx, &c, 2, 077) == MON_ERROR && c.skip == 0 && c.a == 0133, "ND-100 327B function 2, A 77B: 133B (MONWB i)");
    check(nd100_327(&ctx, &c, 2, 0116) == MON_ERROR && c.skip == 0 && c.a == 0132, "ND-100 327B function 2, A 116B not open: 132B (MONWB g)");
    check(nd100_327(&ctx, &c, 1, 0) == MON_ERROR && c.skip == 0 && c.a == 0132, "ND-100 327B function 1, A 0: 132B (MONWA l)");
    /* nd-lang lane B MF327 (2026-12-22, ue-installer-commands-lane2 item 2a), as SYSTEM with
     * T 1, X 33B, D 22B: function 1 on a logical device that is not a mass-storage file gives
     * 133B at P+1, D T X as loaded - the same LOGPH path as function 2 (MFFSC 111640B). */
    check(nd100_327(&ctx, &c, 1, 073) == MON_ERROR && c.skip == 0 && c.a == 0133 && c.d == 022 &&
              c.t == 1,
          "ND-100 327B function 1, A 73B: 133B (MF327)");
    check(nd100_327(&ctx, &c, 1, 1) == MON_ERROR && c.skip == 0 && c.a == 0133,
          "ND-100 327B function 1, A 1: 133B (MF327)");
    /* MONWA row i: function 3 skipped, A D T X as loaded, and the 16 words at X (all 177777B
     * before) held "(PACK-ONE:SYSTEM)QQWA:DATA;1" and an apostrophe, the byte after it kept:
     * 024120 040503 045455 047516 042472 051531 051524 042515 024521 050527 040472 042101
     * 052101 035461 023777 177777. This test's file lies in the folder of user TESTUSER, so the
     * same shape with that user: 31 bytes, the 32nd (the low byte of word 17B) kept. */
    {
        static const char want_text[] = "(PACK-ONE:TESTUSER)QQWA:DATA;1'";
        uint16_t want[17];
        for (int i = 0; i < 17; i++) {
            const uint16_t hi = 2 * i < 31 ? (uint8_t)want_text[2 * i] : 0377u;
            const uint16_t lo = 2 * i + 1 < 31 ? (uint8_t)want_text[2 * i + 1] : 0377u;
            want[i] = (uint16_t)((hi << 8) | lo);
        }
        for (int i = 0; i < 17; i++) m50_mem[0556 + i] = 0177777u;
        const MonResult r = nd100_327(&ctx, &c, 3, f);
        int same = 1;
        for (int i = 0; i < 17; i++) same &= m50_mem[0556 + i] == want[i];
        check(r == MON_SUCCESS && c.skip == 1 && c.a == f && c.d == 022 && c.t == 3 && c.x == 0556 && same &&
                  !ctx.halt_requested,
              "ND-100 327B function 3: skip, the full name and an apostrophe byte by byte at X (MONWA i)");
    }
    /* nd-lang probe M327F on lane 2 (2026-12-23), D 22B, X the buffer filled with 177777B: function 4 on a file opened
     * with access 0 skipped with A as loaded, D 140000B (TYPRING), T 4, X 1 (GTYPR's status), the words at X kept;
     * on the terminal (A 1) D 114054B, X 3. A file opened with another access was not measured: stopped by name. */
    {
        for (int i = 0; i < 16; i++)
            m50_mem[0556 + i] = 0177777u;
        const MonResult r = nd100_327(&ctx, &c, 4, f);
        check(r == MON_ERROR && ctx.halt_requested, "ND-100 327B function 4 on a file opened with "
                                                    "access 2: stopped by name (not measured)");
        check(nd100_open(&ctx, &c, "\"QQWF\"'", "DATA'", 0) == MON_SUCCESS && c.skip == 1,
              "ND-100 50B make QQWF:DATA, access 0");
        const uint16_t g = c.a;
        int kept = 1;
        for (int i = 0; i < 16; i++)
            m50_mem[0556 + i] = 0177777u;
        const MonResult r2 = nd100_327(&ctx, &c, 4, g);
        for (int i = 0; i < 16; i++)
            kept &= m50_mem[0556 + i] == 0177777u;
        check(r2 == MON_SUCCESS && c.skip == 1 && c.a == g && c.d == 0140000u && c.t == 4 &&
                  c.x == 1 && kept,
              "ND-100 327B function 4 on a file opened with access 0: D 140000B, X 1, the buffer "
              "kept (M327F e)");
        check(nd100_327(&ctx, &c, 4, 1) == MON_SUCCESS && c.skip == 1 && c.a == 1 &&
                  c.d == 0114054u && c.t == 4 && c.x == 3,
              "ND-100 327B function 4 on the terminal: D 114054B, X 3 (M327F f)");
        mon_file_close((int)g);
    }
    mon_file_close((int)f);
}

/* 254B, 152B and 250B from an ND-100 program (nd-lang probe MONWD on lane 2, from terminal 1 and
 * terminal 39; nd-lang docs/measurements/nd100-calling-forms-batch3-2026-12-09.md). */
static MonResult nd100_regs(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t a, uint16_t x) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = a; c->d = 022; c->t = 033; c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* 151B from an ND-100 program (nd-lang probe MONMC on lane 2, SYSTEM on terminal 1, 2026-12-11;
 * nd-lang docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md): A a one-word list holding
 * the address of the name; P+1 with A the RT description address, 177777B for a name no RT program
 * has. */
static void put_name151(const char* text) {
    memset(&m50_mem[0320], 0, 8u);
    for (size_t i = 0; text[i] != '\0' && i < 8u; i++) {
        const uint16_t ch = (uint8_t)text[i];
        m50_mem[0320 + i / 2u] = (uint16_t)((i & 1u) ? (m50_mem[0320 + i / 2u] | ch) : (ch << 8));
    }
    m50_mem[0300] = 0320;
}

static void test_nd100_151B(void) {
    MonContext ctx; MonNd100 c;
    char why[160];
    MonRtProgram* p = NULL;
    printf("== 151B GetRTAddress, ND-100 form (nd-lang MONMC) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    memset(m50_mem, 0, sizeof m50_mem);
    put_name151("BAK01'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 023337, "ND-100 151B BAK01': P+1, A 023337B (MONMC E)");
    check(mon_rt_declare("MONMC", &p, why, sizeof why) == 0 && p, "declare MONMC");
    if (p) {
        put_name151("MONMC'");
        check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.skip == 0 && c.a == (uint16_t)p->address,
              "ND-100 151B an RT program the RT LOADER made: its RT description address (MONMC D)");
        (void)mon_rt_free("MONMC");
    }
    put_name151("DUMMY'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 012071, "ND-100 151B DUMMY', SINTRAN's own idle RT program: P+1, A 012071B (MONMC A)");
    put_name151("STSIN'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 012117, "ND-100 151B STSIN': P+1, A 012117B (nd-lang probe RTA151, 2026-12-18)");
    /* The rest of SINTRAN's generated RT programs, from the L07 carve (mon_rt_table.h; RTERR, TIMRT,
     * XROUT and BCH01 at the addresses lane 2's LIST-RT-PROGRAMS printed, NDInsight
     * .../L-VSX-500/inputs/list-rt-programs.txt) */
    put_name151("RTERR'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && !ctx.halt_requested && c.a == 012145,
          "ND-100 151B RTERR': A 012145B (the carved RT table)");
    put_name151("TIMRT'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 012221, "ND-100 151B TIMRT': A 012221B");
    put_name151("XROUT'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 014411, "ND-100 151B XROUT': A 014411B");
    put_name151("BCH01'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 030505, "ND-100 151B BCH01': A 030505B");
    put_name151("XFTRAD'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 0177777,
          "ND-100 151B XFTRAD': an RT LOADER program of the carved pack, not loaded here: A 177777B");
    put_name151("NOSUCH'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 0177777, "ND-100 151B NOSUCH': P+1, A 177777B (MONMC F)");
    put_name151("DUMMYXY");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 0177777,
          "ND-100 151B seven letters, no apostrophe, no such program: A 177777B (MONMC H)");
    put_name151("bak01'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_SUCCESS && c.a == 0177777,
          "ND-100 151B small letters: A 177777B (MONMC G)");
    put_name151("'");
    check(nd100_regs(&ctx, &c, 0151, 0300, 044) == MON_ERROR && ctx.halt_requested,
          "ND-100 151B an empty name: not measured, stops by name (M117)");
    console->logged_in = console_in;
}

static void test_nd100_254B_152B_250B(void) {
    MonContext ctx; MonNd100 c;
    char path[1024], saved[8192];
    size_t saved_len = 0;
    FILE* f;
    printf("== 254B, 152B, 250B, ND-100 forms (nd-lang MONWD) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;   /* MONWD: SYSTEM on terminal 1 */

    /* 254B: A 1, D BAK01 (023337B), T X as loaded, P+1; the same from terminal 39 */
    memset(m50_mem, 0, sizeof m50_mem);
    check(nd100_regs(&ctx, &c, 0254, 011, 044) == MON_SUCCESS && c.skip == 0 && c.a == 1 && c.d == 023337 &&
              c.t == 033 && c.x == 044, "ND-100 254B on terminal 1: A 1, D 023337B, P+1 (MONWD a)");
    static MonSession s39;
    mon_session_init(&s39);
    check(mon_session_add(&s39, 39) == 39, "terminal 39");
    s39.logged_in = true;
    MonSession* before = mon_session_serve(&s39);
    check(nd100_regs(&ctx, &c, 0254, 011, 044) == MON_SUCCESS && c.skip == 0 && c.a == 1 && c.d == 023337,
          "ND-100 254B on terminal 39: A 1, D 023337B, BAK01 of terminal 1 (MONWD a, terminal 39)");
    /* MONWD as LANE2 on terminal 1 (lane-2 run EUW2, 2026-12-22): A 1, D 023337B, the same as SYSTEM */
    {
        char keep_user[sizeof console->user];
        memcpy(keep_user, console->user, sizeof keep_user);
        snprintf(console->user, sizeof console->user, "%s",
                 "LANE2"); /* the user name 254B would read */
        check(nd100_regs(&ctx, &c, 0254, 011, 044) == MON_SUCCESS && c.skip == 0 && c.a == 1 &&
                  c.d == 023337 && c.t == 033 && c.x == 044,
              "ND-100 254B as LANE2 on terminal 1: A 1, D 023337B, P+1 (MONWD, EUW2)");
        memcpy(console->user, keep_user, sizeof keep_user);
    }
    (void)mon_session_serve(before);
    mon_error_device_set(5);
    check(nd100_regs(&ctx, &c, 0254, 011, 044) == MON_ERROR && ctx.halt_requested,
          "ND-100 254B with error device 5: not measured, stops by name (M104)");
    mon_system()->error_device_set = false;
    console->logged_in = false;
    /* nd-lang probe MONWD on terminal 39 after terminal 1 logged out (WHO-IS-ON: 39 and 670 only;
     * docs/measurements/moncall-254b-no-user-on-1-lane2-2026-12-13.md): A 1, D 0, T X as loaded, P+1 */
    check(nd100_regs(&ctx, &c, 0254, 011, 044) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 &&
              c.a == 1 && c.d == 0 && c.t == 033 && c.x == 044,
          "ND-100 254B with no user on terminal 1: A 1, D 0, P+1 (MONWD a, terminal 1 logged out)");
    console->logged_in = true;

    /* 152B: A a list, word 0 the address of the cell with the RT description address */
    m50_mem[0300] = 0310;
    m50_mem[0310] = 0;
    check(nd100_regs(&ctx, &c, 0152, 0300, 044) == MON_SUCCESS && c.skip == 0 && c.t == 0 && c.a == 001004 &&
              c.d == 0136061 && c.x == 044, "ND-100 152B cell 0 on terminal 1: BAK01 in T A D, P+1 (MONWD c)");
    m50_mem[0310] = 023365;
    check(nd100_regs(&ctx, &c, 0152, 0300, 044) == MON_SUCCESS && c.t == 0 && c.a == 001004 && c.d == 0136062,
          "ND-100 152B cell 023365B: BAK02 (MONWD c on terminal 39)");
    MonRtProgram* p = NULL;
    char why[160];
    check(mon_rt_declare("ERS3WD", &p, why, sizeof why) == 0 && p, "declare ERS3WD");
    if (p) {
        m50_mem[0310] = (uint16_t)p->address;
        check(nd100_regs(&ctx, &c, 0152, 0300, 044) == MON_SUCCESS && c.t == 1 && c.a == 051117 && c.d == 032704,
              "ND-100 152B an RT program of six characters: ERS3WD in T A D (MONWD d)");
        (void)mon_rt_free("ERS3WD");
    }
    check(mon_rt_declare("CHATSER", &p, why, sizeof why) == 0 && p, "declare CHATSER");
    if (p) {
        m50_mem[0310] = (uint16_t)p->address;
        check(nd100_regs(&ctx, &c, 0152, 0300, 044) == MON_ERROR && ctx.halt_requested,
              "ND-100 152B a name of seven characters: not measured, stops by name (M104)");
        (void)mon_rt_free("CHATSER");
    }
    m50_mem[0310] = 014567;
    check(nd100_regs(&ctx, &c, 0152, 0300, 044) == MON_ERROR && ctx.halt_requested,
          "ND-100 152B an address of no program: not measured, stops by name (M104)");

    /* 250B: X the user name; skip, A the user index, T the directory index */
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "rb");
    if (f) { saved_len = fread(saved, 1, sizeof saved, f); fclose(f); }
    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    fputs("{ \"users\": [\n"
          "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
          "  { \"name\": \"UTILITY\", \"directory_index\": 0, \"user_index\": 2 },\n"
          "  { \"name\": \"RT\", \"directory_index\": 0, \"user_index\": 5 },\n"
          "  { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 },\n"
          "  { \"name\": \"TEST\", \"directory_index\": 0, \"user_index\": 8 },\n"
          "  { \"name\": \"OTHERDIR\", \"directory_index\": 1, \"user_index\": 3 }\n"
          "] }\n", f);
    fclose(f);
    m50_text(0100, "RONNY'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 7 && c.t == 0 &&
              c.d == 022 && c.x == 0100, "ND-100 250B RONNY: skip, A 7, T 0, D X as loaded (MONWD i)");
    m50_text(0100, "TEST'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 010 && c.t == 0,
          "ND-100 250B TEST: A 10B (MONWD j)");
    m50_text(0100, "SYSTEM'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.t == 0,
          "ND-100 250B SYSTEM: A 0 (MONWD k)");
    m50_text(0100, "ZZNOUSER'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 047 && c.t == 033 && c.x == 0100,
          "ND-100 250B a name that is no user: 047B at P+1 (MONWA d)");
    m50_text(0100, "RT'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 073,
          "ND-100 250B RT: 073B at P+1 (MONWB b)");
    m50_text(0100, "OTHERDIR'");
    check(nd100_regs(&ctx, &c, 0250, 011, 0100) == MON_ERROR && ctx.halt_requested,
          "ND-100 250B a user in directory 1: not measured, stops by name (M104)");
    f = fopen(path, "wb");
    if (f) { if (saved_len) fwrite(saved, 1, saved_len, f); fclose(f); }
    if (!saved_len) unlink(path);
    console->logged_in = console_in;
    mon_session_remove(&s39);   /* terminal 39 free again for the tests after this one (215B) */
}

/* The fourth batch of ND-100 forms, as SINTRAN III VSX/500 L answered nd-lang probes MONWE, MONWF and
 * MONWG on lane 2 (nd-lang docs/measurements/nd100-calling-forms-batch4-2026-12-09.md), SYSTEM on
 * terminal 1. */
static MonResult nd100_end_call(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t a, uint16_t t,
                                uint16_t ret) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = a; c->d = 023337; c->t = t; c->x = 01434;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    ctx->return_address = ret;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    const MonResult r = mon_nd100_dispatch(ctx, c);
    mon_file_table_set_console(NULL);
    return r;
}

extern MonResult mon_133B_ExitFromSegment(MonContext* ctx); /* the ND-500 entry (registry) */

static void test_nd100_batch4(void) {
    MonContext ctx; MonNd100 c;
    printf("== 142B, 134B, 140B, 237B, 274B, 215B, 244B, ND-100 forms (nd-lang MONWE, MONWF, MONWG) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;

    /* 142B: the program ends with ERROR 00 AT (the address after the MON), ILLEGAL MONITOR CALL, 142 */
    check(nd100_end_call(&ctx, &c, 0142, 032463, 064, 010) == MON_SUCCESS && ctx.program_ended &&
              ctx.halt_requested &&
              strcmp(out_text, "\r\n  ERROR 00 AT     10; ILLEGAL MONITOR CALL\r\n    142\r\n\r\n") == 0,
          "ND-100 142B: ERROR 00 AT 10; ILLEGAL MONITOR CALL / 142, the program ends (MONWG)");
    check(mon_session()->last_error.end_tail_written,
          "ND-100 142B: the end is marked as written whole, the command loop's CR LF included");
    /* The error device's report after an ILLEGAL MONITOR CALL end, for the host to print after its @
     * (mon_error_report_take), as for 65B: CR LF, "ERROR   * 15B:0B * <date> * BAKnn.<the address after the
     * MON>B", then "SINTRAN III Runtime System", "Illegal monitor call" and "Monitor call number...<n>B", each
     * indented 10 and ending CR LF. Lane 2: 142B (MONWG, nd100-calling-forms-batch4-2026-12-09.md) and 105B
     * (UE-PSERVER-C03 on terminal 1, MON lane low 2026-12-23, WSL ~/laneB-keep/qps56: "BAK01.146252B",
     * "Monitor call number...105B"; from terminal 39 the console got it with BAK02, 215b-105b-other-user-2026-12-18.md). */
    {
        char rep[512];
        char bak[24];
        const size_t n = mon_error_report_take(rep, sizeof rep);
        static const char head[] = "\r\nERROR   * 15B:0B * ";
        static const char tail[] =
            "\r\n          SINTRAN III Runtime System\r\n          Illegal monitor call\r\n"
            "          Monitor call number...142B\r\n";
        snprintf(bak, sizeof bak, " * BAK%02u.10B", (unsigned)mon_session()->background_no);
        const size_t hl = sizeof head - 1u, bl = strlen(bak), tl = sizeof tail - 1u;
        check(n == hl + 19u + bl + tl && strncmp(rep, head, hl) == 0 && rep[hl + 4] == '-' &&
                  rep[hl + 13] == ':' && strncmp(rep + hl + 19u, bak, bl) == 0 &&
                  strcmp(rep + n - tl, tail) == 0,
              "ND-100 142B: the error device's report, 15B:0B, BAKnn.10B, Monitor call "
              "number...142B");
        check(mon_error_report_take(rep, sizeof rep) == 0u, "the report is taken once");
        /* another error device: not measured, stops by name before anything is printed */
        uint16_t had = 1u;
        const bool had_set = mon_error_device_get(&had);
        mon_error_device_set(037u);
        check(nd100_end_call(&ctx, &c, 0142, 032463, 064, 010) != MON_SUCCESS && ctx.halt_requested &&
                  !ctx.program_ended && out_text[0] == '\0' && mon_error_report_take(rep, sizeof rep) == 0u,
              "ND-100 142B with error device 37B: the report is not measured, stops by name, nothing printed");
        mon_error_device_set(had_set ? had : 1u);
    }
    mon_last_error_program_start();
    check(!mon_session()->last_error.end_tail_written, "a program start clears the mark of the end written whole");
    /* 342B (T the function) and 212B (A the address of the segment number): the same end, with their
     * numbers (nd-lang MONGB, MONGI; MONGD, MONGG, MONGH; 2026-12-10) */
    check(nd100_end_call(&ctx, &c, 0342, 0, 3, 054) == MON_SUCCESS && ctx.program_ended && ctx.halt_requested &&
              strcmp(out_text, "\r\n  ERROR 00 AT     54; ILLEGAL MONITOR CALL\r\n    342\r\n\r\n") == 0,
          "ND-100 342B function 3: ERROR 00 AT 54; ILLEGAL MONITOR CALL / 342, the program ends (MONGB)");
    check(mon_session()->last_error.end_tail_written,
          "ND-100 342B: the end is marked as written whole, the command loop's CR LF included");
    m50_mem[0300] = 5;
    check(nd100_end_call(&ctx, &c, 0212, 0300, 0264, 054) == MON_SUCCESS && ctx.program_ended && ctx.halt_requested &&
              strcmp(out_text, "\r\n  ERROR 00 AT     54; ILLEGAL MONITOR CALL\r\n    212\r\n\r\n") == 0,
          "ND-100 212B segment 5: ERROR 00 AT 54; ILLEGAL MONITOR CALL / 212, the program ends (MONGD)");
    /* 133B ExitFromSegment from a background program of SYSTEM on terminal 1, L the return address: T 0, 177777B
     * and 001002B (seg2 in the high byte, seg1 in the low byte) all ended the program with ERROR 00 AT 4; ILLEGAL
     * MONITOR CALL / 133 (nd-lang probes M133A, M133B, M133C, MON lane low boot 3, WSL ~/mlow-b3/run). Another user
     * was not measured and stops by name. */
    {
        char had_user[sizeof mon_session()->user];
        snprintf(had_user, sizeof had_user, "%s", mon_session()->user);
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
        static const uint16_t segs[] = {0u, 0177777u, 001002u};
        for (size_t i = 0; i < sizeof segs / sizeof segs[0]; i++) {
            check(nd100_end_call(&ctx, &c, 0133, 0, segs[i], 04) == MON_SUCCESS && ctx.program_ended &&
                      ctx.halt_requested &&
                      strcmp(out_text, "\r\n  ERROR 00 AT      4; ILLEGAL MONITOR CALL\r\n    133\r\n\r\n") == 0,
                  "ND-100 133B: ERROR 00 AT 4; ILLEGAL MONITOR CALL / 133, the program ends (M133A-C)");
        }
        {
            char rep[512];
            check(mon_error_report_take(rep, sizeof rep) > 0u && strstr(rep, "Monitor call number...133B\r\n") != NULL,
                  "ND-100 133B: the error device's report names 133B");
        }
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "LANE2");
        check(nd100_end_call(&ctx, &c, 0133, 0, 0, 04) != MON_SUCCESS && ctx.halt_requested && !ctx.program_ended &&
                  out_text[0] == '\0',
              "ND-100 133B from another user than SYSTEM: not measured, stops by name, nothing printed");
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0133;
        check(mon_133B_ExitFromSegment(&ctx) == MON_ERROR && ctx.halt_requested,
              "133B from an ND-500 program: not measured, stops by name");
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", had_user);
    }
    /* 124B ForceReserve from a background program (not an RT program), A the list of the addresses of 601B, 0, 0:
     * the program ends with ERROR 00 AT 12; ILLEGAL MONITOR CALL / 124 (nd-lang probe MPAQ, round 24) */
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = 0400; m50_mem[0301] = 0401; m50_mem[0302] = 0402;
    m50_mem[0400] = 0601; m50_mem[0401] = 0; m50_mem[0402] = 0;
    check(nd100_end_call(&ctx, &c, 0124, 0300, 3, 012) == MON_SUCCESS && ctx.program_ended && ctx.halt_requested &&
              strcmp(out_text, "\r\n  ERROR 00 AT     12; ILLEGAL MONITOR CALL\r\n    124\r\n\r\n") == 0,
          "ND-100 124B 601B 0 0 from a background program: ERROR 00 AT 12; ILLEGAL MONITOR CALL / 124 (MPAQ)");
    /* device 1, output part (MON lane high's probe MRGC, boot 419): the same end, BMCAL refuses before the routine */
    m50_mem[0400] = 1; m50_mem[0401] = 1;
    check(nd100_end_call(&ctx, &c, 0124, 0300, 3, 012) == MON_SUCCESS && ctx.program_ended &&
              strcmp(out_text, "\r\n  ERROR 00 AT     12; ILLEGAL MONITOR CALL\r\n    124\r\n\r\n") == 0,
          "ND-100 124B 1 1 0 from a background program: ERROR 00 AT n; ILLEGAL MONITOR CALL / 124 (MRGC)");
    /* 331B: A the parameter list (addresses: the function, the parameter array, the amount word). The amount word is
     * set to 0 first. Lane 2 (nd-lang probe MONHA, then nd100x debugger stops in MSYSU, L entry 132567B, 2026-12-22):
     * a background program of SYSTEM passes the rights test (BACKGROUND 1, PASSTYPE 2); a function 0 or above 17B goes
     * to ILFNC (132645B LDA 101) and comes back at P+1 with A 106160B (UKFNC), D T X as loaded. Functions 1 to 17B
     * (the DIMIR functions; ER-S3WD-MANA-D01 gives 17B and goes on on lane 2) are not measured and stop by name. */
    {
        char user_was[sizeof console->user];
        memcpy(user_was, console->user, sizeof user_was);
        snprintf(console->user, sizeof console->user, "SYSTEM");
        /* Function 17B (D9FLE, the 9FLEA interface to ERS) with an amount word of 2, as ER-S3WD-MANA-D01 gives it:
         * lane 2 debugger stops at D9FLE (132720B), FIN (132723B), OUT2 and OUT1: A 0 and the skip return. */
        memset(m50_mem, 0, sizeof m50_mem);
        m50_mem[0300] = 0350;
        m50_mem[0301] = 0320;
        m50_mem[0302] = 0310;
        m50_mem[0350] = 017;
        m50_mem[0310] = 2;
        m50_mem[0320] = 0117000;
        check(nd100_regs(&ctx, &c, 0331, 0300, 0) == MON_SUCCESS && !ctx.halt_requested &&
                  c.skip == 1 && c.a == 0 && m50_mem[0310] == 0,
              "ND-100 331B function 17B, 2 words: amount word 0, the skip return, A 0 (lane 2 "
              "debugger, ER-S3WD)");
        m50_mem[0310] = 3;
        check(nd100_regs(&ctx, &c, 0331, 0300, 0) == MON_ERROR && ctx.halt_requested,
              "ND-100 331B function 17B, 3 words: not measured, stops by name");
        const uint16_t functions[4] = {0, 020, 1, 016};
        for (int i = 0; i < 4; i++)
        {
            memset(m50_mem, 0, sizeof m50_mem);
            m50_mem[0300] = 0350;
            m50_mem[0301] = 0320;
            m50_mem[0302] = 0310;
            m50_mem[0350] = functions[i];
            m50_mem[0310] = 0177777;
            const MonResult r = nd100_regs(&ctx, &c, 0331, 0300, 0);
            if (i < 2)
                check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0106160 &&
                          c.d == 022 && c.t == 033 && c.x == 0 && m50_mem[0310] == 0,
                      i == 0 ? "ND-100 331B function 0: amount word 0, A 106160B (UKFNC) at P+1 "
                               "(MONHA, debugger)"
                             : "ND-100 331B function 20B: amount word 0, A 106160B (UKFNC) at P+1");
            else
                check(r == MON_ERROR && ctx.halt_requested,
                      i == 2 ? "ND-100 331B function 1 (a DIMIR function): not measured, stops by "
                               "name (M113)"
                             : "ND-100 331B function 16B (a DIMIR function): not measured, stops "
                               "by name (M113)");
        }
        snprintf(console->user, sizeof console->user, "RONNY");
        m50_mem[0300] = 0; m50_mem[0302] = 0310; m50_mem[0310] = 5;
        check(nd100_regs(&ctx, &c, 0331, 0300, 0) == MON_ERROR && ctx.halt_requested && m50_mem[0310] == 5,
              "ND-100 331B another user: not measured, stops by name, nothing written (M113)");
        memcpy(console->user, user_was, sizeof user_was);
    }
    /* 134B: the program ends with USER BREAK AT and the address after the MON */
    check(nd100_end_call(&ctx, &c, 0134, 020, 0343, 012) == MON_SUCCESS && ctx.program_ended &&
              ctx.halt_requested && strcmp(out_text, "\r\nUSER BREAK AT      12B\r\n") == 0,
          "ND-100 134B: USER BREAK AT 12B, the program ends (MONWF)");

    /* 140B: A a list (device, part); P+1 with the status in A, D T X as loaded */
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = 0310; m50_mem[0301] = 0311;
    m50_mem[0310] = 1; m50_mem[0311] = 0;
    check(nd100_regs(&ctx, &c, 0140, 0300, 044) == MON_SUCCESS && c.skip == 0 && c.a == 023337 && c.d == 022 &&
              c.t == 033 && c.x == 044, "ND-100 140B device 1 input part: A 023337B, P+1 (MONWE j)");
    m50_mem[0311] = 1;
    check(nd100_regs(&ctx, &c, 0140, 0300, 044) == MON_SUCCESS && c.skip == 0 && c.a == 023337,
          "ND-100 140B device 1 output part: A 023337B (MONWE k)");
    m50_mem[0310] = 0777; m50_mem[0311] = 0;
    check(nd100_regs(&ctx, &c, 0140, 0300, 044) == MON_SUCCESS && c.skip == 0 && c.a == 0177777 && c.x == 044,
          "ND-100 140B device 777B: A 177777B (MONWE l)");

    /* 274B: X the name; skip, A the object index, D the next version, T directory and user. The
     * logged-in user must be in the root's user list: a list of its own, put back afterwards. */
    char path[1024], saved[8192];
    size_t saved_len = 0;
    FILE* f;
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "rb");
    if (f) { saved_len = fread(saved, 1, sizeof saved, f); fclose(f); }
    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    fprintf(f, "{ %cusers%c: [ { %cname%c: %c%s%c, %cdirectory_index%c: 0, %cuser_index%c: 3 } ] }",
            34, 34, 34, 34, 34, mon_config_get_current_user(), 34, 34, 34, 34, 34);
    fclose(f);
    make_file("M274N.DATA", 10);
    memset(m50_mem, 0, sizeof m50_mem);
    m50_text(0100, "M274N:DATA'");
    check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_SUCCESS && c.skip == 1 && c.d == c.a && c.x == 0100,
          "ND-100 274B a file there: skip, D the same index as A, X as loaded (MONWE g)");
    unsigned di = 9, ui = 9, oi = 9;
    char why[200];
    check(mon_file_indexes_of_name("M274N:DATA", &di, &ui, &oi, why, sizeof why) == 0 && c.a == oi &&
              c.t == (uint16_t)((di << 8) | ui), "ND-100 274B: A the object index, T directory and user index");
    m50_text(0100, "ZZNOFIL:DATA'");
    check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 056 && c.d == 022 &&
              c.t == 033 && c.x == 0100, "ND-100 274B no such file: 056B at P+1 (MONWE h)");
    m50_text(0100, "M274N'");
    check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 056,
          "ND-100 274B no type, no :SYMB of the name: 056B (MONWE i)");
    m50_text(0100, "M274:DATA'");
    check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && ctx.halt_requested,
          "ND-100 274B an abbreviated name: not measured, stops by name (M105)");
    /* A user part (nd-lang probe MFIX, lane 2, as SYSTEM, docs/measurements/274b-ssy-lane2-2026-12-17.md):
     * (RONNY)TEST:SYMB' another user's file: skip, A the object index, D the same, T 0 and the user index 7, X as
     * loaded; (SYSTEM)FMAC-1408D:PROG' the own user named: skip as without it; (RONNY)ZZNONE:DATA' 056B and
     * (NOUSER)X:DATA' 047B at P+1. SSY-SERVER-A05 gives (ND-OPERATIONS)SSY-SYSF-A05:DATA. */
    {
        char odir[700];
        f = fopen(path, "w");
        if (!f) { check(0, "the list can be made"); return; }
        fprintf(f,
                "{ %cusers%c: [ { %cname%c: %c%s%c, %cdirectory_index%c: 0, %cuser_index%c: 3 }, "
                "{ %cname%c: %cOTHER%c, %cdirectory_index%c: 0, %cuser_index%c: 7 }, "
                "{ %cname%c: %cNOPG%c, %cdirectory_index%c: 0, %cuser_index%c: 10, "
                "%cndfs.pages_reserved%c: 0 } ] }",
                34, 34, 34, 34, 34, mon_config_get_current_user(), 34, 34, 34, 34, 34, 34, 34, 34,
                34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34);
        fclose(f);
        snprintf(odir, sizeof odir, "%s/OTHER", root);
        mkdir(odir, 0700);
        snprintf(odir, sizeof odir, "%s/OTHER/T274.DATA", root);
        f = fopen(odir, "wb");
        if (f) { fputs("0123456789", f); fclose(f); }
        unsigned odi = 9, oui = 9, ooi = 9;
        m50_text(0100, "(OTHER)T274:DATA'");
        const MonResult r1 = nd100_regs(&ctx, &c, 0274, 011, 0100);
        const int h1 = ctx.halt_requested;
        const uint16_t a1 = c.a, t1 = c.t;
        check(r1 == MON_SUCCESS && !h1 && c.skip == 1 && c.d == c.a && c.x == 0100 && (t1 & 0377u) == 7u &&
                  (t1 >> 8) == 0u, "ND-100 274B another user's file by its user: skip, T 0 and its user index (MFIX A)");
        (void)ooi; (void)odi; (void)oui; (void)a1;
        /* The main directory named as well: INSTALL-ADA-A00 on lane 2 as SYSTEM gave 274B
         * "(PACK-ONE:ADA-COMMON)X-COM-SCRATCH--X:0123'" right after 221B made that file and 237B set it, and took the
         * skip with A 0, D 0, T 000012B: directory 0, and 12B, the user index 213B gave for ADA-COMMON just before; a
         * second make of the file later gave A 1, D 1 (its 221B D 005001B where the first had 005000B), the same T
         * (application lane, ~/app-l2/ada6/emulator.err, [GMON 274B] P=053356). So the directory part changes
         * nothing: the answer is that of "(ADA-COMMON)X-COM-SCRATCH--X:0123'". */
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, "(PACK-ONE:OTHER)T274:DATA'");
        check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_SUCCESS && !ctx.halt_requested &&
                  c.skip == 1 && c.a == a1 && c.d == a1 && c.t == t1 && c.x == 0100,
              "ND-100 274B (PACK-ONE:USER)NAME:TYPE: the answer of (USER)NAME:TYPE "
              "(INSTALL-ADA-A00, lane 2)");
        if (ctx.halt_requested)
            printf("     halt: %s\n", ctx.halt_reason ? ctx.halt_reason : "-");
        char me_part[96];
        snprintf(me_part, sizeof me_part, "(%s)M274N:DATA'", mon_config_get_current_user());
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, me_part);
        check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                  c.a == oi && (c.t & 0377u) == 3u, "ND-100 274B the own user named: skip as without it (MFIX B)");
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, "(OTHER)ZZNONE:DATA'");
        check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                  c.a == 056, "ND-100 274B another user, no such file: 056B (MFIX C)");
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, "(NOUSER)X:DATA'");
        check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                  c.a == 047, "ND-100 274B no such user: 047B (MFIX D)");
        /* nd-lang probe M2FI on lane 2 (2026-12-22, as SYSTEM), the names the programs give: (SYSTEM)FLOPPY-4',
         * (SYSTEM)MAG-TAPE-0' and (SYSTEM)MAG-TAPE-4' (BACKUP-H06, BACKUP-SYS-I05, P-BACKUP-25I) 056B at P+1;
         * (RT)SSY-SYSF-A05:DATA' 073B, RT having no pages, as ND-OPERATIONS in the sintranx root has none
         * (SSY-SERVER-A05 gives (ND-OPERATIONS)SSY-SYSF-A05:DATA); (RONNY)ZZNOFIL:DATA' 056B. */
        char sys_part[96];
        snprintf(sys_part, sizeof sys_part, "(%s)MAG-TAPE-4'", mon_config_get_current_user());
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, sys_part);
        check(
            nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && !ctx.halt_requested &&
                c.skip == 0 && c.a == 056,
            "ND-100 274B the own user named, a name with no type that is not there: 056B (M2FI c)");
        snprintf(odir, sizeof odir, "%s/NOPG", root);
        mkdir(odir, 0700);
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, "(NOPG)SSY-SYSF-A05:DATA'");
        check(nd100_regs(&ctx, &c, 0274, 011, 0100) == MON_ERROR && !ctx.halt_requested &&
                  c.skip == 0 && c.a == 073,
              "ND-100 274B a user with no pages, no such file: 073B (M2FI f)");
        rmdir(odir);
        if (ctx.halt_requested) printf("     halt: %s\n", ctx.halt_reason ? ctx.halt_reason : "?");
        snprintf(odir, sizeof odir, "%s/OTHER/T274.DATA", root);
        remove(odir);
    }

    /* 70B SET-FILE-ACCESS from an ND-100 program (nd-lang probe MONSF, lane 2, SYSTEM; the form the 16 installation
     * programs pass on their own open MODE file): done, nothing printed, P+1, A D T X as loaded; refusals after an
     * empty line; a parameter left out asks at the terminal on SINTRAN, not built: stops by name */
    {
        static const char* const ok70[] = {"SET-FILE-ACCESS M274N:DATA RWACD,RWACD,RWACD'",
                                           "SET-FILE-ACCESS M274N:DATA,N,R,RWA'"};
        static const unsigned word70[] = {077777u, 0u << 10 | 1u << 5 | 7u};
        for (size_t k = 0; k < 2u; k++) {
            char hp[1024], owner[64], rwhy[200];
            unsigned word = 0;
            memset(m50_mem, 0, sizeof m50_mem);
            m50_text(03200, ok70[k]);
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            MonResult r70 = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            snprintf(hp, sizeof hp, "%s/%s/M274N.DATA", root, mon_config_get_current_user());
            check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 && c.d == 1 && c.t == 2 &&
                      c.x == 3 && out_text[0] == '\0' &&
                      mon_rights_of_file(hp, &word, owner, sizeof owner, rwhy, sizeof rwhy) == 0 &&
                      (word & 077777u) == word70[k],
                  k == 0u ? "ND-100 70B SET-FILE-ACCESS name RWACD,RWACD,RWACD: set, nothing printed, P+1 (MONSF 02)"
                          : "ND-100 70B SET-FILE-ACCESS name,N,R,RWA: set, P+1 (MONSF 03)");
        }
        static const char* const no70[] = {"SET-FILE-ACCESS ZZNOFIL:DATA,R,R,R'", "SET-FILE-ACCESS M274N:DATA,X,R,R'"};
        static const char* const said70[] = {"\r\nNO SUCH FILE NAME\r\n", "\r\nILLEGAL CHARACTER IN PARAMETER\r\n"};
        for (size_t k = 0; k < 2u; k++) {
            m50_text(03200, no70[k]);
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            MonResult r70 = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 && c.d == 1 &&
                      strcmp(out_text, said70[k]) == 0,
                  k == 0u ? "ND-100 70B SET-FILE-ACCESS no such file: NO SUCH FILE NAME, P+1 (MONSF 04)"
                          : "ND-100 70B SET-FILE-ACCESS letter X: ILLEGAL CHARACTER IN PARAMETER, P+1 (MONSF 05)");
        }
        m50_text(03200, "SET-FILE-ACCESS M274N:DATA,R,,'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 70B SET-FILE-ACCESS with a parameter left out: SINTRAN asks (MONSF 12), not built, stops by name");
    }

    /* 237B: X the file, T D A the letters; skip, the registers as loaded; 056B for no file */
    memset(m50_mem, 0, sizeof m50_mem);
    m50_text(0100, "M274N:DATA'");
    m50_text(0200, "R'"); m50_text(0210, "RW'"); m50_text(0220, "RWACD'");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.x = 0100; c.t = 0200; c.d = 0210; c.a = 0220;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0237;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0220 && c.d == 0210 &&
              c.t == 0200 && c.x == 0100, "ND-100 237B the own file: skip, A D T X as loaded (MONWE m)");
    m50_text(0100, "ZZNOFIL:DATA'");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.x = 0100; c.t = 0200; c.d = 0210; c.a = 0220;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0237;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 056 && c.d == 0210 && c.t == 0200,
          "ND-100 237B no such file: 056B at P+1 (MONWE n)");
    /* A missing file of a user with no pages, as SSY-SERVER-A05 gives (ND-OPERATIONS)SSY-SYSF-A05:DATA' with N'
     * (nd-lang probe M2SA on lane 2, 2026-12-22, as SYSTEM): (RT)SSY-SYSF-A05:DATA' 073B at P+1, D T as loaded,
     * RT having no pages there; (RONNY)ZZNOFIL:DATA' 056B. NOPG is such a user in this test's list (274B above). */
    {
        char nd[700];
        snprintf(nd, sizeof nd, "%s/NOPG", root);
        mkdir(nd, 0700);
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(0100, "(NOPG)SSY-SYSF-A05:DATA'");
        m50_text(0200, "N'");
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.x = 0100;
        c.t = 0200;
        c.d = 0200;
        c.a = 0200;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0237;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                  c.a == 073 && c.d == 0200 && c.t == 0200,
              "ND-100 237B a user with no pages, no such file: 073B at P+1 (M2SA a)");
        if (ctx.halt_requested)
            printf("     halt: %s\n", ctx.halt_reason ? ctx.halt_reason : "?");
        rmdir(nd);
        memset(m50_mem, 0, sizeof m50_mem); /* the letters the rows below use, as above */
        m50_text(0200, "R'");
        m50_text(0210, "RW'");
        m50_text(0220, "RWACD'");
    }
    /* 237B with a directory part (nd-lang MONGA i to p): PACK-ONE, an abbreviation of it or an empty
     * directory, and an empty user part, skip as the name without it; another directory 026B; no
     * such file 056B. */
    {
        static const struct { const char* name; int skip; unsigned a; const char* what; } dr[] = {
            {"(PACK-ONE:)M274N:DATA'", 1, 0220, "ND-100 237B (PACK-ONE:)NAME: skip (MONGA o)"},
            {"(PACK:)M274N:DATA'", 1, 0220, "ND-100 237B (PACK:)NAME, an abbreviation: skip (MONGA j)"},
            {"(NODIR:)M274N:DATA'", 0, 026, "ND-100 237B (NODIR:)NAME: 026B (MONGA k)"},
            {"(PACK-ONE:)ZZNOFIL:DATA'", 0, 056, "ND-100 237B (PACK-ONE:) and no such file: 056B (MONGA m)"},
        };
        for (size_t k = 0; k < sizeof dr / sizeof dr[0]; k++) {
            memset(m50_mem + 0100, 0, 060);
            m50_text(0100, dr[k].name);
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.x = 0100; c.t = 0200; c.d = 0210; c.a = 0220;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0237;
            MonResult rr = mon_nd100_dispatch(&ctx, &c);
            check(!ctx.halt_requested && c.skip == dr[k].skip && c.a == dr[k].a && c.d == 0210 && c.t == 0200 &&
                      (rr == MON_SUCCESS) == (dr[k].skip == 1), dr[k].what);
        }
    }
    /* 334B: A the error number, X the buffer; skip, the text and an apostrophe written, A D T X as
     * loaded (nd-lang MONGA rows a, b, f) */
    {
        static const struct { unsigned no; const char* text; } em[] = {
            {056, "NO SUCH FILE NAME'"},
            {01, "ERROR CODE OUTSIDE RANGE'"},
            {01000, "ND-500(0) error:  ND-500(0) open file table is full'"},
        };
        for (size_t k = 0; k < sizeof em / sizeof em[0]; k++) {
            for (unsigned w = 0; w < 0100; w++) m50_mem[0700 + w] = 0177777u;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = (uint16_t)em[k].no; c.d = 022; c.t = 033; c.x = 0700;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0334;
            MonResult rr = mon_nd100_dispatch(&ctx, &c);
            size_t n = strlen(em[k].text);
            int same = 1;
            for (size_t i = 0; i < n; i++) {
                uint16_t w = m50_mem[0700 + i / 2];
                unsigned b = (i & 1u) ? (w & 0377u) : (w >> 8);
                if (b != (unsigned char)em[k].text[i]) same = 0;
            }
            check(rr == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == em[k].no && c.d == 022 &&
                      c.t == 033 && c.x == 0700 && same,
                  "ND-100 334B: skip, the text and an apostrophe at X, A D T X as loaded (MONGA a, b, f)");
        }
    }
    f = fopen(path, "wb");
    if (f) { if (saved_len) fwrite(saved, 1, saved_len, f); fclose(f); }
    if (!saved_len) unlink(path);

    /* 215B: test_nd100_215B */

    /* 244B: T 0, X the buffer; skip, A 1, D T X as loaded, 25B words: the file layer's entry (the same
     * routine the COSMOS file server sends), PACK-ONE' in words 5 to 9 as lane 2 gave (MONWE row e),
     * words 0-4 and 13-18 0, words 19-20 the free pages (1 GB ceiling less the pages the files hold) */
    {
        uint32_t used = 0;
        char why[300];
        uint8_t entry[MON_FILE_DIR_ENTRY_BYTES];
        static const uint16_t name_words[5] = {050101, 041513, 026517, 047105, 023400};
        const int counted = mon_file_pages_used(&used, why, sizeof why) == 0;
        const uint32_t free_pages = MON_FILE_DIR_CEILING_PAGES - used;
        int words_ok = counted;
        memset(m50_mem, 0377, sizeof m50_mem);
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 0; c.d = 022; c.t = 0; c.x = 0400;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0244;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        for (int w = 0; w < 5; w++) if (m50_mem[0400 + w] != 0 || m50_mem[0405 + w] != name_words[w]) words_ok = 0;
        for (int w = 012; w <= 022; w++) if (m50_mem[0400 + w] != 0) words_ok = 0;
        if (m50_mem[0423] != (uint16_t)(free_pages >> 16) || m50_mem[0424] != (uint16_t)free_pages) words_ok = 0;
        if (m50_mem[0425] != 0177777) words_ok = 0;
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 1 && c.d == 022 && c.t == 0 &&
                  c.x == 0400 && words_ok,
              "ND-100 244B directory 0: skip, A 1, PACK-ONE' in words 5-9, free pages in words 19-20 (MONWE row e)");
        int same = mon_file_directory_entry(0, entry, why, sizeof why) == 0;
        for (int k = 0; same && k < (int)MON_FILE_DIR_ENTRY_BYTES; k += 2)
            if (m50_mem[0400 + k / 2] != (uint16_t)((entry[k] << 8) | entry[k + 1])) same = 0;
        check(same, "ND-100 244B: the words are mon_file_directory_entry's, the entry the file server sends");
        /* Other directory indexes (nd-lang probes MONRH, MONRI on lane 2): 1 to 55B skip with A 1
         * and 25B words of 0; 56B to 77777B P+1 with 174B; a negative index P+1 with 021B; the
         * buffer is not written at P+1. */
        static const struct { uint16_t t; int skip; uint16_t a; const char *what; } g[] = {
            {1, 1, 1, "ND-100 244B directory 1: skip, A 1, an entry of zeros (MONRH)"},
            {055, 1, 1, "ND-100 244B directory 55B: skip, A 1, an entry of zeros (MONRI)"},
            {056, 0, 0174, "ND-100 244B directory 56B: P+1, 174B, the buffer not written (MONRI)"},
            {01000, 0, 0174, "ND-100 244B directory 1000B: P+1, 174B (MONRH)"},
            {0100000, 0, 021, "ND-100 244B directory 100000B: P+1, 021B (MONRI)"},
            {0177776, 0, 021, "ND-100 244B directory 177776B: P+1, 021B (MONRH)"},
        };
        for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
            memset(m50_mem, 0377, sizeof m50_mem);
            memset(&c, 0, sizeof c);
            c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 0; c.d = 0; c.t = g[k].t; c.x = 0400;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0244;
            const MonResult r2 = mon_nd100_dispatch(&ctx, &c);
            int buf_ok = 1;
            for (int w = 0; w < 025; w++) if (m50_mem[0400 + w] != (g[k].skip ? 0u : 0177777u)) buf_ok = 0;
            if (m50_mem[0425] != 0177777) buf_ok = 0;
            check(!ctx.halt_requested && c.skip == g[k].skip && c.a == g[k].a && c.t == g[k].t && buf_ok &&
                      (r2 == MON_SUCCESS) == (g[k].skip == 1),
                  g[k].what);
        }
    }
    console->logged_in = console_in;
}

/* 215B GetObjectEntry from the ND-100: A the buffer, T directory and user index, X the object index. */
static MonResult nd100_215(MonContext* ctx, MonNd100* c, uint16_t t, uint16_t x) {
    memset(m50_mem, 0377, sizeof m50_mem);
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 0400; c->d = 022; c->t = t; c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0215;
    return mon_nd100_dispatch(ctx, c);
}

/* 215B as lane 2 gave it to SYSTEM (nd-lang probes MONWE rows a-d and MONWH,
 * docs/measurements/nd100-calling-forms-batch4-2026-12-09.md; ndmonlib BUGS M108). */
static void test_nd100_215B(void) {
    MonContext ctx; MonNd100 c;
    char path[1024], saved[8192], user_before[64], why[300];
    size_t saved_len = 0;
    FILE* f;
    unsigned di = 9, ui = 9, oi_a = 9, oi_b = 9;
    uint8_t walk[64];
    printf("== 215B GetObjectEntry, ND-100 form (nd-lang MONWE, MONWH) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    snprintf(user_before, sizeof user_before, "%s", mon_config_get_current_user());
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "rb");
    if (f) { saved_len = fread(saved, 1, sizeof saved, f); fclose(f); }
    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    fprintf(f, "{ \"users\": [ { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },"
               " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 } ] }");
    fclose(f);
    snprintf(path, sizeof path, "%s/SYSTEM", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/RONNY", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/SYSTEM/A215.DATA", root);
    f = fopen(path, "wb"); if (f) { fputs("0123456789", f); fclose(f); }
    snprintf(path, sizeof path, "%s/RONNY/B215.SYMB", root);
    f = fopen(path, "wb"); if (f) { fputs("abc", f); fclose(f); }
    mon_config_set_current_user("SYSTEM");
    check(mon_config_get_object_index("SYSTEM", "A215:DATA", &di, &ui, &oi_a) &&
              mon_config_get_object_index("RONNY", "B215:SYMB", &di, &ui, &oi_b) && oi_a < 0200u && oi_b < 0200u,
          "215B: the two files have object indexes");

    /* SYSTEM's own file: skip, A D T X as loaded, 40B words: walk entry's, the pointer's low word 0 */
    MonResult r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
    int same = mon_file_walk_entry("SYSTEM", "A215:DATA", walk, why, sizeof why) == 0;
    for (int k = 0; same && k < 62; k += 2)
        if (m50_mem[0400 + k / 2] != (uint16_t)((walk[k] << 8) | walk[k + 1])) same = 0;
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0400 && c.d == 022 && c.t == 0 &&
              c.x == oi_a && same && m50_mem[0436] == 040000 && m50_mem[0437] == 0 && m50_mem[0440] == 0177777,
          "ND-100 215B SYSTEM's file: skip, the walk entry with the pointer's low word 0, 40B words (MONWE a)");
    /* A file put in by hand gets the host time as its write date at its first listing (S70),
     * so bit 12 (written) is set, as in the walk entry */
    check(m50_mem[0400] == 0110000 && m50_mem[0401] == 040462 && m50_mem[0402] == 030465 &&
              m50_mem[0403] == 023400 && m50_mem[0411] == 042101 && m50_mem[0412] == 052101 &&
              m50_mem[0413] == oi_a && m50_mem[0414] == oi_a && m50_mem[0421] == oi_a,
          "ND-100 215B: header 110000B, A215' DATA, next/previous/object index the object index (MONWE a)");

    /* RONNY's file (user 7) to SYSTEM: the user index in the left byte of words 11, 12, 17 */
    r = nd100_215(&ctx, &c, 7, (uint16_t)oi_b);
    check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0413] == (uint16_t)(03400u | oi_b) &&
              m50_mem[0421] == (uint16_t)(03400u | oi_b) && m50_mem[0420] == 0,
          "ND-100 215B RONNY's file to SYSTEM: skip, 003400B | index in words 11, 12, 17, word 16 0 (MONWE c)");

    /* The work of one 215B does not grow with the folder: USERS.JSON is read a few times per call, not once
     * per file (in a folder of 622 files each call took about 65 ms, nd-lang lane C, UE-RENAME-A01;
     * docs/measurements/monb11-2026-12-14.md section 3). 60 more files of SYSTEM, numbered at the first call. */
    {
        char fname[64];
        for (int k = 0; k < 60; k++) {
            snprintf(path, sizeof path, "%s/SYSTEM/Q215-%02d.DATA", root, k);
            f = fopen(path, "wb"); if (f) { fputs("x", f); fclose(f); }
        }
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);   /* numbers the 60 new files */
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0413] == oi_a, "ND-100 215B after 60 more files: the same file");
        const unsigned long before = mon_config_user_file_loads();
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        const unsigned long loads = mon_config_user_file_loads() - before;
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0413] == oi_a && loads <= 20u,
              "ND-100 215B in a folder of 61 files reads USERS.JSON at most 20 times (10 here), not once per file");
        unsigned oi_q = 9999;
        check(mon_config_get_object_index("SYSTEM", "Q215-59:DATA", &di, &ui, &oi_q) && oi_q < 0200u,
              "215B: the files put in by hand got numbers");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_q);
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0401] == 050462 && m50_mem[0413] == oi_q,
              "ND-100 215B of the last file put in by hand: its entry (Q2...), its index");
        for (int k = 0; k < 60; k++) {
            snprintf(fname, sizeof fname, "Q215-%02d:DATA", k);
            (void)mon_config_forget_object_index("SYSTEM", fname);
            snprintf(path, sizeof path, "%s/SYSTEM/Q215-%02d.DATA", root, k);
            unlink(path);
        }
    }

    /* A file that is open (nd-lang probe MPEG, lane 2 as SYSTEM, docs/measurements/215b-lane2-2026-12-17.md): the
     * entry is the closed one with bit 0 set in the header, bit 14 too when the open may write (OPEN T 2), the
     * current opens (word 18) 1, and the times opened (word 19) counting the open: T 2 gave 150001B and 1, after
     * the close 110000B and 0, T 1 then 110001B and 1, the times opened one more each open. */
    {
        uint16_t closed[040];
        /* An open stamps the file's last-read and last-written dates with the clock's time (file_dates_opened,
         * measured with CONNECT-FILE). With the host's clock running, the open below could land in the next
         * date unit and move words 26B-27B and 30B-31B (ndmonlib CI on 12edfd7: 042605 then 042606). The
         * clock is pinned and the file opened for read and write once at that time, so the dates the open of
         * MPEG 2 stamps are the ones the closed entry already has, and every word but the opens is compared. */
        mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
        {
            const int fs = mon_file_open("A215", "DATA", 2);
            check(fs > 0 && mon_file_close(fs) == 0, "215B: the file opened and closed once at the pinned time");
        }
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        for (int k = 0; k < 040; k++) closed[k] = m50_mem[0400 + k];
        const int fw = mon_file_open("A215", "DATA", 2);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        int rest = 1;
        for (int k = 1; k < 040; k++)
            if (k != 022 && k != 023 && m50_mem[0400 + k] != closed[k]) rest = 0;
        if (m50_mem[0400] != (uint16_t)(closed[0] | 040001u) || !rest)
            for (int k = 0; k < 040; k++)
                if (m50_mem[0400 + k] != closed[k]) printf("     word %o: closed %06o, open %06o\n", k, closed[k], m50_mem[0400 + k]);
        check(fw > 0 && r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                  m50_mem[0400] == (uint16_t)(closed[0] | 040001u) && m50_mem[0422] == 1 &&
                  m50_mem[0423] == (uint16_t)(closed[023] + 1u) && rest,
              "ND-100 215B of a file open for writing (T 2): header bits 14 and 0, 1 open, opened once more (MPEG 2)");
        check(fw > 0 && mon_file_close(fw) == 0, "the file closed");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        const uint16_t times = m50_mem[0423];
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0400] == closed[0] && m50_mem[0422] == 0,
              "ND-100 215B after the close: the closed header, 0 opens (MPEG 3)");
        const int fr = mon_file_open("A215", "DATA", 1);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(fr > 0 && r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                  m50_mem[0400] == (uint16_t)(closed[0] | 1u) && m50_mem[0422] == 1 &&
                  m50_mem[0423] == (uint16_t)(times + 1u),
              "ND-100 215B of a file open for reading (T 1): header bit 0, 1 open, opened once more (MPEG 4)");
        const int f2 = mon_file_open("A215", "DATA", 1);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(f2 > 0 && r == MON_ERROR && ctx.halt_requested,
              "ND-100 215B of a file open twice: not measured, stops by name");
        if (f2 > 0) (void)mon_file_close(f2);
        if (fr > 0) (void)mon_file_close(fr);
        /* Every access code an indexed file opens with (nd-lang probe MACC, lane 2 as SYSTEM,
         * docs/measurements/215b-access-2026-12-18.md): codes 0, 2, 4, 5 and 11B header 150001B (bits 14 and 0),
         * 1 and 3 110001B; 1 open; times opened one more each open. */
        {
            static const unsigned codes[5] = {0u, 3u, 4u, 5u, 011u};
            static const uint16_t write_bit[5] = {040000u, 0u, 040000u, 040000u, 040000u};
            for (int k = 0; k < 5; k++) {
                r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
                const uint16_t t0 = m50_mem[0423];
                const int fk = mon_file_open("A215", "DATA", (int)codes[k]);
                r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
                char name[120];
                snprintf(name, sizeof name, "ND-100 215B of a file open with access %o: header %06o, 1 open (MACC)",
                         codes[k], (unsigned)(closed[0] | write_bit[k] | 1u));
                check(fk > 0 && r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                          m50_mem[0400] == (uint16_t)(closed[0] | write_bit[k] | 1u) && m50_mem[0422] == 1 &&
                          m50_mem[0423] == (uint16_t)(t0 + 1u), name);
                if (fk > 0) (void)mon_file_close(fk);
            }
        }
        /* A new file open for sequential writing and written past one page (lane 2, probe M215E, boot 226
         * 2026-12-26, as SYSTEM, indexed MW2:SYMB): after 2050, 4096, 4097, 6145 and 10241 bytes in all, still 1
         * page (words 32B-33B) and 177777B 177777B (34B-35B); after the close 6 pages and 024000B (10241 bytes). */
        {
            uint8_t bytes[4096];
            unsigned oi_e = 9;
            memset(bytes, 0101, sizeof bytes);
            snprintf(path, sizeof path, "%s/SYSTEM/MW2E.SYMB", root);
            f = fopen(path, "wb");
            if (f) fclose(f);
            check(mon_config_get_object_index("SYSTEM", "MW2E:SYMB", &di, &ui, &oi_e) && oi_e < 0200u,
                  "215B M215E: the new file has an object index");
            int fe = mon_file_open("MW2E", "SYMB", 0);
            OpenFileEntry* ee = fe > 0 ? mon_file_table_get(fe) : NULL;
            static const size_t totals[5] = {2050u, 4096u, 4097u, 6145u, 10241u};
            size_t done = 0;
            for (int k = 0; k < 5 && ee != NULL; k++) {
                const size_t add = totals[k] - done;
                check(mon_file_host_write(ee, bytes, add) == add, "215B M215E: the bytes written");
                ee->current_position += (uint32_t)add;
                mon_file_note_write(ee);
                done = totals[k];
                r = nd100_215(&ctx, &c, 0, (uint16_t)oi_e);
                char name[120];
                snprintf(name, sizeof name, "ND-100 215B M215E %02o: %u bytes written since the open, 1 page",
                         k + 2, (unsigned)totals[k]);
                check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0432] == 0 &&
                          m50_mem[0433] == 1 && m50_mem[0434] == 0177777 && m50_mem[0435] == 0177777,
                      name);
            }
            check(fe > 0 && mon_file_close(fe) == 0, "215B M215E: closed");
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_e);
            check(r == MON_SUCCESS && !ctx.halt_requested && m50_mem[0433] == 6 && m50_mem[0434] == 0 &&
                      m50_mem[0435] == 024000,
                  "ND-100 215B M215E 07: after the close 6 pages, 10241 bytes");
        }
        /* A file open for sequential writing (access 0) and written since the open (lane 2, probe M215D, boot 11b
         * 2026-12-25, as SYSTEM, indexed MW1:SYMB): pages (words 32B-33B) and bytes less one (34B-35B). A new
         * file: 0 pages and 177777B 177777B at the open; after 3, 2048 and 2049 bytes 1 page and still 177777B
         * 177777B; after the close 2 pages and 2048 (2049 bytes). Opened again with access 0 and 3 bytes
         * written: 2 pages and 2048 still. Past those sizes: a stop by name. */
        {
            uint8_t bytes[4096];
            unsigned oi_w = 9;
            memset(bytes, 0101, sizeof bytes);
            snprintf(path, sizeof path, "%s/SYSTEM/MW215.SYMB", root);
            f = fopen(path, "wb");
            if (f) fclose(f);
            check(mon_config_get_object_index("SYSTEM", "MW215:SYMB", &di, &ui, &oi_w) && oi_w < 0200u,
                  "215B M215D: the new file has an object index");
            int fw0 = mon_file_open("MW215", "SYMB", 0);
            OpenFileEntry* ew = fw0 > 0 ? mon_file_table_get(fw0) : NULL;
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_w);
            check(ew != NULL && r == MON_SUCCESS && !ctx.halt_requested && m50_mem[0432] == 0 && m50_mem[0433] == 0 &&
                      m50_mem[0434] == 0177777 && m50_mem[0435] == 0177777,
                  "ND-100 215B M215D 01: new file open for write, 0 pages, 0 bytes");
            static const size_t steps[3] = {3u, 2045u, 1u};
            for (int k = 0; k < 3 && ew != NULL; k++) {
                /* as MON 2B OutByte does: the bytes, the position, then the count */
                check(mon_file_host_write(ew, bytes, steps[k]) == steps[k], "215B M215D: the bytes written");
                ew->current_position += (uint32_t)steps[k];
                mon_file_note_write(ew);
                r = nd100_215(&ctx, &c, 0, (uint16_t)oi_w);
                char name[120];
                snprintf(name, sizeof name, "ND-100 215B M215D %02o: written since the open, 1 page, bytes as at the open",
                         k + 2);
                check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0432] == 0 &&
                          m50_mem[0433] == 1 && m50_mem[0434] == 0177777 && m50_mem[0435] == 0177777,
                      name);
            }
            check(fw0 > 0 && mon_file_close(fw0) == 0, "215B M215D: closed");
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_w);
            check(r == MON_SUCCESS && !ctx.halt_requested && m50_mem[0433] == 2 && m50_mem[0434] == 0 &&
                      m50_mem[0435] == 04000,
                  "ND-100 215B M215D 05: after the close 2 pages, 2049 bytes");
            fw0 = mon_file_open("MW215", "SYMB", 0);
            ew = fw0 > 0 ? mon_file_table_get(fw0) : NULL;
            check(ew != NULL && mon_file_host_write(ew, bytes, 3u) == 3u, "215B M215D 06: 3 bytes written");
            if (ew != NULL) {
                ew->current_position += 3u;
                mon_file_note_write(ew);
            }
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_w);
            check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0433] == 2 &&
                      m50_mem[0434] == 0 && m50_mem[0435] == 04000,
                  "ND-100 215B M215D 06: opened again and 3 bytes written, 2 pages, 2049 bytes as at the open");
            if (ew != NULL) {
                (void)mon_file_host_write(ew, bytes, sizeof bytes);
                ew->current_position += (uint32_t)sizeof bytes;
                mon_file_note_write(ew);
            }
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_w);
            check(r == MON_ERROR && ctx.halt_requested,
                  "ND-100 215B of a file written past its pages at the open: not measured, stops by name");
            if (fw0 > 0) (void)mon_file_close(fw0);
            snprintf(path, sizeof path, "%s/SYSTEM/MW215.SYMB", root);
            (void)unlink(path);
        }
        mon_clock_clear_deterministic();
    }

    /* No file there, no such user, directory 1: 247B at P+1, the buffer not written */
    r = nd100_215(&ctx, &c, 0, 0200);
    check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0247 && c.d == 022 && c.t == 0 &&
              c.x == 0200 && m50_mem[0400] == 0177777, "ND-100 215B SYSTEM object 200B: 247B at P+1 (MONWH a)");
    r = nd100_215(&ctx, &c, 7, 0377);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247, "ND-100 215B RONNY object 377B: 247B (MONWH g, i)");
    r = nd100_215(&ctx, &c, 011, 0);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247 && m50_mem[0400] == 0177777,
          "ND-100 215B user index 11B, no such user: 247B (MONWH e)");
    r = nd100_215(&ctx, &c, 0400, 0);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247, "ND-100 215B directory 1: 247B (MONWH f)");
    /* Object index above a byte: 305B */
    r = nd100_215(&ctx, &c, 0, 0400);
    check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0305 && m50_mem[0400] == 0177777,
          "ND-100 215B object 400B: 305B at P+1 (MONWH j)");
    r = nd100_215(&ctx, &c, 0, 0777);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0305, "ND-100 215B object 777B: 305B (MONWE d)");

    /* Not measured: stop by name */
    r = nd100_215(&ctx, &c, 01000, 0);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 215B directory 2: not measured, stops by name (M108)");

    /* A file another terminal has open (nd-lang lane2-commands/OTH2-OTH5, probe MOTHU row g, docs/measurements/
     * 215b-105b-other-user-2026-12-18.md): SYSTEM on terminal 39 held OPENX:DATA open for writing, SYSTEM on
     * terminal 1 read header 150047B (bits 15, 14, 12 and terminal 39 = 047B in the low byte, not its background
     * program BAK02), current opens 1; after terminal 39's LOGOUT 110000B and 0 opens. */
    {
        static MonSession s39;
        mon_session_init(&s39);
        char awhy[96] = "";
        const uint16_t t39 = mon_session_add_why(&s39, 39, awhy, sizeof awhy);
        if (t39 != 39) printf("     terminal 39: %s\n", awhy);
        check(t39 == 39, "215B: terminal 39");
        s39.logged_in = true;
        mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
        {
            const int fs = mon_file_open("A215", "DATA", 2);
            check(fs > 0 && mon_file_close(fs) == 0, "215B: the file opened and closed once at the pinned time");
        }
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        const uint16_t closed0 = m50_mem[0400];
        MonSession* before = mon_session_serve(&s39);
        mon_config_set_current_user("SYSTEM");
        const int f39 = mon_file_open("A215", "DATA", 2);
        (void)mon_session_serve(before);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(f39 > 0 && r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                  m50_mem[0400] == (uint16_t)(closed0 | 040047u) && m50_mem[0422] == 1,
              "ND-100 215B of a file terminal 39 has open for writing: header bit 14 and 047B, 1 open (OTH4)");
        (void)mon_session_serve(&s39);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0400] == (uint16_t)(closed0 | 040047u),
              "ND-100 215B on terminal 39 of its own open: 047B in the header's low byte, the terminal number");
        check(f39 > 0 && mon_file_close(f39) == 0, "terminal 39 closed the file");
        (void)mon_session_serve(before);
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_SUCCESS && c.skip == 1 && m50_mem[0400] == closed0 && m50_mem[0422] == 0,
              "ND-100 215B after terminal 39's close: the closed header, 0 opens (OTH4)");
        mon_clock_clear_deterministic();
        mon_session_remove(&s39);
    }

    /* A user other than SYSTEM (nd-lang lane2-commands/OTH1, OTH3, probe MOTHU, user LANE2): its own file as SYSTEM
     * reads it; a free entry 247B; past its object block 305B; another user's file whose tier for the caller has no
     * letter 111B NOT READ ACCESS, the buffer not written (SINTRAN:DATA public none; (RONNY) public none, friends
     * only); public W only and public R only: the entry; public A only and D only 111B (ACD1). */
    {
        char hp[1024], rwhy[200];
        snprintf(hp, sizeof hp, "%s/SYSTEM/A215.DATA", root);
        mon_config_set_current_user("RONNY");
        r = nd100_215(&ctx, &c, 7, (uint16_t)oi_b);
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0413] == (uint16_t)(03400u | oi_b),
              "ND-100 215B RONNY's own file from RONNY: skip, the entry (OTH1 a, b)");
        r = nd100_215(&ctx, &c, 7, 0377);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0247, "ND-100 215B from RONNY, a free entry: 247B (OTH1 c)");
        r = nd100_215(&ctx, &c, 7, 0400);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0305, "ND-100 215B from RONNY, past its block: 305B (OTH1 d)");
        r = nd100_215(&ctx, &c, 0, 0200);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0247,
              "ND-100 215B from RONNY, SYSTEM's free entry: 247B (OTH1 g)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy, sizeof rwhy) == 0,
              "215B: SYSTEM's file public none");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0111 && m50_mem[0400] == 0177777,
              "ND-100 215B from RONNY of SYSTEM's file, public none: 111B, the buffer not written (OTH1 e)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_W, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                             sizeof rwhy) == 0, "215B: public W");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0413] == oi_a,
              "ND-100 215B from RONNY of SYSTEM's file, public W only: the entry (OTH3 e)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_R, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                             sizeof rwhy) == 0, "215B: public R");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_SUCCESS && c.skip == 1, "ND-100 215B from RONNY of SYSTEM's file, public R only: the entry (OTH3 h)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_A, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                             sizeof rwhy) == 0, "215B: public A");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0111 && m50_mem[0400] == 0177777,
              "ND-100 215B from RONNY of SYSTEM's file, public A only: 111B (ACD1 e)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_D, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                             sizeof rwhy) == 0, "215B: public D");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0111,
              "ND-100 215B from RONNY of SYSTEM's file, public D only: 111B (ACD1 h)");
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_C, 0, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                             sizeof rwhy) == 0, "215B: public C");
        r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 0111,
              "ND-100 215B from RONNY of SYSTEM's file, public C only, no friend: 111B (ACD3 e)");
        /* A friend (ACD2): the file's friend tier R, public none; RONNY a friend of SYSTEM with R: the entry; with
         * the friend's access N: 111B */
        {
            MonFriendSlot slots[MON_FRIEND_SLOTS];
            memset(slots, 0, sizeof slots);
            slots[0].used = true;
            snprintf(slots[0].name, sizeof slots[0].name, "%s", "RONNY");
            slots[0].bits = MON_RIGHT_R;
            check(mon_config_write_friend_slots("SYSTEM", slots, rwhy, sizeof rwhy) == 0, "215B: RONNY a friend of SYSTEM, R");
            check(mon_rights_set(hp, MON_RIGHTS_WORD(0, MON_RIGHT_R, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A), rwhy,
                                 sizeof rwhy) == 0, "215B: friend R, public none");
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
            check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && m50_mem[0413] == oi_a,
                  "ND-100 215B from RONNY, a friend with R, of a file with friend R: the entry (ACD2 h)");
            slots[0].bits = 0;
            check(mon_config_write_friend_slots("SYSTEM", slots, rwhy, sizeof rwhy) == 0, "215B: the friend's access N");
            r = nd100_215(&ctx, &c, 0, (uint16_t)oi_a);
            check(r == MON_ERROR && !ctx.halt_requested && c.a == 0111,
                  "ND-100 215B from RONNY, a friend with N, of a file with friend R: 111B (ACD2 h, second run)");
            memset(slots, 0, sizeof slots);
            check(mon_config_write_friend_slots("SYSTEM", slots, rwhy, sizeof rwhy) == 0, "215B: no friends again");
        }
        check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_R, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A,
                                                 MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C | MON_RIGHT_D),
                             rwhy, sizeof rwhy) == 0, "215B: the file's rights back to the default");
    }

    mon_config_set_current_user(user_before);
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "wb");
    if (f) { if (saved_len) fwrite(saved, 1, saved_len, f); fclose(f); }
    if (!saved_len) unlink(path);
    console->logged_in = console_in;
}

/* 50B of a name whose directory is not entered (nd-lang probe MNDIR on lane 2, as SYSTEM,
 * docs/measurements/50b-directory-not-entered-2026-12-18.md): 026B DIRECTORY NOT ENTERED at P+1 for
 * (211229:F)IN-:INIT with access 3, 1 and 0 (IN-CONV-XX-A03's call at 104160B), (NOSUCH:SYSTEM)SINTRAN:DATA,
 * (211229:SYSTEM)SINTRAN:DATA and a new name in quotes, "(211229:F)NEWX":DATA with access 2. The shell mode's
 * built-in list has PACK-ONE only. */
static void test_nd100_50B_directory_not_entered(void) {
    MonContext ctx; MonNd100 c;
    printf("== 50B of a directory not entered, ND-100 form (MNDIR) ==\n");
    static const struct { const char* name; const char* type; uint16_t access; const char* row; } rows[6] = {
        {"(211229:F)IN-'", "INIT'", 3, "a"}, {"(211229:F)IN-'", "INIT'", 1, "b"}, {"(211229:F)IN-'", "INIT'", 0, "c"},
        {"(NOSUCH:SYSTEM)SINTRAN'", "DATA'", 1, "d"}, {"(211229:SYSTEM)SINTRAN'", "DATA'", 1, "e"},
        {"\"(211229:F)NEWX\"'", "DATA'", 2, "f"}};
    for (int k = 0; k < 6; k++) {
        const MonResult r = nd100_open(&ctx, &c, rows[k].name, rows[k].type, rows[k].access);
        char what[160];
        snprintf(what, sizeof what, "ND-100 50B %s access %u: 026B at P+1 (MNDIR %s)", rows[k].name,
                 (unsigned)rows[k].access, rows[k].row);
        check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 026, what);
    }
}

/* 50B of a new name in quotes when every entry of the user's one object block is used (nd-lang probe MFULL on lane 2,
 * run MFUL1, as SYSTEM with 256 files; docs/measurements/50b-create-block-full-2026-12-19.md): 077B ATTEMPT TO CREATE
 * TOO MANY FILES at P+1 for access codes 0, 1, 2, 3, 4, 5 and 11B and for a :PROG with code 2 (BRF-LINKER's
 * PROGRAM-FILE "NAME"; the linker printed ATTEMPT TO CREATE TOO MANY FILES), nothing made; an existing file still
 * opens, the same name in quotes gives 076B, a name not there without quotes 056B. */
static void test_nd100_50B_block_full(void) {
    MonContext ctx; MonNd100 c;
    char path[1024], saved[8192], user_before[64];
    size_t saved_len = 0;
    FILE* f;
    printf("== 50B quoted create with the object block full, ND-100 form (MFULL) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    snprintf(user_before, sizeof user_before, "%s", mon_config_get_current_user());
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "rb");
    if (f) { saved_len = fread(saved, 1, sizeof saved, f); fclose(f); }
    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    fprintf(f, "{ \"users\": [ { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },"
               " { \"name\": \"FULLU\", \"directory_index\": 0, \"user_index\": 11 } ] }");
    fclose(f);
    snprintf(path, sizeof path, "%s/FULLU", root); mkdir(path, 0700);
    mon_config_set_current_user("FULLU");
    int made = 1;
    char why[600];
    for (int i = 0; i < 256 && made; i++) {
        snprintf(path, sizeof path, "%s/FULLU/F%03d.DATA", root, i);
        made = mon_file_create_empty(path, false, why, sizeof why) == 0;
    }
    check(made, "FULLU: 256 files, its one object block full");
    snprintf(path, sizeof path, "%s/FULLU/F256.DATA", root);
    check(mon_file_create_empty(path, false, why, sizeof why) == MON_FILE_CREATE_TOO_MANY, "the 257th: too many");
    static const struct { const char* name; const char* type; uint16_t access; const char* row; const char* host; } rows[8] = {
        {"\"NQA\"'", "DATA'", 0, "a", "NQA.DATA"}, {"\"NQB\"'", "DATA'", 1, "b", "NQB.DATA"},
        {"\"NQC\"'", "DATA'", 2, "c", "NQC.DATA"}, {"\"NQD\"'", "DATA'", 3, "d", "NQD.DATA"},
        {"\"NQE\"'", "DATA'", 4, "e", "NQE.DATA"}, {"\"NQF\"'", "DATA'", 5, "f", "NQF.DATA"},
        {"\"NQG\"'", "DATA'", 011, "g", "NQG.DATA"}, {"\"PNQH\"'", "PROG'", 2, "h", "PNQH.PROG"}};
    for (int k = 0; k < 8; k++) {
        const MonResult r = nd100_open(&ctx, &c, rows[k].name, rows[k].type, rows[k].access);
        char what[160];
        struct stat st;
        snprintf(path, sizeof path, "%s/FULLU/%s", root, rows[k].host);
        snprintf(what, sizeof what, "ND-100 50B %s access %o, block full: 077B at P+1, nothing made (MFULL %s)",
                 rows[k].name, (unsigned)rows[k].access, rows[k].row);
        check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 077 && stat(path, &st) != 0, what);
    }
    {
        MonResult r = nd100_open(&ctx, &c, "NOSUCHQ'", "DATA'", 2);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 056, "block full, NOSUCHQ:DATA not there: 056B (MFULL i)");
        r = nd100_open(&ctx, &c, "\"F000\"'", "DATA'", 2);
        check(r == MON_ERROR && !ctx.halt_requested && c.a == 076, "block full, \"F000\" there: 076B (MFULL k)");
        r = nd100_open(&ctx, &c, "F000'", "DATA'", 1);
        check(r == MON_SUCCESS && c.skip == 1, "block full, F000:DATA there: opened (MFULL j)");
        if (r == MON_SUCCESS) (void)mon_file_close((int)c.a);
    }
    for (int i = 0; i < 256; i++) {
        snprintf(path, sizeof path, "%s/FULLU/F%03d.DATA", root, i);
        unlink(path);
        (void)mon_xat_remove(path);
    }
    snprintf(path, sizeof path, "%s/FULLU", root); rmdir(path);
    mon_config_set_current_user(user_before);
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "wb");
    if (f) { if (saved_len) fwrite(saved, 1, saved_len, f); fclose(f); }
    if (!saved_len) unlink(path);
    console->logged_in = console_in;
}

/* 273B GetFileName from the ND-100: T directory and user index, A the object index, X the buffer. */
static MonResult nd100_273(MonContext* ctx, MonNd100* c, uint16_t t, uint16_t a) {
    memset(m50_mem, 0377, sizeof m50_mem);
    for (int w = 0; w < 040; w++) m50_mem[0400 + w] = 052525;
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = a; c->d = 0500; c->t = t; c->x = 0400;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0273;
    return mon_nd100_dispatch(ctx, c);
}

/* 1 when the buffer at 0400 holds text, then 052525B words (the "UU" fill) after the word that
 * holds its last byte; a text of odd length keeps the fill's right byte. */
static int nd100_273_buffer_is(const char* text) {
    const size_t n = strlen(text);
    for (size_t i = 0; i < n; i++) {
        const uint16_t w = m50_mem[0400 + i / 2];
        const uint8_t b = (i & 1u) ? (uint8_t)(w & 0377u) : (uint8_t)(w >> 8);
        if (b != (uint8_t)text[i]) return 0;
    }
    if ((n & 1u) && (m50_mem[0400 + n / 2] & 0377u) != 0125u) return 0;
    for (size_t w = (n + 1u) / 2u; w < 040u; w++) if (m50_mem[0400 + w] != 052525) return 0;
    return 1;
}

/* 273B as lane 2 gave it to SYSTEM (nd-lang probes MPAZ cases 16-17, MONRK, MONRL;
 * docs/measurements/round31-lane2-2026-12-14.md, round32-lane2-2026-12-14.md; ndmonlib BUGS M140). */
static void test_nd100_273B(void) {
    MonContext ctx; MonNd100 c;
    char path[1024], saved[8192], user_before[64], text[100];
    size_t saved_len = 0;
    FILE* f;
    unsigned di = 9, ui = 9, oi_a = 9, oi_b = 9;
    printf("== 273B GetFileName, ND-100 form (nd-lang MPAZ, MONRK, MONRL) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    snprintf(user_before, sizeof user_before, "%s", mon_config_get_current_user());
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "rb");
    if (f) { saved_len = fread(saved, 1, sizeof saved, f); fclose(f); }
    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    fprintf(f, "{ \"users\": [ { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },"
               " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 },"
               " { \"name\": \"TEST\", \"directory_index\": 0, \"user_index\": 8 } ] }");
    fclose(f);
    snprintf(path, sizeof path, "%s/SYSTEM", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/RONNY", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/SYSTEM/A273.DATA", root);
    f = fopen(path, "wb"); if (f) { fputs("0123456789", f); fclose(f); }
    snprintf(path, sizeof path, "%s/RONNY/B273X.SYMB", root);
    f = fopen(path, "wb"); if (f) { fputs("abc", f); fclose(f); }
    mon_config_set_current_user("SYSTEM");
    check(mon_config_get_object_index("SYSTEM", "A273:DATA", &di, &ui, &oi_a) &&
              mon_config_get_object_index("RONNY", "B273X:SYMB", &di, &ui, &oi_b) && oi_a < 0200u && oi_b < 0200u,
          "273B: the two files have object indexes");

    /* SYSTEM's own file: skip, A D T X as loaded, NAME:TYPE;1' and the rest of the buffer kept */
    MonResult r = nd100_273(&ctx, &c, 0, (uint16_t)oi_a);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == oi_a && c.d == 0500 && c.t == 0 &&
              c.x == 0400 && nd100_273_buffer_is("A273:DATA;1'"),
          "ND-100 273B SYSTEM's file: skip, A D T X as loaded, A273:DATA;1' and the fill after it (MONRK 03)");
    /* Another user's file, an odd length: the right byte of the last word kept */
    r = nd100_273(&ctx, &c, 7, (uint16_t)oi_b);
    snprintf(text, sizeof text, "B273X:SYMB;1'");
    check(r == MON_SUCCESS && c.skip == 1 && c.t == 7 && nd100_273_buffer_is(text),
          "ND-100 273B RONNY's file to SYSTEM: B273X:SYMB;1', the other byte of the last word kept (MONRL 8)");

    /* No file there, no such user, a user with no files: 247B; directory 1: 026B; above 377B: 305B */
    r = nd100_273(&ctx, &c, 0, 0200);
    check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0247 && c.d == 0500 && c.t == 0 &&
              nd100_273_buffer_is(""), "ND-100 273B SYSTEM object 200B: 247B at P+1, the buffer not written (MONRL 2)");
    r = nd100_273(&ctx, &c, 0, 0377);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247, "ND-100 273B SYSTEM object 377B: 247B (MONRL 3)");
    r = nd100_273(&ctx, &c, 011, 0);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247, "ND-100 273B user index 11B, no such user: 247B (MONRL 5)");
    r = nd100_273(&ctx, &c, 010, 0);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0247, "ND-100 273B a user with no files: 247B (MONRL 6)");
    r = nd100_273(&ctx, &c, 0400, 0);
    check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 026 && c.t == 0400,
          "ND-100 273B directory 1: 026B (MONRL 7)");
    r = nd100_273(&ctx, &c, 0, 0400);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0305 && nd100_273_buffer_is(""), "ND-100 273B object 400B: 305B (MONRL 4)");
    r = nd100_273(&ctx, &c, 0, 07777);
    check(r == MON_ERROR && c.skip == 0 && c.a == 0305, "ND-100 273B object 7777B: 305B (MPAZ 17)");

    /* Not measured: stop by name */
    r = nd100_273(&ctx, &c, 01000, 0);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 273B directory 2: not measured, stops by name (M140)");
    r = nd100_273(&ctx, &c, 0, 0100000);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 273B a remote file (bit 15 of A): stops by name (M140)");
    mon_config_set_current_user("RONNY");
    r = nd100_273(&ctx, &c, 7, (uint16_t)oi_b);
    check(r == MON_ERROR && ctx.halt_requested, "ND-100 273B from a user other than SYSTEM: stops by name (M140)");

    mon_config_set_current_user(user_before);
    snprintf(path, sizeof path, "%s/SYSTEM/A273.DATA", root); unlink(path);
    snprintf(path, sizeof path, "%s/RONNY/B273X.SYMB", root); unlink(path);
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    f = fopen(path, "wb");
    if (f) { if (saved_len) fwrite(saved, 1, saved_len, f); fclose(f); }
    if (!saved_len) unlink(path);
    console->logged_in = console_in;
}

static void test_nd100_50B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 50B OpenFile, ND-100 form (nd-lang tests/moncall M50, ND-100) ==\n");
    check(nd100_open(&ctx, &c, "\"M50N-A\"'", "DATA'", 0) == MON_SUCCESS && c.skip == 1 &&
              c.a >= 0100 && c.d == 0123456 && c.t == 0 && size_of("M50N-A.DATA") == 0,
          "ND-100 50B a new name in quotes, access 0: skip, the file number in A, D and T as they were (M50 01)");
    const uint16_t fa = c.a;
    check(nd100_open(&ctx, &c, "M50N-A'", "DATA'", 1) == MON_ERROR && c.skip == 0 && c.a == 0116 && c.t == 1,
          "ND-100 50B the same file, access 1, while open for write: P+1, 116B in A (M50 02)");
    check(nd100_open(&ctx, &c, "M50N-NONE'", "DATA'", 1) == MON_ERROR && c.skip == 0 && c.a == 0056,
          "ND-100 50B a file that does not exist: P+1, 056B in A (M50 03)");
    check(nd100_open(&ctx, &c, "M50N-A'", "DATA'", 012) == MON_ERROR && c.skip == 0 && c.a == 0104 && c.t == 012,
          "ND-100 50B access 12B on a file open for write: 104B, T kept (M50 06)");
    check(nd100_open(&ctx, &c, "M50N-A'", "DATA'", 0177777) == MON_ERROR && c.skip == 0 && c.a == 0104,
          "ND-100 50B access 177777B: 104B (M50 07)");
    check(nd100_open(&ctx, &c, "\"M50N-B\"'", "DATA'", 012) == MON_ERROR && c.a == 0104 &&
              size_of("M50N-B.DATA") == -1,
          "ND-100 50B access 12B on a new name in quotes: 104B and no file made (M50 10)");
    check(nd100_open(&ctx, &c, "M50N-NONE'", "DATA'", 013) == MON_ERROR && c.a == 0104,
          "ND-100 50B access 13B on a file that does not exist: 104B, not 056B (M50 11)");
    mon_file_close((int)fa);

    /* A name that is not a whole file name (nd-lang probe MONSA, lane 2; GPM-2365B opens its
     * output file with access 0 and the name typed, an empty one when the line was empty): an
     * abbreviation of one file opens it with access 0 as with access 1; an empty name is 057B
     * with access 0 and 1, for a type many files have, one file has, and no file has. */
    check(nd100_open(&ctx, &c, "\"MSA-ABCD\"'", "DATA'", 0) == MON_SUCCESS, "ND-100 50B make MSA-ABCD:DATA");
    mon_file_close((int)c.a);
    check(nd100_open(&ctx, &c, "\"MSB-X\"'", "ZQZQ'", 0) == MON_SUCCESS, "ND-100 50B make MSB-X:ZQZQ");
    mon_file_close((int)c.a);
    check(nd100_open(&ctx, &c, "MSA-AB'", "DATA'", 0) == MON_SUCCESS && c.skip == 1 && c.a >= 0100,
          "ND-100 50B an abbreviation of one file, access 0: skip, the file number in A (MONSA 01)");
    mon_file_close((int)c.a);
    check(nd100_open(&ctx, &c, "'", "DATA'", 0) == MON_ERROR && c.skip == 0 && c.a == 057,
          "ND-100 50B an empty name, access 0, type DATA: P+1, 057B (MONSA 02)");
    check(nd100_open(&ctx, &c, "'", "ZQZQ'", 0) == MON_ERROR && c.skip == 0 && c.a == 057,
          "ND-100 50B an empty name, access 0, a type one file has: 057B (MONSA 03)");
    check(nd100_open(&ctx, &c, "'", "QZQZ'", 0) == MON_ERROR && c.skip == 0 && c.a == 057,
          "ND-100 50B an empty name, access 0, a type no file has: 057B (MONSA 04)");
    check(nd100_open(&ctx, &c, "MSA-AB'", "DATA'", 1) == MON_SUCCESS && c.skip == 1 && c.a >= 0100,
          "ND-100 50B the abbreviation, access 1: skip (MONSA 05)");
    mon_file_close((int)c.a);
    check(nd100_open(&ctx, &c, "'", "ZQZQ'", 1) == MON_ERROR && c.skip == 0 && c.a == 057,
          "ND-100 50B an empty name, access 1, a type one file has: 057B (MONSA 06)");

    /* X = 0: the name read from the terminal up to RETURN (nd-lang probe MONQY, lane 2): no
     * prompt, each byte echoed by the terminal driver, RETURN too, as a bare CR (015B, no LF:
     * the raw console bytes of lane 2 are "PMONQY" 015B " S 000101 ..."), lower case opens the
     * file, ctrl-A takes back the byte before it and is echoed as 001B, a space inside the name
     * is 021B at P+1. */
    mon_terminal_state_reset();
    mon_clear_console_queue();
    mon_queue_console_input("m50n-a");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && ctx.wait_requested == 1 &&
              !ctx.halt_requested && mon_get_console_input_remaining() == 6u,
          "ND-100 50B X = 0 with no RETURN typed yet: waits, nothing taken (MONQY)");
    mon_queue_console_input("\r");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && c.skip == 1 && c.a >= 0100 &&
              mon_get_console_output_len() == 7u && memcmp(mon_get_console_output(), "m50n-a\r", 7) == 0,
          "ND-100 50B X = 0, m50n-a RETURN: skip, the file number in A, echoed with RETURN as a bare CR (MONQY)");
    mon_file_close((int)c.a);
    mon_clear_console_queue();
    mon_queue_console_input("M50N-X\001A\r");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && c.skip == 1 && c.a >= 0100 &&
              mon_get_console_output_len() == 9u && memcmp(mon_get_console_output(), "M50N-X\001A\r", 9) == 0,
          "ND-100 50B X = 0, ctrl-A takes back X: M50N-A opened, ctrl-A echoed as 001B, RETURN as CR (MONQY)");
    mon_file_close((int)c.a);
    mon_clear_console_queue();
    mon_queue_console_input("M50N-A XYZ\r");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_ERROR && c.skip == 0 && c.a == 021 &&
              !ctx.halt_requested,
          "ND-100 50B X = 0, M50N-A XYZ: 021B at P+1 (MONQY)");
    /* Control bytes in the name (nd-lang probe MONQZ, lane 2, 2026-12-11): ctrl-B, BACKSPACE, DEL,
     * ctrl-X and ctrl-W inside the name each gave 021B at P+1 once RETURN came, D T X kept; ctrl-A
     * on the empty line was echoed and did nothing, the name after it opened. */
    {
        static const char* const bad[] = {"M50N\002-A\r", "M50N\010-A\r", "M50N\177-A\r", "M50N\030-A\r",
                                          "M50N\027-A\r"};
        int ok = 1;
        for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
            mon_clear_console_queue();
            mon_queue_console_input(bad[k]);
            const MonResult r = nd100_open(&ctx, &c, NULL, "DATA'", 1);
            ok = ok && r == MON_ERROR && c.skip == 0 && c.a == 021 && !ctx.halt_requested &&
                 mon_get_console_input_remaining() == 0u;
        }
        check(ok, "ND-100 50B X = 0, a control byte in the name: 021B at P+1 after RETURN (MONQZ 1, 2, 3, 5, 6)");
    }
    mon_clear_console_queue();
    mon_queue_console_input("\001M50N-A\r");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && c.skip == 1 && c.a >= 0100 && !ctx.halt_requested,
          "ND-100 50B X = 0, ctrl-A on the empty line does nothing: M50N-A opened (MONQZ 4)");
    if (c.skip == 1) mon_file_close((int)c.a);
    /* ESCAPE while the name is read from the terminal (MON lane low boot 380, new-planc row MLB-TNCT2, lane 2,
     * TNCT-2039B as BPUN-FILES, WSL ~/mlow-keep/b380-transcript.txt): at "SPECIFY FILE-NAME FOR NCT:" ESCAPE, 30 s,
     * ESCAPE, 30 s printed nothing; RETURN then gave "USER BREAK AT    2176B" and @, and the 50B (P=000132B) had no
     * return in the MON trace. So the break comes when RETURN ends the line, and ends the program. BUGS M243. */
    mon_clear_console_queue();
    mon_queue_console_input("\033\033");
    ctx.user_break = 0;
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && ctx.wait_requested == 1 && !ctx.halt_requested &&
              ctx.user_break == 0,
          "ND-100 50B X = 0, two ESCAPEs and no RETURN yet: waits, no break yet (boot 380)");
    mon_queue_console_input("\r");
    ctx.halt_requested = 0;
    ctx.wait_requested = 0;
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_ERROR && ctx.user_break == 1 && ctx.halt_requested,
          "ND-100 50B X = 0, two ESCAPEs then RETURN: the user break ends the program (boot 380)");
    ctx.user_break = 0;
    ctx.halt_requested = 0;
    mon_clear_console_queue();
    /* One ESCAPE (MON lane low boot 446, new-planc row MLB-TNCT2, lane 2, TNCT-2039B): ESCAPE then RETURN gave
     * "USER BREAK AT    2176B" too, so one ESCAPE is enough. BUGS M243. */
    mon_queue_console_input("\033");
    ctx.wait_requested = 0;
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_SUCCESS && ctx.wait_requested == 1 && !ctx.halt_requested &&
              ctx.user_break == 0,
          "ND-100 50B X = 0, one ESCAPE and no RETURN yet: waits, no break yet (boot 446)");
    mon_queue_console_input("\r");
    ctx.halt_requested = 0;
    ctx.wait_requested = 0;
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_ERROR && ctx.user_break == 1 && ctx.halt_requested,
          "ND-100 50B X = 0, one ESCAPE then RETURN: the user break ends the program (boot 446)");
    ctx.user_break = 0;
    ctx.halt_requested = 0;
    mon_clear_console_queue();
    /* 220B with X = 0 (nd-lang probe MONUC, lane 2, 2026-12-11): as 50B, no prompt, the name read
     * up to RETURN and echoed with RETURN as a bare CR; a file that exists gave the skip return with
     * 101B in A, NOSUCHFILEX 056B at P+1. */
    mon_clear_console_queue();
    mon_queue_console_input("M50N-A\r");
    nd100_open(&ctx, &c, NULL, "DATA'", 1);   /* sets up the registers; a 50B, closed again */
    if (c.skip == 1) mon_file_close((int)c.a);
    mon_clear_console_queue();
    mon_queue_console_input("M50N-A\r");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    m50_text(0200, "DATA'"); c.a = 0200; c.t = 1; c.x = 0; c.d = 0123456;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0220;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a >= 0100 &&
              mon_get_console_output_len() == 7u && memcmp(mon_get_console_output(), "M50N-A\r", 7) == 0,
          "ND-100 220B X = 0, M50N-A RETURN: skip, the file number in A, echoed with a bare CR (MONUC A)");
    if (c.skip == 1) mon_file_close((int)c.a);
    mon_clear_console_queue();
    mon_queue_console_input("NOSUCHFILEX\r");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    m50_text(0200, "DATA'"); c.a = 0200; c.t = 0; c.x = 0; c.d = 0123456;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0220;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 056,
          "ND-100 220B X = 0, NOSUCHFILEX RETURN: 056B at P+1 (MONUC B)");
    mon_clear_console_queue();
    mon_terminal_state_reset();

    /* 42B: the name in a 15B SETUP buffer filled with 20B (nd-lang probe MONQQ): "Q42N" in
     * quotes access 0 makes the file; Q42N access 1 opens it; Q42NONE gives 056B; Q42NXY then
     * 25B with D 4 opens Q42N (the name ends at the current byte). D T X kept. */
    {
        static const char* names[] = {"\"Q42N\"", "Q42N", "Q42NONE", "Q42NXY"};
        static const uint16_t acc[] = {0, 1, 1, 1};
        int ok = 1;
        for (uint32_t n = 0; n < 4u; n++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            memset(m50_mem, 0, sizeof m50_mem);
            m50_text(0200, "DATA'");
            c.a = 0; c.d = 030; c.t = 0300; c.x = 0400;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 015;
            (void)mon_nd100_dispatch(&ctx, &c);
            for (const char* q = names[n]; *q != '\0'; q++) {
                c.a = (uint8_t)*q; c.t = 0300; c.x = 0400; c.skip = -1;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 020;
                (void)mon_nd100_dispatch(&ctx, &c);
            }
            if (n == 3u) {
                c.d = 4; c.t = 0300; c.x = 0400; c.skip = -1;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 025;
                (void)mon_nd100_dispatch(&ctx, &c);
            }
            c.a = 0200; c.d = 030; c.t = acc[n]; c.x = 0400; c.skip = -1;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 042;
            MonResult r = mon_nd100_dispatch(&ctx, &c);
            if (n == 2u) {
                ok = ok && r == MON_ERROR && c.skip == 0 && c.a == 0056;
            } else {
                ok = ok && r == MON_SUCCESS && c.skip == 1 && c.a >= 0100 && c.d == 030 && c.t == acc[n]
                     && c.x == 0400;
                if (r == MON_SUCCESS) mon_file_close((int)c.a);
            }
        }
        ok = ok && size_of("Q42N.DATA") == 0 && size_of("Q42NXY.DATA") == -1;
        check(ok, "ND-100 42B: the name from the 15B/20B buffer up to the current byte, as 50B opens it (MONQQ)");
    }

    /* 76B from an ND-100 program on the scratch file 100B: the size is in words; 512, 0, 1,
     * 177776B and 2048 skipped (nd-lang tests/moncall/golden/nd100/M76.out cases 01 to 05),
     * where the ND-500 gave 174B for 1 and -2 bytes */
    check(mon_open_scratch_file("(SCRATCH)SCRATCH76", "DATA") == 0100, "the scratch file opens as 100B");
    static const uint16_t sizes[] = { 512, 0, 1, 0177776, 2048 };
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = sizes[k];
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 076;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1,
              "ND-100 76B on 100B: skip for 512, 0, 1, 177776B and 2048 words (M76 01 to 05)");
    }
    /* 76B from an ND-100 program on a number below 100B (nd-lang probe MF117 on lane 2, 2026-12-22,
     * ue-installer-commands-lane2-2026-12-21.md section 5.26; A 264B, D 45B, X 33B): 73B and 1, logical devices of
     * the lane-2 system, 133B; 0 132B; P+1, D T X as loaded. SSY-SERVER-A05 passes 73B (its open's error code). */
    {
        static const struct
        {
            uint16_t t, code;
        } m76[] = {{073, 0133}, {1, 0133}, {0, 0132}};
        for (size_t k = 0; k < sizeof m76 / sizeof m76[0]; k++)
        {
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.t = m76[k].t;
            c.a = 0264;
            c.d = 045;
            c.x = 033;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 076;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == m76[k].code &&
                      c.d == 045 && c.t == m76[k].t && c.x == 033,
                  "ND-100 76B below 100B: 73B and 1 133B, 0 132B, P+1, D T X as loaded (MF117)");
        }
    }
    /* 62B from an ND-100 program (nd-lang tests/moncall/golden/nd100/M62.out): the scratch file
     * skipped with its size in A and D; 101B, 777B, 0 and 177777B 132B, 1 133B at P+1 */
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = 0100; c.d = 0123456; c.x = 0123456;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0 && c.x == 0123456,
          "ND-100 62B on 100B (empty here): skip, the size 0 in A and D (M62 01)");
    static const struct { uint16_t t, code; } m62[] = { {0101, 0132}, {0777, 0132}, {0, 0132}, {1, 0133}, {0177777, 0132} };
    for (size_t k = 0; k < sizeof m62 / sizeof m62[0]; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = m62[k].t; c.d = 0123456;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == m62[k].code && c.d == 0123456,
              "ND-100 62B 101B, 777B, 0, 1, 177777B: P+1, 132B or 133B in A, D as it was (M62 02 to 06)");
    }

    /* 7B and 10B from an ND-100 program (nd-lang probe MONPF): T the file, A the block, X the
     * area; one block is the 76B size, here 400B words */
    {
        struct { uint16_t mon, t, a, x; } k76 = { 076, 0100, 0400, 0 };
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = k76.t; c.a = k76.a; memset(&ctx, 0, sizeof ctx); ctx.mon_number = k76.mon;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "ND-100 76B 100B, 400B words");
        for (uint16_t w = 0; w < 0400; w++) m50_mem[01000 + w] = (uint16_t)(01000 + w);
        for (uint16_t w = 0; w < 0402; w++) m50_mem[02000 + w] = 07777;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0; c.x = 01000; c.d = 03777; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 010;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.t == 0100 &&
                  c.x == 01000 && c.d == 03777,
              "ND-100 10B scratch block 0: skip, A T X D as they were (MONPF 01)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 07;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[02000] == 01000 &&
                  m50_mem[02001] == 01001 && m50_mem[02377] == 01377 && m50_mem[02400] == 07777,
              "ND-100 7B scratch block 0: skip, the 400B words written, the word after them untouched (MONPF 02)");
        /* 5B ReadScratchFile (nd-lang probe MONRS): T the block, X the area; 7B of file 100B */
        for (uint16_t w = 0; w < 0402; w++) m50_mem[02000 + w] = 052525;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 052525; c.t = 0; c.x = 02000; c.d = 03777; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 05;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 052525 && c.t == 0 &&
                  c.x == 02000 && c.d == 03777 && m50_mem[02000] == 01000 && m50_mem[02377] == 01377 &&
                  m50_mem[02400] == 052525,
              "ND-100 5B block 0: skip, A T X as loaded, the 400B words 10B wrote, the word after kept (MONRS 02)");
        static const uint16_t past[] = { 07777, 0177777 };
        for (size_t k = 0; k < 2; k++) {
            m50_mem[02000] = 052525;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = past[k]; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 05;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 022 &&
                      m50_mem[02000] == 052525,
                  "ND-100 5B block 7777B, 177777B: 022B at P+1, the area kept (MONRS 05, 06)");
        }
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0100; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 076;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "ND-100 76B 100B, 100B words");
        for (uint16_t w = 0; w < 0402; w++) m50_mem[02000 + w] = 052525;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 05;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[02077] == 01077 &&
                  m50_mem[02100] == 052525,
              "ND-100 5B after 76B 100B words: 100B words read, the rest kept (MONRS 07)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 076;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "ND-100 76B 100B, 400B words again");
        /* 6B WriteScratchFile (nd-lang probe MB7B, lane 2, SYSTEM, docs/measurements/monb7-2026-12-14.md section 2):
         * T the block, X the area, A 11B D 22B loaded; blocks 0, 3, 1 (block size 100B words) and 7777B skipped with
         * A D T X as loaded, and 5B or 7B of file 100B then read the words written; 10000B the same (MB7D). 177777B
         * skipped too, then block 0 held the words and 5B of 177777B read zeros (MB7D): it stops by name. */
        {
            /* 10001B, 20000B and 177776B: written and read back as the others (MB8E 01-11) */
            static const uint16_t blk[] = { 3, 07777, 010000, 010001, 020000, 0177776 };
            for (size_t k = 0; k < sizeof blk / sizeof blk[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 011; c.d = 022; c.t = blk[k]; c.x = 01000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 06;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
                          c.a == 011 && c.d == 022 && c.t == blk[k] && c.x == 01000,
                      "ND-100 6B blocks 3, 7777B, 10000B, 10001B, 20000B, 177776B: skip, A D T X as loaded (MB7B 03, 05, MB7D 05, MB8E)");
                for (uint16_t w = 0; w < 0402; w++) m50_mem[02000 + w] = 052525;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.t = blk[k]; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 05;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[02000] == 01000 &&
                          m50_mem[02377] == 01377 && m50_mem[02400] == 052525,
                      "ND-100 5B reads back the block 6B wrote, the word after kept (MB7B 04, 10, MB7D 06, MB8E)");
            }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = 0177777; c.x = 01000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 06;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 6B block 177777B: where lane 2 wrote it was not shown, stops by name (MB7B 06)");
        }
        static const struct { uint16_t mon, t, code; } bad[] = { {07, 0101, 0132}, {07, 1, 0133}, {010, 0101, 0132} };
        for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = bad[k].t; c.a = 0; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = bad[k].mon;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == bad[k].code,
                  "ND-100 7B 101B 132B, 7B 1 133B, 10B 101B 132B at P+1 (MONPF 04, 05, 06)");
        }
        const uint16_t fn = (uint16_t)(nd100_open(&ctx, &c, "\"MPF-A\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
        check(fn >= 0100, "ND-100 50B a new file, access 2");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fn; c.a = 0; c.x = 02000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 07;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 022,
              "ND-100 7B block 0 of a new, empty file: P+1, 022B No such page (MONPF 07)");
        for (uint16_t w = 0; w < 0400; w++) m50_mem[01000 + w] = (uint16_t)(01000 + w);
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fn; c.a = 2; c.x = 01000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 010;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1, "ND-100 10B block 2 of the new file (MONPF 10)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && c.d == 03000,
              "ND-100 62B the new file after block 2: 3000B bytes (MONPF 13)");
        /* 73B (nd-lang probe MONPG): A and D the last byte pointer; after the close the file
         * holds one byte more than the pointer */
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fn; c.a = 0; c.d = 0206; c.x = 0372; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 073;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0206 && c.x == 0372,
              "ND-100 73B A 0 D 206B: skip, the registers as they were (MONPG 01)");
        /* 62B after 73B, before the close: the pointer plus one, not the host length (3000B
         * bytes here); SINTRAN III gave 63B after 73B 62B on a 64B-byte scratch file (MONQB 10) */
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fn; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0207,
              "ND-100 62B after 73B 206B, file still open: 207B bytes (MONQB 10)");
        mon_file_close(fn);
        check(size_of("MPF-A.DATA") == 0207, "ND-100 73B 206B: the file is 207B bytes after the close (MONPG 01)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0101; c.a = 0; c.d = 0206; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 073;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0132,
              "ND-100 73B on 101B, no file open: P+1, 132B (MONPG 05)");
    }

    /* The end of a program (0B) leaves the scratch file open with its last byte pointer and its
     * byte pointer (nd-lang probes MONQB and MONQC, one after the other on lane 2: 73B 0 62B on
     * 100B, the byte pointer at 100B, MON 0; the next program's 62B gave 63B, 75B 100B) */
    {
        OpenFileEntry* scr = mon_file_table_get(0100);
        check(scr && scr->in_use && scr->is_scratch, "the scratch file is open as 100B before 0B (MONQB)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0; c.d = 062; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 073;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1, "ND-100 73B 0 62B on 100B (MONQB 06)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; c.a = 0; c.d = 0100; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 074;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1, "ND-100 74B 0 100B on 100B");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0;
        mon_nd100_dispatch(&ctx, &c);
        scr = mon_file_table_get(0100);
        check(scr && scr->in_use, "ND-100 0B: the scratch file 100B is still open (MONQC)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 062;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && c.d == 063,
              "ND-100 62B on 100B after 0B: 63B (MONQC 01)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0100; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 075;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && c.d == 0100,
              "ND-100 75B on 100B after 0B: 100B (MONQC 02)");
    }

    /* 117B from an ND-100 program (nd-lang probe MONPK, two runs on lane 2): A the address of a
     * list of five addresses (file, return flag, buffer, block, count); the count is one word of
     * 16-bit words; back at P+1 with 0 in A or the error code. The file: two 400B-word blocks,
     * word n = 1000B + n, opened again with access 3. */
    {
        const uint16_t fw = (uint16_t)(nd100_open(&ctx, &c, "\"MPK-A\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
        check(fw >= 0100, "ND-100 50B MPK-A, access 2");
        for (uint16_t blk = 0; blk < 2; blk++) {
            for (uint16_t w = 0; w < 0400; w++) m50_mem[01000 + w] = (uint16_t)(01000 + 0400 * blk + w);
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = fw; c.a = blk; c.x = 01000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 010;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "ND-100 10B MPK-A blocks 0 and 1");
        }
        mon_file_close(fw);
        const uint16_t fr = (uint16_t)(nd100_open(&ctx, &c, "MPK-A'", "DATA'", 3) == MON_SUCCESS ? c.a : 0);
        check(fr >= 0100, "ND-100 50B MPK-A again, access 3");
        /* the list at 3000B: FNO 3010B, RET 3011B, BUFR 4000B, BLK 3012B, CNT 3013B-3014B */
        static const uint16_t list[] = { 03010, 03011, 04000, 03012, 03013 };
        static const struct { int16_t blk; uint16_t c0, c1, words, first; const char *what; } k117[] = {
            { 1, 4, 0, 4, 01400, "ND-100 117B block 1, count 4: four words from 1400B (MONPK run 2, 01)" },
            { -1, 4, 0, 4, 01404, "ND-100 117B block -1, count 4: on from the word after the last read (MONPK run 2, 02)" },
            { 0, 3, 0, 3, 01000, "ND-100 117B block 0, count 3: three words (MONPK run 2, 03)" },
            { 0, 020, 5, 020, 01000, "ND-100 117B count 20B 5: 20B words, the second word not read (MONPK run 2, 05)" },
            { 0, 0, 020, 0, 0, "ND-100 117B count 0 20B: nothing read, 0 in A (MONPK run 1, 01)" },
        };
        for (size_t k = 0; k < sizeof k117 / sizeof k117[0]; k++) {
            for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = 07777;
            m50_mem[03010] = fr; m50_mem[03011] = 0; m50_mem[03012] = (uint16_t)k117[k].blk;
            m50_mem[03013] = k117[k].c0; m50_mem[03014] = k117[k].c1;
            for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03000; c.d = 03777; c.t = 0; c.x = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
            int ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == 0 && c.d == 03777 &&
                     c.t == 0 && c.x == 0 && m50_mem[04000 + k117[k].words] == 07777;
            for (uint16_t w = 0; w < k117[k].words; w++) ok = ok && m50_mem[04000 + w] == (uint16_t)(k117[k].first + w);
            check(ok, k117[k].what);
        }
        /* 144B function 0 from an ND-100 program (nd-lang probe MONPY on lane 2): A the list FUNC,
         * BUFF, DEVNO, PARA1, PARA2; PARA1 a count of WORDS read from the byte pointer; PARA2 gets
         * PARA1; P+1 with A 0. Here from byte 0 (74B), 3 words, then 20B words. */
        {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = fr; c.a = 0; c.d = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 074;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "ND-100 74B MPK-A to byte 0");
            static const uint16_t l144[] = { 03100, 04000, 03101, 03102, 03103 };
            for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = l144[i];
            for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = 07777;
            m50_mem[03100] = 0; m50_mem[03101] = fr; m50_mem[03102] = 3; m50_mem[03103] = 0;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0144;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == 0 &&
                      m50_mem[04000] == 01000 && m50_mem[04002] == 01002 && m50_mem[04003] == 07777 &&
                      m50_mem[03103] == 3,
                  "ND-100 144B function 0, PARA1 3: three words, PARA2 3, P+1 with A 0 (MONPY 02)");
            m50_mem[03102] = 020; m50_mem[03103] = 0;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0144;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && m50_mem[04000] == 01003 &&
                      m50_mem[04017] == 01022 && m50_mem[04020] == 07777 && m50_mem[03103] == 020,
                  "ND-100 144B PARA1 20B: 20B words on from the byte pointer (MONPY 01)");
            m50_mem[03100] = 1;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0144;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 144B function 1: not measured, stops by name");
        }
        for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];   /* the 117B list again */
        m50_mem[03010] = 0121;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0132,
              "ND-100 117B on 121B, not open: P+1, 132B in A (MONPK run 1, 07)");
        /* Below 100B (nd-lang probes MF117 and MF119 on lane 2, 2026-12-22, ue-installer-commands-lane2-2026-12-21.md
         * sections 5.26 and 5.27): 0, 1 and 73B gave P+1 with 174B (Illegal parameter), whatever the other words of the
         * list; SSY-SERVER-A05 passes 73B, its open's error code. */
        {
            static const uint16_t below[] = {0, 1, 073};
            for (size_t k = 0; k < sizeof below / sizeof below[0]; k++)
            {
                for (size_t i = 0; i < 5; i++)
                    m50_mem[03000 + i] = list[i];
                m50_mem[03010] = below[k];
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.a = 03000;
                c.d = 0412;
                c.x = 03000;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0117;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0174 &&
                          c.d == 0412 && c.x == 03000 && !ctx.halt_requested,
                      "ND-100 117B on 0, 1 and 73B: P+1, 174B in A (MF117, MF119)");
                /* 120B the same (nd-lang probe MF120 on lane 2, MON lane low's boot 8b 2026-12-25: MF117 with MON 120 in
                 * place of 117, the same list; NORA-FRANZ-LINK's 120B on a file that never opened) */
                for (size_t i = 0; i < 5; i++)
                    m50_mem[03000 + i] = list[i];
                m50_mem[03010] = below[k];
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.a = 03000;
                c.d = 0412;
                c.x = 03000;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0120;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0174 &&
                          c.d == 0412 && c.x == 03000 && !ctx.halt_requested,
                      "ND-100 120B on 0, 1 and 73B: P+1, 174B in A (MF120)");
            }
        }
        /* A file opened with access 0, sequential write (nd-lang probe MONRC on lane 2, as
         * PICASSO-COMPILER does with its work file): a new file, and the same file opened again
         * with access 0; block 0 and block -1, 20B words: P+1, 126B in A, nothing written, the
         * count word left as it was */
        {
            const uint16_t fs = (uint16_t)(nd100_open(&ctx, &c, "\"MRC-A\"'", "DATA'", 0) == MON_SUCCESS ? c.a : 0);
            check(fs >= 0100, "ND-100 50B MRC-A, access 0");
            static const int16_t blk_rc[] = { 0, -1 };
            for (size_t k = 0; k < 2; k++) {
                for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = 07777;
                for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
                m50_mem[03010] = fs; m50_mem[03011] = 0; m50_mem[03012] = (uint16_t)blk_rc[k];
                m50_mem[03013] = 020; m50_mem[03014] = 0;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03000; c.d = 03777; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                          c.a == 0126 && c.d == 03777 && m50_mem[04000] == 07777 && m50_mem[03013] == 020,
                      k == 0 ? "ND-100 117B on a file opened with access 0, block 0: P+1, 126B, nothing written (MONRC 01, 02)"
                             : "ND-100 117B on a file opened with access 0, block -1: P+1, 126B (MONRC 03)");
            }
            mon_file_close(fs);
        }
        /* Past the end, inside the file's last page (nd-lang probe MONPO; MONPK run 2, 04 gave 0
         * too): block 1, 1000B words of a 1000B-word file: A 0, the 400B words of the file, then
         * the page after the file's end, 0 here (on the disc it is what the page held) */
        for (uint16_t w = 0; w < 01010; w++) m50_mem[04000 + w] = 07777;
        m50_mem[03010] = fr; m50_mem[03012] = 1; m50_mem[03013] = 01000; m50_mem[03014] = 0;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        int past = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && !ctx.halt_requested &&
                   m50_mem[04000 + 01000] == 07777;
        for (uint16_t w = 0; w < 0400; w++) past = past && m50_mem[04000 + w] == (uint16_t)(01400 + w);
        for (uint16_t w = 0400; w < 01000; w++) past = past && m50_mem[04000 + w] == 0;
        check(past, "ND-100 117B block 1, 1000B words: the file's 400B words, then the page's rest, A 0 (MONPO 01)");
        /* block 0 with 2000B words: the whole page; then block -1 starts at the end of the page:
         * 022B, nothing written (MONPO 01, 02); block 4 (2000B bytes on) 022B too (MONPO 03) */
        m50_mem[03012] = 0; m50_mem[03013] = 02000;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && m50_mem[04000] == 01000,
              "ND-100 117B block 0, 2000B words: the whole page, A 0 (MONPO 01)");
        m50_mem[04000] = 07777; m50_mem[03012] = 0177777;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 022 && m50_mem[04000] == 07777,
              "ND-100 117B block -1 after the last page: P+1, 022B, nothing written (MONPO 02)");
        m50_mem[03012] = 4;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.a == 022 && m50_mem[04000] == 07777,
              "ND-100 117B a block after the last page: 022B (MONPO 03)");
        m50_mem[03012] = 1; m50_mem[03013] = 02000;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 117B running past the end of the last page (not measured): the program stops by name");
        mon_file_close(fr);
    }

    /* 120B from an ND-100 program (nd-lang probe MONPR on lane 2): the list form of 117B; a new
     * file with access 2; block 0 20B words, block -1 4 words (at word 20B), block 3 with the
     * count words 0 20B (nothing written, the file grows to 3000B bytes), block 0 count 0 */
    {
        const uint16_t fw = (uint16_t)(nd100_open(&ctx, &c, "\"MPR-A\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
        check(fw >= 0100, "ND-100 50B MPR-A, access 2");
        static const uint16_t list[] = { 03010, 03011, 04000, 03012, 03013 };
        static const struct { int16_t blk; uint16_t c0, c1, base; } k120[] = {
            { 0, 020, 0, 01000 }, { -1, 4, 0, 02000 }, { 3, 0, 020, 03000 }, { 0, 0, 0, 0 },
        };
        int ok = 1;
        for (size_t k = 0; k < sizeof k120 / sizeof k120[0]; k++) {
            for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = (uint16_t)(k120[k].base + w);
            m50_mem[03010] = fw; m50_mem[03011] = 0; m50_mem[03012] = (uint16_t)k120[k].blk;
            m50_mem[03013] = k120[k].c0; m50_mem[03014] = k120[k].c1;
            for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03000; c.d = 03777; c.t = 0; c.x = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0120;
            ok &= mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == 0 && c.d == 03777 &&
                  c.t == 0 && c.x == 0;
        }
        check(ok, "ND-100 120B four writes: P+1, A 0, D T X as loaded (MONPR 01 to 04)");
        check(size_of("MPR-A.DATA") == 03000, "ND-100 120B: the file is 3000B bytes, the start of block 3 (MONPR 05)");
        mon_file_close(fw);
        /* 120B on a file not opened for random write (nd-lang probe MB6A on lane 2,
         * docs/measurements/monb6-2026-12-14.md section 1; PICDISP-07/08/09 write so to their
         * TAG-NAMES file, access 3, block 0, count 0): with access 3 and with access 1, count 0
         * and count 4, each came back at P+1 with A 125B, T X as loaded, nothing written. */
        {
            static const uint8_t acc[] = { 3, 1 };
            int ok6 = 1;
            for (size_t ai = 0; ai < 2; ai++) {
                const uint16_t fa = (uint16_t)(nd100_open(&ctx, &c, "MPR-A'", "DATA'", acc[ai]) == MON_SUCCESS ? c.a : 0);
                ok6 &= fa >= 0100;
                for (uint16_t cnt = 0; cnt <= 4; cnt += 4) {
                    for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = (uint16_t)(05000 + w);
                    m50_mem[03010] = fa; m50_mem[03011] = 0; m50_mem[03012] = 0;
                    m50_mem[03013] = cnt; m50_mem[03014] = 0;
                    for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 03000; c.d = 03777; c.t = 0; c.x = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0120;
                    ok6 &= mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                           c.a == 0125 && c.t == 0 && c.x == 0;
                }
                mon_file_close(fa);
            }
            check(ok6, "ND-100 120B with access 3 and 1, count 0 and 4: P+1, A 125B, T X as loaded (MB6A 01 to 04)");
            check(size_of("MPR-A.DATA") == 03000, "ND-100 120B on a file not open for random write: the file is unchanged (MB6A 05)");
            /* Access 0, 4 and 5 (nd-lang probe MB6B on lane 2, section 4 of the same page): a file
             * written with access 2, then opened with each, 120B block 0 count 4: P+1, A 125B. */
            const uint16_t fb = (uint16_t)(nd100_open(&ctx, &c, "\"MB6B\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
            ok6 = fb >= 0100;
            mon_file_close(fb);
            static const uint8_t acc2[] = { 0, 4, 5 };
            for (size_t ai = 0; ai < 3; ai++) {
                const uint16_t fa = (uint16_t)(nd100_open(&ctx, &c, "MB6B'", "DATA'", acc2[ai]) == MON_SUCCESS ? c.a : 0);
                ok6 &= fa >= 0100;
                m50_mem[03010] = fa; m50_mem[03011] = 0; m50_mem[03012] = 0;
                m50_mem[03013] = 4; m50_mem[03014] = 0;
                for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03000; c.d = 03777; c.t = 0; c.x = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0120;
                ok6 &= mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                       c.a == 0125 && c.t == 0 && c.x == 0;
                mon_file_close(fa);
            }
            check(ok6, "ND-100 120B with access 0, 4 and 5, count 4: P+1, A 125B, T X as loaded (MB6B)");
        }
        /* nd-lang probe MWF1 on lane 2 (docs/measurements/ue-installer-commands-lane2-2026-12-21.md
         * section 5.17 (2)): 50B access 7 took the error return with A 114B (no C right, the MONDB answer in
         * mon_rights_open_error; QQW's rights were not read); 120B on file number 114B came back at P+1 with A 132B; 50B access 11B gave file 101B, and
         * 120B block 0 COUNT 20B wrote the 20B words (the file 40B bytes), A 0. */
        {
            const uint16_t fm =
                (uint16_t)(nd100_open(&ctx, &c, "\"MWF1-W\"'", "DATA'", 2) == MON_SUCCESS ? c.a
                                                                                          : 0);
            mon_file_close(fm);
            check(fm >= 0100, "ND-100 50B MWF1-W, access 2");
            m50_mem[03010] = 0114;
            m50_mem[03011] = 0;
            m50_mem[03012] = 0;
            m50_mem[03013] = 020;
            m50_mem[03014] = 0;
            for (size_t i = 0; i < 5; i++)
                m50_mem[03000 + i] = list[i];
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03000;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0120;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                      c.a == 0132,
                  "ND-100 120B on file number 114B, not open: P+1, A 132B (MWF1 03)");
            const uint16_t fx =
                (uint16_t)(nd100_open(&ctx, &c, "\"MWF1-X\"'", "DATA'", 2) == MON_SUCCESS ? c.a
                                                                                          : 0);
            mon_file_close(fx);
            const uint16_t f11 =
                (uint16_t)(nd100_open(&ctx, &c, "MWF1-X'", "DATA'", 011) == MON_SUCCESS ? c.a : 0);
            for (uint16_t w = 0; w < 040; w++)
                m50_mem[04000 + w] = (uint16_t)(0101 + w);
            m50_mem[03010] = f11;
            m50_mem[03012] = 0;
            m50_mem[03013] = 020;
            m50_mem[03014] = 0;
            for (size_t i = 0; i < 5; i++)
                m50_mem[03000 + i] = list[i];
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03000;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0120;
            check(f11 >= 0100 && mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 &&
                      c.a == 0,
                  "ND-100 120B access 11B, block 0, COUNT 20B: P+1, A 0 (MWF1 07, 08)");
            mon_file_close(f11);
            check(size_of("MWF1-X.DATA") == 040,
                  "ND-100 120B access 11B: the file holds the 20B words (MWF1)");
        }
        const uint16_t fr = (uint16_t)(nd100_open(&ctx, &c, "MPR-A'", "DATA'", 3) == MON_SUCCESS ? c.a : 0);
        for (uint16_t w = 0; w < 02000; w++) m50_mem[04000 + w] = 07777;
        m50_mem[03010] = fr; m50_mem[03012] = 0; m50_mem[03013] = 02000; m50_mem[03014] = 0;
        for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && m50_mem[04000] == 01000 &&
                  m50_mem[04017] == 01017 && m50_mem[04020] == 02000 && m50_mem[04023] == 02003 &&
                  m50_mem[04024] == 0 && m50_mem[05400] == 0 && m50_mem[05420] == 0,
              "ND-100 117B reads back 1000B on, 2000B on at word 20B, then 0 (MONPR 06)");
        /* block 0 with 1400B words ends at the file's end (3000B bytes); block -1 then starts after
         * the end, inside the file's page: A 0, the page's bytes, 0 here (MONPT case 04 on the
         * scratch file) */
        m50_mem[03012] = 0; m50_mem[03013] = 01400;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        (void)mon_nd100_dispatch(&ctx, &c);
        m50_mem[03012] = 0177777; m50_mem[03013] = 010;
        for (uint16_t w = 0; w < 010; w++) m50_mem[04000 + w] = 07777;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0117;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && m50_mem[04000] == 0 && m50_mem[04007] == 0,
              "ND-100 117B starting after the end inside the last page: A 0, the page's bytes (MONPT 04)");


        /* 41B from an ND-100 program (nd-lang probe MONPQ): T the file, A the buffer; the open
         * file's object entry, 40B words: the used bit, the name, DATA, the page count 1 and the
         * byte count - 1 (here 3000B bytes: 2777B) */
        for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = 07777;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; c.a = 04000; c.d = 0123; c.x = 0456; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 041;
        const MonResult r41 = mon_nd100_dispatch(&ctx, &c);
        printf("  41B words: %06o %06o %06o %06o .. %06o %06o | %06o %06o %06o %06o\n", m50_mem[04000],
               m50_mem[04001], m50_mem[04002], m50_mem[04003], m50_mem[04011], m50_mem[04012],
               m50_mem[04032], m50_mem[04033], m50_mem[04034], m50_mem[04035]);
        check(r41 == MON_SUCCESS && c.skip == 1 && c.a == 04000 && c.t == fr && c.d == 0123 && c.x == 0456,
              "ND-100 41B on an open file: skip, A T D X as loaded (MONPQ 01)");
        check((m50_mem[04000] & 0100000) && m50_mem[04001] == 0x4D50 && m50_mem[04002] == 0x522D &&
                  m50_mem[04003] == 0x4127 && m50_mem[04011] == 0x4441 && m50_mem[04012] == 0x5441,
              "ND-100 41B: the used bit, the name MPR-A' and the type DATA in MONPQ's places");
        check(m50_mem[04032] == 0 && m50_mem[04033] == 1 && m50_mem[04034] == 0 && m50_mem[04035] == 02777,
              "ND-100 41B: one page, the byte count - 1 (MONPQ: 1 page, 444B for 445B bytes)");
        c.t = 1; c.a = 04000; c.skip = -1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 041;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0133,
              "ND-100 41B device 1: P+1, 133B (MONPQ 03)");
        c.t = 0121; c.a = 04000; c.skip = -1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 041;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.a == 0132,
              "ND-100 41B file 121B, not open: 132B (MONPQ 04)");
        mon_file_close(fr);

        /* 70B from an ND-100 program (nd-lang probe MONPU on lane 2): A the text ending in an
         * apostrophe; back at P+1. A program name is started with the rest of the line (the
         * space after the name kept) and the caller ends; no such program: the normal return;
         * a command (WHO-IS-ON) is not carried out here and stops by name. */
        mon_set_start_program(m70_start);
        m70_answer = 0;
        m50_text(03200, "PMONPV A1,B2  -X'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && ctx.program_ended &&
                  strcmp(m70_name, "PMONPV") == 0 && strcmp(m70_args, " A1,B2  -X") == 0,
              "ND-100 70B with a program name starts it with the rest of the line, the caller ends (MONPU 03)");
        m70_answer = 1;
        m50_text(03200, "ZZNOSUCHX'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && !ctx.program_ended &&
                  !ctx.halt_requested && c.a == 03200,
              "ND-100 70B with no such program: the normal return, A as loaded (MONPU 01)");
        m50_text(03200, "WHO-IS-ON'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 70B WHO-IS-ON stops by name (not carried out here)");
        /* nd-lang tests/moncall/golden/nd100/M70.out cases 06, 08 and 12 (SINTRAN III VSX/500 L
         * on nd100x, two boots): WH, CRE M70-E:DATA,0 and C-F M70-H:DATA,0 each fit more than one
         * command; SINTRAN printed an empty line and AMBIGUOUS COMMAND, back at P+1 with A D T X
         * as loaded, nothing done */
        {
            static const char* const amb[] = {"WH'", "CRE M70-E:DATA,0'", "C-F M70-H:DATA,0'"};
            for (size_t k = 0; k < 3u; k++) {
                m50_text(03200, amb[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 &&
                          c.d == 1 && c.t == 2 && c.x == 3 &&
                          strcmp(out_text, "\r\nAMBIGUOUS COMMAND\r\n") == 0,
                      "ND-100 70B a name that fits more than one command: AMBIGUOUS COMMAND, P+1, A D T X as loaded (M70 06, 08, 12)");
            }
            /* With UEFLG bit 2 set nothing at all (nd-lang probe M2UF7, lane 2: 317B "LI'" with the bit, BUGS M192) */
            m50_text(03200, "WH'");
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03200;
            c.d = 1;
            c.t = 2;
            c.x = 3;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 070;
            out_len = 0;
            out_text[0] = '\0';
            mon_session()->ue_flags = 04u;
            mon_file_table_set_console(&capture_console);
            const MonResult rb = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            mon_session()->ue_flags = 0u;
            check(rb == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 &&
                      out_len == 0,
                  "ND-100 70B WH with UEFLG bit 2: nothing printed, P+1 (M2UF7)");
        }
        /* MONQJ 04: TERMINAL-MODE,,N,N,, printed nothing, back at P+1, A D T X as loaded */
        m50_text(03200, "TERMINAL-MODE,,N,N,,'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested &&
                  c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3,
              "ND-100 70B TERMINAL-MODE,,N,N,,: carried out, P+1, A D T X as loaded (MONQJ 04)");
        /* MPAF 02 (nd-lang docs/measurements/round22-lane2-2026-12-13.md section 1): HOLD 1,1 through 70B printed
         * nothing, P+1, A D T X as loaded, after the wait (here the call waits on the host clock itself) */
        m50_text(03200, "HOLD 1,1'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested &&
                  c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 && !mon_session()->command_hold_on,
              "ND-100 70B HOLD 1,1: waited, P+1, A D T X as loaded (MPAF 02)");
        m50_text(03200, "HOLD 0,1'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 70B HOLD 0,1: not measured from a program, stops by name");
        /* MPAS (nd-lang docs/measurements/round24-lane2-2026-12-13.md): PRLS 2240B 1 through 70B, nothing holding the
         * part, printed nothing, P+1, A D T X as loaded; a part that is held was not measured and stops by name. Measured
         * as SYSTEM: PRLS is of class 1, PROTECTED COMMAND for LANE2 (MB7A below) */
        char prls_user_was[sizeof mon_session()->user];
        snprintf(prls_user_was, sizeof prls_user_was, "%s", mon_session()->user);
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
        m50_text(03200, "PRLS 2240B 1'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        out_len = 0; out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        {
            const MonResult rp = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            check(rp == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 && c.d == 1 && c.t == 2 &&
                      c.x == 3 && out_text[0] == '\0',
                  "ND-100 70B PRLS 2240B 1, the part not held: nothing printed, P+1, A D T X as loaded (MPAS)");
        }
        /* PO-STOP-D02 0 (nd-lang docs/measurements/test-system-layout-2026-12-13.md round 25, run DP2 on lane 2):
         * its 70B text is PRLS 2240B 1, CR LF, a 0 byte, then more bytes; SINTRAN III printed nothing and the
         * program ended at @, so the CR ends the parameters */
        m50_text(03200, "PRLS 2240B 1\r\n'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested,
              "ND-100 70B PRLS 2240B 1 CR LF (PO-STOP-D02): the CR ends the parameters, P+1 (DP2)");
        m50_text(03200, "PRLS 2240B'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 70B PRLS with one parameter: not measured, stops by name");
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", prls_user_was);
        /* MONQW 01 to 03: CC <Cob-Gen> CC, CC, CC HELLO printed nothing, P+1, A D T X as loaded */
        {
            static const char* const cc[] = {"CC <Cob-Gen> CC'", "CC'", "CC HELLO'"};
            for (size_t k = 0; k < 3u; k++) {
                m50_text(03200, cc[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested &&
                          c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3,
                      "ND-100 70B CC: nothing done, P+1, A D T X as loaded (MONQW 01 to 03)");
            }
        }
        /* nd-lang probes MONNC and MONND on lane 2 (2026-12-11, docs/measurements/moncall-70b-lookup-lane2-2026-12-11.md):
         * SINCO 051611B reads the name up to a character that is no letter, digit, * or -, so CC(X) is the command CC,
         * and a text that begins with a space gives the empty name (record 255): each printed nothing, P+1, A D T X as
         * loaded, nothing started */
        {
            static const char* const nm[] = {"CC(X)'", "CC(X) HELLO'", "CC(X)WHO-IS-ON'", " WHO-IS-ON'",
                                             "  WHO-IS-ON'", " CC X'", " TERMINAL-MODE,,N,N,,'"};
            for (size_t k = 0; k < sizeof nm / sizeof nm[0]; k++) {
                m50_text(03200, nm[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && !ctx.program_ended &&
                          c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 && out_text[0] == '\0',
                      "ND-100 70B the name as SINCO reads it: CC(X) is CC, a leading space the empty name; nothing "
                      "printed, P+1, A D T X as loaded (MONNC, MONND)");
            }
        }
        /* nd-lang probe MB7A on lane 2 (2026-12-14, docs/measurements/monb7-2026-12-14.md section 1), user LANE2 (class
         * 0): UE- and UE (both shorten UE-AUTOMATIC-LOGIN, class 2), UE-AUTOMATIC-LOGIN and PRLS (class 1) through 70B
         * printed CR LF, PROTECTED COMMAND, CR LF, P+1, A D T X as loaded; nothing was asked. As SYSTEM the same UE- ran
         * the command (it asked ALL TERMINALS ?). */
        {
            static const char* const pr[] = {"UE-'", "UE'", "UE-AUTOMATIC-LOGIN'", "PRLS'"};
            char user_was[sizeof mon_session()->user];
            snprintf(user_was, sizeof user_was, "%s", mon_session()->user);
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "LANE2");
            for (size_t k = 0; k < sizeof pr / sizeof pr[0]; k++) {
                m50_text(03200, pr[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && !ctx.program_ended &&
                          c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 &&
                          strcmp(out_text, "\r\nPROTECTED COMMAND\r\n") == 0,
                      "ND-100 70B a command of a higher class than the user's: PROTECTED COMMAND, P+1, A D T X as "
                      "loaded (MB7A)");
            }
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", user_was);
        }
        /* nd-lang probe MUAL on lane 2 (2026-12-22, ue-installer-commands-lane2-2026-12-21.md section 5.25), as SYSTEM:
         * UE-AUTO-LOGIN Y 0 (the UE installer's line: all terminals, automatic log-in off) through 70B printed nothing,
         * P+1, A D T X as loaded. Y 1 turns the log-in into UE on, which ndmonlib does not carry out: stops by name. */
        {
            char user_was[sizeof mon_session()->user];
            snprintf(user_was, sizeof user_was, "%s", mon_session()->user);
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
            m50_text(03200, "UE-AUTO-LOGIN Y 0'");
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03200;
            c.d = 1;
            c.t = 2;
            c.x = 3;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 070;
            out_len = 0;
            out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            MonResult rua = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            check(rua == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 &&
                      c.d == 1 && c.t == 2 && c.x == 3 && out_text[0] == '\0',
                  "ND-100 70B UE-AUTO-LOGIN Y 0: nothing printed, P+1, A D T X as loaded (MUAL)");
            m50_text(03200, "UE-AUTO-LOGIN Y 1'");
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03200;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 070;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 70B UE-AUTO-LOGIN Y 1: the log-in into UE is not carried out, stops by "
                  "name");
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", user_was);
        }
        /* nd-lang probe MPBM on lane 2 (2026-12-14, docs/measurements/lane-b-round6-2026-12-14.md): an empty text (the
         * apostrophe alone) and three spaces; probe MPBN: seven 0 bytes and the apostrophe (words 0 0 0 47B), the
         * 70B text of UE-LOGIN-NO-B00 (read in its call on sintranx). Each printed nothing, P+1, A D T X as loaded,
         * nothing started */
        {
            static const char* const em[] = {"'", "   '", NULL};
            for (size_t k = 0; k < 3u; k++) {
                if (em[k]) {
                    m50_text(03200, em[k]);
                } else {
                    m50_mem[03200] = 0; m50_mem[03201] = 0; m50_mem[03202] = 0; m50_mem[03203] = 047;
                }
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && !ctx.program_ended &&
                          c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 && out_text[0] == '\0',
                      "ND-100 70B an empty text, spaces only or 0 bytes: nothing printed, P+1, A D T X as loaded (MPBM, MPBN)");
            }
        }
        /* nd-lang probes MONSK 01 and 04, MONSL, MONSN (lane 2, 2026-12-09): a text that begins with two
         * spaces - "  SABLE-ESCAPE-FUNCTION," as the game SKATTEJAKT passes it, and "  DISABLE-ESCAPE-FUNCTION,"
         * - printed nothing, back at P+1 with A D T X as loaded, and ESCAPE still broke the program after it:
         * nothing was carried out */
        {
            static const char* const sp[] = {"  SABLE-ESCAPE-FUNCTION,'", "  DISABLE-ESCAPE-FUNCTION,'"};
            for (size_t k = 0; k < 2u; k++) {
                mon_set_escape_enabled(1u, true);
                m50_text(03200, sp[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && !ctx.program_ended &&
                          c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 && out_text[0] == '\0' &&
                          mon_get_escape_enabled(1u),
                      "ND-100 70B a text that begins with spaces: nothing done or printed, P+1, A D T X as loaded, "
                      "ESCAPE as it was (MONSK, MONSL, MONSN)");
            }
        }
        /* nd-lang probes MONSK 02 and 03, MONSM (lane 2, SYSTEM, terminal 1): "DISABLE-ESCAPE-FUNCTION," and
         * "ENABLE-ESCAPE-FUNCTION," printed nothing, P+1, A D T X as loaded; after the first ESCAPE was read as a
         * byte (MONSM). Another form stops by name. */
        {
            static const char* const esc[] = {"DISABLE-ESCAPE-FUNCTION,'", "ENABLE-ESCAPE-FUNCTION,'"};
            char user_was[sizeof mon_session()->user];
            snprintf(user_was, sizeof user_was, "%s", mon_session()->user);
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
            mon_set_escape_enabled(1u, true);
            for (size_t k = 0; k < 2u; k++) {
                m50_text(03200, esc[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = 2; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r70 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r70 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 && c.d == 1 &&
                          c.t == 2 && c.x == 3 && out_text[0] == '\0' && mon_get_escape_enabled(1u) == (k == 1u),
                      k == 0u ? "ND-100 70B DISABLE-ESCAPE-FUNCTION,: ESCAPE off, nothing printed, P+1 (MONSK 02, MONSM)"
                              : "ND-100 70B ENABLE-ESCAPE-FUNCTION,: ESCAPE on, nothing printed, P+1 (MONSK 03)");
            }
            m50_text(03200, "DISABLE-ESCAPE-FUNCTION 36'");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested && mon_get_escape_enabled(1u),
                  "ND-100 70B DISABLE-ESCAPE-FUNCTION 36: not measured, stops by name");
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", user_was);
        }
        m50_text(03200, "ZZNOSUCHX,1'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 03200; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 070;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 70B a comma after a name that is no command: not measured, stops by name");
        /* 317B from an ND-100 program (nd-lang probes MONUR and MONUT on lane 2, 2026-12-09): A the
         * text, D T X loaded 1 2 3. TERMINAL-MODE,,N,N,, and CC HELLO printed nothing; a program
         * name started the program and the caller did not come back; each other case came back at
         * P+1 with A D T X as loaded - the answers 70B gave (MONQJ, MONQW, MONPU). With T 500B
         * (UECOM's other mode, T in 422B..1022B) WHO-IS-ON gave the same as with T 2. */
        {
            static const char* const ok317[] = {"TERMINAL-MODE,,N,N,,'", "CC HELLO'"};
            static const uint16_t t317[] = {2, 0500};
            for (size_t k = 0; k < 2u; k++) {
                m50_text(03200, ok317[k]);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 03200; c.d = 1; c.t = t317[k]; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0317;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                MonResult r317 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r317 == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 03200 &&
                          c.d == 1 && c.t == t317[k] && c.x == 3 && out_text[0] == '\0',
                      "ND-100 317B a command: carried out, nothing printed, P+1, A D T X as loaded (MONUR c, d)");
            }
            m70_answer = 0;
            m50_text(03200, "PMONUQ'");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 03200; c.t = 2; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0317;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && ctx.program_ended &&
                      strcmp(m70_name, "PMONUQ") == 0,
                  "ND-100 317B a program name: the program starts, the caller ends (MONUT e)");
        }
        /* A stop from 317B names 317B, not 70B: lane B found UE-INSTALL-C's call at 76100B to be MON 317B on lane 2,
         * where sintranx's stop named "CallCommand (70B)". 70B's command path is shared (one body in SINTRAN III,
         * the L07 carve), but the stop names the call the program made. */
        {
            char none[100];
            memset(none, 'A', 90);
            none[90] = '\0';
            m50_text(03200, none);
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03200;
            c.t = 2;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0317;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested &&
                      strstr(ctx.halt_reason, "ExecuteCommand (317B)") != NULL &&
                      strstr(ctx.halt_reason, "70B") == NULL,
                  "ND-100 317B, a stop: the reason names ExecuteCommand (317B), not 70B");
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.a = 03200;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 070;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested &&
                      strstr(ctx.halt_reason, "CallCommand (70B)") != NULL,
                  "ND-100 70B, the same stop: the reason names CallCommand (70B)");
        }
        mon_set_start_program(NULL);

        /* 17B from an ND-100 program (nd-lang probe MONPZ on lane 2): T 1, A the type; the skip;
         * 16B then gives all 16 bits back (166006B, the A NDP-COMPILER-E gives it) */
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 1; c.a = 0166006; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 017;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1, "ND-100 17B T 1 A 166006B: the skip (MONPZ 02)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 016;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0166006,
              "ND-100 16B after it: 166006B, all 16 bits kept (MONPZ 03)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0777; c.a = 6; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 017;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 025,
              "ND-100 17B on device 777B: 25B at P+1 (MONTW)");
        mon_set_terminal_type(1u, 0);

        /* 321B from an ND-100 program (nd-lang probe MONQH on lane 2): A the function, T 0 or 1,
         * X a 40B-word area of 7777B; function 1 gives the 30B words of the User Environment
         * (all 0 after log in), function 2 sets them, A D T X come back as they were */
        {
            uint16_t ue0[MON_UE_DATA_WORDS] = {0};
            mon_ue_data_put(ue0);
            for (uint16_t k = 0; k < 040u; k++) { m50_mem[03400 + k] = 07777; m50_mem[03500 + k] = (uint16_t)(01000u + k); }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 1; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            int ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 1 && c.d == 027
                     && c.t == 0 && c.x == 03400 && m50_mem[03400 + 027] == 0 && m50_mem[03400 + 030] == 07777
                     && m50_mem[03400] == 0;
            check(ok, "ND-100 321B function 1 after log in: the skip, 30B words of 0, word 30B untouched (MONQH 1)");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 2; c.d = 027; c.t = 0; c.x = 03500; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 2,
                  "ND-100 321B function 2: the skip, A kept (MONQH 2)");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 1; c.t = 1; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[03400] == 01000
                 && m50_mem[03400 + 027] == 01027 && m50_mem[03400 + 030] == 07777;
            check(ok, "ND-100 321B function 1 T 1 after the write: the words written, 30B of them (MONQH 4)");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 11; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0201,
                  "ND-100 321B function 11B: 201B in A at P+1 (UEADM 065470B LDA 124 -> 065614B = 201B)");
            /* Functions 3 to 6 and 8: nd-lang probes MONKA and MONKB on lane 2
             * (docs/measurements/moncall-321b-fn3-8-2026-12-09.md). */
            for (uint16_t k = 0; k < 040u; k++) { m50_mem[03400 + k] = 07777; }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 6; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 6 && c.d == 027
                 && c.t == 0 && c.x == 03400 && m50_mem[03400] == 023447 && m50_mem[03401] == 0
                 && m50_mem[03400 + 036] == 0 && m50_mem[03400 + 037] == 07777;
            check(ok, "ND-100 321B function 6: the skip, 37B words 023447B 0 ... 0, word 37B untouched (MONKA 1)");
            {
                /* functions 3 and 4: one word at X, its bits 0 to 3 set into or cleared from UEFLG;
                 * bit 1 while the table's word 0 is 023447B gives 312B at P+1 */
                static const struct { uint16_t fn, t, word; int skip; uint16_t flags; const char* what; } f34[] = {
                    {3, 0, 1, 1, 1, "function 3 word 1: the skip, A D T X and the word kept (MONKB 1)"},
                    {4, 0, 1, 1, 0, "function 4 word 1: the skip (MONKB 2)"},
                    {3, 0, 010, 1, 010, "function 3 word 10B: the skip (MONKB 3)"},
                    {3, 0, 0, 1, 010, "function 3 word 0: the skip (MONKB 5)"},
                    {3, 0, 0177775, 1, 015, "function 3 word 177775B: the skip, bits 0 to 3 only (MONKB 7)"},
                    {4, 0, 0177775, 1, 0, "function 4 word 177775B: the skip (MONKB 10)"},
                    {3, 1, 2, 0, 0, "function 3 T 1 word 2: 312B at P+1 (MONKB 11)"},
                    {4, 1, 2, 0, 0, "function 4 T 1 word 2: 312B at P+1 (MONKB 12)"},
                    {3, 0, 0177777, 0, 0, "function 3 word 177777B: 312B at P+1 (MONKB 13, MONKA 2)"},
                    {4, 0, 0177777, 0, 0, "function 4 word 177777B: 312B at P+1 (MONKA 3)"},
                };
                mon_session()->ue_flags = 0;
                for (size_t q = 0; q < sizeof f34 / sizeof f34[0]; q++) {
                    m50_mem[03600] = f34[q].word;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = f34[q].fn; c.d = 027; c.t = f34[q].t; c.x = 03600;
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    const MonResult r = mon_nd100_dispatch(&ctx, &c);
                    ok = !ctx.halt_requested && c.skip == f34[q].skip && c.d == 027 && c.t == f34[q].t
                         && c.x == 03600 && m50_mem[03600] == f34[q].word
                         && (f34[q].skip ? (r == MON_SUCCESS && c.a == f34[q].fn) : (r == MON_ERROR && c.a == 0312))
                         && (mon_session()->ue_flags & 017u) == f34[q].flags;
                    char msg[120]; snprintf(msg, sizeof msg, "ND-100 321B %s", f34[q].what);
                    check(ok, msg);
                }
                mon_session()->ue_flags = 0;
            }
            for (uint16_t k = 0; k < 040u; k++) { m50_mem[03400 + k] = 0; }
            m50_mem[03400] = 023447;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 5; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 5 && c.x == 03400,
                  "ND-100 321B function 5 with the words function 6 gave: the skip, A D T X kept (MONKA 5)");
            {
                /* Function 5 with other words: the table takes them and keeps them over a restart, which
                 * here is the root's UE-TABLE.JSON (nd-lang probes DEFF and DEFG, lane 2;
                 * docs/measurements/escape-function-2026-12-10.md section 4) */
                m50_mem[03400 + 036] = 01234;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 5; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 5 && c.x == 03400
                      && !ctx.halt_requested,
                      "ND-100 321B function 5 with word 36B 1234B: the skip, A D T X kept (DEFF 2)");
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03500 + k] = 07777; }
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 6; c.d = 027; c.t = 0; c.x = 03500; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[03500] == 023447
                      && m50_mem[03500 + 036] == 01234 && m50_mem[03500 + 037] == 07777,
                      "ND-100 321B function 6 after it: word 36B 1234B (DEFF 3)");
                char tpath[600];
                snprintf(tpath, sizeof tpath, "%s/UE-TABLE.JSON", root);
                struct stat tst;
                check(stat(tpath, &tst) == 0, "ND-100 321B function 5: the table kept in UE-TABLE.JSON (DEFG, a new boot)");
                m50_mem[03400 + 036] = 0;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 5; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1,
                      "ND-100 321B function 5: the carved table back");
                FILE* tf = fopen(tpath, "w");
                if (tf) { fputs("{\"words\": [1, 2]}", tf); fclose(tf); }
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 6; c.d = 027; c.t = 0; c.x = 03500; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 321B function 6 with a UE-TABLE.JSON that is no table: stops by name");
                (void)remove(tpath);
            }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 8; c.d = 027; c.t = 0; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 321B function 10B: the case that passes its check not read, stops by name");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 1; c.t = 5; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 321B T 5 (no device known here): stops by name");
            {
                /* T another terminal with nobody logged in, and devices that are not terminals: nd-lang
                 * probes MOZY and R21A on lane 2 (docs/measurements/moncall-321b-other-terminal-lane2-2026-12-13.md);
                 * the worker UEADM 065562B-065576B (LOGPH, 174B, 311B, the datafield's UE area) */
                mon_device_records_reset();
                #define UE_CALL(fa, ft, fx) do { memset(&c, 0, sizeof c); c.read_word = m50_read; \
                    c.write_word = m50_write; c.skip = -1; c.a = (fa); c.d = 027; c.t = (ft); c.x = (fx); \
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321; } while (0)
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03600 + k] = 07777; }
                UE_CALL(1, 7, 03600);
                MonResult u = mon_nd100_dispatch(&ctx, &c);
                ok = u == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 1 && c.d == 027 && c.t == 7
                     && c.x == 03600 && m50_mem[03600 + 027] == 0 && m50_mem[03600] == 0 && m50_mem[03600 + 030] == 07777;
                check(ok, "ND-100 321B function 1 T 7: 30B words of 0, the skip, A D T X kept (MOZY 2)");
                uint16_t before[MON_UE_DATA_WORDS];
                mon_ue_data_get(before);
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03600 + k] = 07777; }
                UE_CALL(2, 7, 03600);
                u = mon_nd100_dispatch(&ctx, &c);
                check(u == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested, "ND-100 321B function 2 T 7: the skip (R21A 10)");
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03700 + k] = 0; }
                UE_CALL(1, 7, 03700);
                u = mon_nd100_dispatch(&ctx, &c);
                check(u == MON_SUCCESS && m50_mem[03700] == 07777 && m50_mem[03700 + 027] == 07777 && m50_mem[03700 + 030] == 0,
                      "ND-100 321B function 1 T 7 after it: the words written (R21A 11)");
                uint16_t own[MON_UE_DATA_WORDS];
                mon_ue_data_get(own);
                check(memcmp(own, before, sizeof own) == 0, "ND-100 321B function 2 T 7: the own UEDAT not changed");
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03600 + k] = 07777; }
                UE_CALL(7, 044, 03600);
                u = mon_nd100_dispatch(&ctx, &c);
                ok = u == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 7 && c.t == 044
                     && m50_mem[03600] == 0 && m50_mem[03601] == 3 && m50_mem[03602] == 0 && m50_mem[03603] == 07777;
                check(ok, "ND-100 321B function 7 T 44B: 0 3 0, the skip (R21A 1)");
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03600 + k] = 07777; }
                UE_CALL(7, 044, 03600);
                u = mon_nd100_dispatch(&ctx, &c);
                ok = u == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 7 && c.t == 044
                     && m50_mem[03600] == 0 && m50_mem[03601] == 3 && m50_mem[03602] == 0 && m50_mem[03603] == 07777;
                check(ok, "ND-100 321B function 7 T 44B a second time: 0 3 0 again, the skip (MPAD 4)");
                {
                    /* T a terminal with a user logged in: nd-lang probe M2PE on lane 2 (lane2-commands/M2PE.cmds,
                     * 2026-12-22): SYSTEM on terminal 47B, idle: 0 3 0; after its PMOZP ended with ERROR 00 AT 5:
                     * 030060B 2 5, then 0 3 0 (taken). */
                    static MonSession s47;
                    mon_session_init(&s47);
                    (void)mon_session_add(&s47, 047);
                    s47.logged_in = true;
                    for (uint16_t k = 0; k < 040u; k++)
                    {
                        m50_mem[03600 + k] = 07777;
                    }
                    UE_CALL(7, 047, 03600);
                    u = mon_nd100_dispatch(&ctx, &c);
                    ok = u == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.t == 047 &&
                         m50_mem[03600] == 0 && m50_mem[03601] == 3 && m50_mem[03602] == 0 &&
                         m50_mem[03603] == 07777;
                    check(ok, "ND-100 321B function 7 T 47B, a user logged in there, nothing set: "
                              "0 3 0 (M2PE 3)");
                    s47.last_error.code = 030060u;
                    s47.last_error.rerpr = 5u;
                    for (uint16_t k = 0; k < 040u; k++)
                    {
                        m50_mem[03600 + k] = 07777;
                    }
                    UE_CALL(7, 047, 03600);
                    u = mon_nd100_dispatch(&ctx, &c);
                    ok = u == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                         m50_mem[03600] == 030060 && m50_mem[03601] == 2 && m50_mem[03602] == 5 &&
                         m50_mem[03603] == 07777;
                    check(ok, "ND-100 321B function 7 T 47B after its ERROR 00 AT 5: 030060B 2 5 "
                              "(M2PE 3, second run)");
                    for (uint16_t k = 0; k < 040u; k++)
                    {
                        m50_mem[03600 + k] = 07777;
                    }
                    UE_CALL(7, 047, 03600);
                    u = mon_nd100_dispatch(&ctx, &c);
                    ok = u == MON_SUCCESS && !ctx.halt_requested && m50_mem[03600] == 0 &&
                         m50_mem[03601] == 3 && m50_mem[03602] == 0;
                    check(ok,
                          "ND-100 321B function 7 T 47B again: 0 3 0, the error taken (M2PE 4)");
                    mon_session_remove(&s47);
                }
                for (uint16_t k = 0; k < 040u; k++) { m50_mem[03600 + k] = 07777; }
                UE_CALL(6, 7, 03600);
                u = mon_nd100_dispatch(&ctx, &c);
                check(u == MON_SUCCESS && c.skip == 1 && m50_mem[03600] == 023447 && m50_mem[03601] == 0,
                      "ND-100 321B function 6 T 7: the table, the skip (R21A 3)");
                m50_mem[03600] = 006006;
                UE_CALL(3, 7, 03600);
                u = mon_nd100_dispatch(&ctx, &c);
                check(u == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0312 && c.t == 7,
                      "ND-100 321B function 3 T 7 word 6006B: 312B at P+1 (R21A 4)");
                m50_mem[03600] = 1;
                UE_CALL(3, 7, 03600);
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 321B function 3 T 7 word 1: another terminal's flags not measured, stops by name");
                static const uint16_t not_term[] = {2, 3};
                for (size_t q = 0; q < 2; q++) {
                    UE_CALL(7, not_term[q], 03600);
                    u = mon_nd100_dispatch(&ctx, &c);
                    char msg[100];
                    snprintf(msg, sizeof msg, "ND-100 321B function 7 T %oB: 311B at P+1, D T X kept (MOZY 3, R21A 5)",
                             not_term[q]);
                    check(u == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0311 && c.d == 027
                          && c.t == not_term[q] && c.x == 03600, msg);
                }
                UE_CALL(7, 0400, 03600);
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 321B T 400B: whether LOGPH finds it is not known here, stops by name");
                UE_CALL(5, 7, 03600);
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 321B function 5 T 7: not measured, stops by name");
                #undef UE_CALL
                mon_device_records_reset();
            }
            {
                /* 347B NucleusFunction: SERVE 047072B with no NUCLEUS server gives 101025B NNOTI in A at P+1;
                 * nd-lang probe R21B on lane 2, T 1, 44B, 2, 100B */
                static const uint16_t ts[] = {1, 044, 2, 0100};
                for (size_t q = 0; q < 4; q++) {
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 0; c.d = 027; c.t = ts[q]; c.x = 033; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0347;
                    const MonResult u = mon_nd100_dispatch(&ctx, &c);
                    char msg[100];
                    snprintf(msg, sizeof msg, "ND-100 347B T %oB: A 101025B NNOTI at P+1, D T X kept (R21B)", ts[q]);
                    check(u == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0101025 && c.d == 027
                          && c.t == ts[q] && c.x == 033, msg);
                }
            }
            mon_ue_data_put(ue0);
            /* Function 7, the last error: nd-lang probes MONTA, MONTB and MONTC on lane 2.
             * first 0: 64B with the code just before; 1: program start only, 2: 0B between,
             * 3: 65B between, 4: a user break between. Each area word starts as 7777B. */
            {
                static const struct { uint16_t code; int how; uint16_t w0, w1; int n; const char* what; } f7[] = {
                    {0, 0, 0, 0, 2, "nothing (MONTA 1)"}, {046, 1, 046, 3, 3, "64B 46B (MONTA 4)"},
                    {01046, 1, 01046, 2, 3, "64B 1046B (MONTB 3)"}, {056, 2, 0, 0, 2, "64B 56B, 0B (MONTB, MONTD 1)"},
                    {046, 3, 046, 3, 3, "65B 46B, the next program (MONTC, MONTD 1)"},
                    {0, 4, 0, 5, 2, "a user break, the next program"}, {0, 0, 0, 0, 2, "read again: cleared"},
                };
                mon_terminal_state_init();
                for (size_t q = 0; q < sizeof f7 / sizeof f7[0]; q++) {
                    MonContext e; memset(&e, 0, sizeof e); MonNd100 z; memset(&z, 0, sizeof z);
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    if (f7[q].code) mon_print_error_text(f7[q].code);
                    if (f7[q].how == 2) { z.skip = -1; e.mon_number = 0; mon_nd100_dispatch(&e, &z); }
                    if (f7[q].how == 3) { z.skip = -1; z.a = f7[q].code; e.mon_number = 065; mon_nd100_dispatch(&e, &z); }
                    if (f7[q].how == 4) mon_last_error_user_break();
                    if (f7[q].how >= 2) mon_program_load(MON_CPU_ND100, "F7", 0);
                    for (uint16_t k = 0; k < 010u; k++) m50_mem[03400 + k] = 07777;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 7; c.d = 027; c.t = (uint16_t)(q & 1u); c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    int o7 = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 7 && c.x == 03400
                             && m50_mem[03400] == f7[q].w0 && m50_mem[03401] == f7[q].w1
                             && m50_mem[03402] == (f7[q].n == 3 ? 0 : 07777) && m50_mem[03403] == 07777;
                    char msg[120]; snprintf(msg, sizeof msg, "ND-100 321B function 7 after %s", f7[q].what);
                    check(o7, msg);
                    mon_last_error_program_exit();
                }
                mon_program_load(MON_CPU_ND100, "F7", 0);
                mon_program_load(MON_CPU_ND100, "F7", 0);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 7; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 321B function 7 after a program that ended in a way not measured: stops by name");
                /* A program ended by ERROR 24 (PRIVILEGED or ILLEGAL INSTRUCTION, "ERROR 24 AT 5"): the
                 * next program reads "24" (031064B), 2 and the printed address 5, then 0 0 (nd-lang
                 * probes MONVA to MONVD on lane 2, docs/measurements/moncall-321b-fn7-2026-12-09.md). */
                mon_terminal_state_init();
                mon_program_load(MON_CPU_ND100, "F7", 0);
                mon_last_error_error24(5);
                mon_program_load(MON_CPU_ND100, "F7", 0);
                for (int r = 0; r < 2; r++) {
                    for (uint16_t k = 0; k < 010u; k++) m50_mem[03400 + k] = 07777;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 7; c.d = 027; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    const int called = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1;
                    const int ok = called && (r == 0
                        ? m50_mem[03400] == 031064 && m50_mem[03401] == 2 && m50_mem[03402] == 5 && m50_mem[03403] == 07777
                        : m50_mem[03400] == 0 && m50_mem[03401] == 0 && m50_mem[03402] == 07777);
                    check(ok, r == 0 ? "ND-100 321B function 7 after ERROR 24 AT 5: 031064B 2 5 (MONVB, MONVD)"
                                     : "ND-100 321B function 7 read again after ERROR 24: 0 0");
                }
                /* ERROR 24, then a program that ends with MON 0B, then one that reads function 7: 0 0, and after 64B 46B
                 * 46B 3 0, so the 0B end cleared the error and its address (RERPR) too (nd-lang probes MONVA, M2E0,
                 * MONVB typed one after another on lane 2, 2026-12-22). A program that ends by starting another one
                 * after that is no end with an error set (application lane: INSTALL-FH-C01's ERROR 24, MON 0B ends,
                 * CC-100-A's chain, then PLANC-100-A-I01's function 7 stopped by name). */
                mon_terminal_state_init();
                mon_program_load(MON_CPU_ND100, "F7", 0);
                mon_last_error_error24(5);
                mon_program_load(MON_CPU_ND100, "F7", 0);
                {
                    MonContext e;
                    memset(&e, 0, sizeof e);
                    MonNd100 z;
                    memset(&z, 0, sizeof z);
                    z.skip = -1;
                    e.mon_number = 0;
                    mon_nd100_dispatch(&e, &z);
                }
                mon_program_load(MON_CPU_ND100, "F7", 0);
                mon_last_error_program_chained();
                mon_program_load(MON_CPU_ND100, "F7", 0);
                for (int r = 0; r < 2; r++)
                {
                    if (r == 1)
                        mon_last_error_set(046);
                    for (uint16_t k = 0; k < 010u; k++)
                        m50_mem[03400 + k] = 07777;
                    memset(&c, 0, sizeof c);
                    c.read_word = m50_read;
                    c.write_word = m50_write;
                    c.skip = -1;
                    c.a = 7;
                    c.d = 027;
                    c.x = 03400;
                    memset(&ctx, 0, sizeof ctx);
                    ctx.mon_number = 0321;
                    const int called = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1;
                    const int ok =
                        called &&
                        (r == 0
                             ? m50_mem[03400] == 0 && m50_mem[03401] == 0 && m50_mem[03402] == 07777
                             : m50_mem[03400] == 046 && m50_mem[03401] == 3 && m50_mem[03402] == 0);
                    if (!called)
                        printf("     function 7 did not answer (halt %d)\n", ctx.halt_requested);
                    check(ok, r == 0 ? "ND-100 321B function 7 after ERROR 24, a 0B end and a "
                                       "chain: 0 0 (MONVA, M2E0, MONVB)"
                                     : "ND-100 321B function 7 then after 64B 46B: 46B 3 0, the "
                                       "address cleared by the 0B end");
                }
                /* A chain with an error set makes RERNU and RERPR unknown (M2CS, MOZS measured only with nothing set); a
                 * later 0B end writes 0 to both (MONVA, M2E0, MONVB), so function 7 after it reads 0 0 (application lane
                 * logs-66: NC-A06 and CAT-CAT5-B06 chained, then 0B ends, then INSTALL-FH-C01 stopped by name). After a
                 * chain with a user break set, then a 0B end: 0 5, as the chain and the 0B end both keep the break (M2BK). */
                for (int b = 0; b < 2; b++)
                {
                    mon_terminal_state_init();
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    if (b == 0)
                    {
                        mon_last_error_set(056); /* set while the program runs, then it chains */
                    }
                    else
                    {
                        mon_last_error_user_break(); /* the first program ends by a break */
                        mon_program_load(MON_CPU_ND100, "F7", 0); /* the next one chains */
                    }
                    mon_last_error_program_chained();
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    {
                        MonContext e;
                        memset(&e, 0, sizeof e);
                        MonNd100 z;
                        memset(&z, 0, sizeof z);
                        z.skip = -1;
                        e.mon_number = 0;
                        mon_nd100_dispatch(&e, &z);
                    }
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    for (uint16_t k = 0; k < 010u; k++)
                        m50_mem[03400 + k] = 07777;
                    memset(&c, 0, sizeof c);
                    c.read_word = m50_read;
                    c.write_word = m50_write;
                    c.skip = -1;
                    c.a = 7;
                    c.d = 027;
                    c.x = 03400;
                    memset(&ctx, 0, sizeof ctx);
                    ctx.mon_number = 0321;
                    const MonResult r7 = mon_nd100_dispatch(&ctx, &c);
                    const int ok = b == 0
                                       ? r7 == MON_SUCCESS && c.skip == 1 && m50_mem[03400] == 0 &&
                                             m50_mem[03401] == 0 && m50_mem[03402] == 07777
                                       : r7 == MON_SUCCESS && c.skip == 1 && m50_mem[03400] == 0 &&
                                             m50_mem[03401] == 5 && m50_mem[03402] == 07777;
                    check(ok, b == 0 ? "ND-100 321B function 7 after a chain with an error set, "
                                       "then a 0B end: 0 0"
                                     : "ND-100 321B function 7 after a chain with a user break "
                                       "set, then a 0B end: 0 5 (M2BK: both keep the break)");
                }
                /* A user break ends a program in the measured way whatever came before it: the next
                 * program reads 0 5 (MONTA table, "the program before stopped with ESCAPE"); ESCAPE
                 * after ERROR 24 left RERNU 0 too (MONVB after MONVA and ESCAPE, lane 2). Before,
                 * the earlier unmeasured end was kept and function 7 stopped by name. */
                static const int before_break[] = {0, 1};   /* 0: an end not measured, 1: ERROR 24 */
                for (int b = 0; b < 2; b++) {
                    mon_terminal_state_init();
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    if (before_break[b]) mon_last_error_error24(5);
                    mon_program_load(MON_CPU_ND100, "F7", 0);   /* b 0: the first ended in a way not measured */
                    mon_last_error_user_break();
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    for (uint16_t k = 0; k < 010u; k++) m50_mem[03400 + k] = 07777;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 7; c.d = 027; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    const int ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1
                        && m50_mem[03400] == 0 && m50_mem[03401] == 5 && m50_mem[03402] == 07777;
                    check(ok, before_break[b]
                        ? "ND-100 321B function 7 after ERROR 24, then a user break in the next program: 0 5"
                        : "ND-100 321B function 7 after an end not measured, then a user break: 0 5");
                }
                /* Ends through a monitor call (nd-lang probes MOZP, MOZQ, MOZS, MOZT, command file UE7 on
                 * lane 2, docs/measurements/round19-lane2-2026-12-13.md section 7): MON 342B ILLEGAL
                 * MONITOR CALL ("ERROR 00 AT 5") gives "00" 2 5; 134B ExitRTProgram ("USER BREAK AT 5B")
                 * leaves what was there: 0 0 on its own, "00" 2 5 after an ILLEGAL MONITOR CALL. */
                for (int k = 0; k < 3; k++) {
                    mon_terminal_state_init();
                    if (k == 2) {
                        mon_program_load(MON_CPU_ND100, "F7", 0);
                        MonContext e; memset(&e, 0, sizeof e); MonNd100 z; memset(&z, 0, sizeof z);
                        z.skip = -1; e.mon_number = 0342; e.return_address = 5; mon_nd100_dispatch(&e, &z);
                    }
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    {
                        MonContext e; memset(&e, 0, sizeof e); MonNd100 z; memset(&z, 0, sizeof z);
                        z.skip = -1; e.mon_number = k == 0 ? 0342 : 0134; e.return_address = 5;
                        mon_nd100_dispatch(&e, &z);
                    }
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    for (uint16_t w = 0; w < 010u; w++) m50_mem[03400 + w] = 07777;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 7; c.d = 027; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    const int called = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1;
                    const int three = m50_mem[03400] == 030060 && m50_mem[03401] == 2 && m50_mem[03402] == 5;
                    const int none = m50_mem[03400] == 0 && m50_mem[03401] == 0 && m50_mem[03402] == 07777;
                    check(called && (k == 1 ? none : three),
                          k == 0 ? "ND-100 321B function 7 after ILLEGAL MONITOR CALL AT 5: 030060B 2 5 (MOZS)"
                          : k == 1 ? "ND-100 321B function 7 after 134B USER BREAK AT: 0 0 (MOZT)"
                                   : "ND-100 321B function 7 after ILLEGAL MONITOR CALL, then 134B: 030060B 2 5 kept");
                }
                /* 104B count 1 unit 0, "ERROR 12 AT 6; ILLEGAL TIME PARAMETER" (MOZR, then MOZU): 030462B 2 6 */
                {
                    mon_terminal_state_init();
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    m50_mem[03600] = 03602; m50_mem[03601] = 03603; m50_mem[03602] = 1; m50_mem[03603] = 0;
                    MonContext e; memset(&e, 0, sizeof e); MonNd100 z; memset(&z, 0, sizeof z);
                    z.read_word = m50_read; z.write_word = m50_write; z.skip = -1; z.a = 03600;
                    e.mon_number = 0104; e.return_address = 6; mon_nd100_dispatch(&e, &z);
                    mon_program_load(MON_CPU_ND100, "F7", 0);
                    for (uint16_t w = 0; w < 010u; w++) m50_mem[03400 + w] = 07777;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 7; c.d = 027; c.x = 03400; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0321;
                    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && m50_mem[03400] == 030462
                              && m50_mem[03401] == 2 && m50_mem[03402] == 6,
                          "ND-100 321B function 7 after 104B ERROR 12 AT 6: 030462B 2 6 (MOZU)");
                }
                mon_terminal_state_init();
            }
        }

        /* 15B SETUP from an ND-100 program (nd-lang probe MONQL on lane 2; T 154B, X 164B):
         * back at P+1, A D T X as loaded, five words at X, word 5 untouched. */
        {
            static const uint16_t cases[][7] = {   /* A, D, then the five words */
                {0, 010, 0153, 0153, 0153, 0157, 017},
                {0, 0, 0153, 0153, 0153, 0153, 017},
                {0, 1, 0153, 0153, 0153, 0154, 07},
                {0, 0100, 0153, 0153, 0153, 0213, 017},
                {1, 010, 0153, 0153, 0153, 0100157, 017},
                {0, 0177777, 0153, 0153, 0153, 0100153, 07},
                {0, 7, 0153, 0153, 0153, 0157, 07},
            };
            for (uint32_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
                for (uint16_t k = 0; k < 010u; k++) m50_mem[0164 + k] = 07777;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = cases[n][0]; c.d = cases[n][1]; c.t = 0154; c.x = 0164;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 015;
                int ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == cases[n][0]
                         && c.d == cases[n][1] && c.t == 0154 && c.x == 0164 && m50_mem[0164 + 5] == 07777;
                for (uint16_t k = 0; k < 5u; k++) ok = ok && m50_mem[0164 + k] == cases[n][2 + k];
                char what[96];
                snprintf(what, sizeof what, "ND-100 15B A %o D %o: P+1, registers kept, the five words (MONQL)",
                         cases[n][0], cases[n][1]);
                check(ok, what);
            }
        }

        /* 25B SetPosition after a fresh 15B (nd-lang probe MONQO: A:D 12B, T 152B, X 0164):
         * D -> word 2 and word 4; P+1, registers kept. */
        {
            static const uint16_t cases[][5] = {   /* count, A, D, word 2, word 4 */
                {012, 0, 0, 0151, 017}, {012, 0, 1, 0152, 013}, {012, 0, 2, 0152, 017},
                {012, 0, 5, 0154, 013}, {012, 0, 011, 0156, 013}, {012, 0, 012, 0156, 017},
                {012, 0, 013, 0157, 013}, {012, 0, 0177777, 0151, 017}, {012, 1, 0, 0151, 017},
                {012, 0177777, 0, 0151, 017}, {010, 0, 011, 0156, 013}, {013, 0, 3, 0153, 03},
            };
            for (uint32_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 0; c.d = cases[n][0]; c.t = 0152; c.x = 0164;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 015;
                (void)mon_nd100_dispatch(&ctx, &c);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = cases[n][1]; c.d = cases[n][2]; c.t = 0152; c.x = 0164;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 025;
                int ok = mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == cases[n][1]
                         && c.d == cases[n][2] && c.t == 0152 && c.x == 0164 && m50_mem[0164] == 0151
                         && m50_mem[0164 + 1] == 0151 && m50_mem[0164 + 2] == cases[n][3]
                         && m50_mem[0164 + 4] == cases[n][4];
                char what[96];
                snprintf(what, sizeof what, "ND-100 25B count %o, A %o D %o: word 2 %o, word 4 %o (MONQO)",
                         cases[n][0], cases[n][1], cases[n][2], cases[n][3], cases[n][4]);
                check(ok, what);
            }
        }

        /* 20B WCI (nd-lang probes MONQN and MONQP): 15B with A:D 5 on three words of 7777B at
         * 0145, then seven bytes 141B + n; then 15B A:D 4 on A B C D E at 0146, 25B D 1, and
         * five bytes. */
        {
            static const uint16_t w2[5] = {0145, 0145, 0146, 0146, 0147};
            static const uint16_t w4[5] = {03, 07, 03, 07, 03};
            for (uint16_t k = 0; k < 3u; k++) m50_mem[0145 + k] = 07777;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 0; c.d = 5; c.t = 0145; c.x = 0150;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 015;
            (void)mon_nd100_dispatch(&ctx, &c);
            int ok = 1;
            for (uint16_t n = 0; n < 7u; n++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = (uint16_t)(0141u + n); c.d = 0; c.t = 0145; c.x = 0150;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 020;
                MonResult r = mon_nd100_dispatch(&ctx, &c);
                if (n < 5u) {
                    ok = ok && r == MON_SUCCESS && c.skip == 1 && c.a == 0141u + n && m50_mem[0150 + 2] == w2[n]
                         && m50_mem[0150 + 4] == w4[n];
                } else {
                    ok = ok && r == MON_ERROR && c.skip == 0 && c.a == 044 && m50_mem[0150 + 2] == 0147;
                }
            }
            ok = ok && m50_mem[0145] == 060542 && m50_mem[0146] == 061544 && m50_mem[0147] == 062777;
            check(ok, "ND-100 20B: five bytes left, right, left, right, left, then 44B at P+1 twice (MONQN)");

            m50_mem[0146] = 040502; m50_mem[0147] = 041504; m50_mem[0150] = 042400;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 0; c.d = 4; c.t = 0146; c.x = 0151;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 015;
            (void)mon_nd100_dispatch(&ctx, &c);
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.d = 1; c.t = 0146; c.x = 0151;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 025;
            (void)mon_nd100_dispatch(&ctx, &c);
            ok = 1;
            for (uint16_t n = 0; n < 5u; n++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = (uint16_t)(0141u + n); c.t = 0146; c.x = 0151;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 020;
                MonResult r = mon_nd100_dispatch(&ctx, &c);
                ok = ok && (n < 3u ? (r == MON_SUCCESS && c.skip == 1) : (r == MON_ERROR && c.a == 044));
            }
            ok = ok && m50_mem[0146] == 040541 && m50_mem[0147] == 061143 && m50_mem[0150] == 042400
                 && m50_mem[0151 + 2] == 0147 && m50_mem[0151 + 4] == 017;
            check(ok, "ND-100 20B after 25B D 1 on four bytes: three bytes, then 44B (MONQP)");
        }

        /* 321B from an ND-500 program with function 0 and a descriptor (nd-lang probe G321P on
         * lane 2, a direct call, count 48): the normal return, W1 201B, the area not written
         * (BUGS.md M33). Functions above 8: test_321B_nd500_function_outside. */
        {
            MonContext x;
            init_ctx(&x);
            mock_write_word(NULL, 0x300, 0u);
            mock_write_word(NULL, 0x304, 0u);
            mock_write_word(NULL, 0x400, 48u);
            mock_write_word(NULL, 0x404, 0x500u);
            for (uint32_t i = 0; i < 48u; i += 4u) mock_write_word(NULL, 0x500u + i, 0x5A5A5A5Au);
            x.set_i1 = mock_set_i1;
            last_i1 = 0u;
            x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304; x.arg_addresses[2] = 0x400;
            x.mon_number = 0321;
            int kept = 1;
            MonResult r0 = mon_dispatch(&x);
            for (uint32_t i = 0; i < 48u; i += 4u) if (mock_read_word(NULL, 0x500u + i) != 0x5A5A5A5Au) kept = 0;
            check(r0 == MON_SUCCESS && !x.halt_requested && x.error_flag == 0 && last_i1 == 0201u &&
                      mock_read_word(NULL, 0x300) == 0u && kept,
                  "ND-500 321B function 0 with a descriptor: normal return, W1 201B, the area kept (G321P)");
        }

        /* 321B function 1 from an ND-500 program with a direct call 37000000321B, the form
         * WP-500-N08 uses (0x0809D6DC): the function, the user, and a descriptor [byte count:4]
         * [area address:4] (nd-lang probe G321J, SINTRAN III VSX/500 L on nd100x, lane 2).
         * A user logged in without User Environment: count 48 gave 24 halfwords of 0 and left the
         * halfwords after them; count 10 wrote 10 bytes. BUGS.md M42. */
        {
            static const uint16_t none[MON_UE_DATA_WORDS] = {0};
            mon_ue_data_put(none);
            MonContext x;
            int ok = 1;
            static const uint32_t counts[2] = {48u, 10u};
            for (int n = 0; n < 2; n++) {
                init_ctx(&x);
                for (uint32_t a = 0x500; a < 0x540; a += 4u) mock_write_word(NULL, a, 0x5A5A5A5Au);
                mock_write_word(NULL, 0x300, 1u);
                mock_write_word(NULL, 0x304, 0u);
                mock_write_word(NULL, 0x400, counts[n]);
                mock_write_word(NULL, 0x404, 0x500u);
                x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                x.arg_addresses[2] = 0x400;
                x.mon_number = 0321;
                ok = ok && mon_dispatch(&x) == MON_SUCCESS && !x.halt_requested;
                for (uint32_t b = 0; b < 0x40u; b++) {
                    ok = ok && mock_read_byte(NULL, 0x500 + b) == (b < counts[n] ? 0u : 0x5Au);
                }
            }
            check(ok, "ND-500 321B function 1, descriptor form: count 48 gives the 24 halfwords of "
                      "UEDAT (0 without a UE log-in), count 10 gives 10 bytes, the rest untouched (G321J)");

            /* Another user from the ND-500 is a logical device number (G321J, G321K, lane 2): 2 and 3 gave
             * ERRCODE 311B THE SPECIFIED DEVICE IS NOT A TERMINAL, -1 gave 127B FILE NUMBER OUT OF RANGE, and
             * nothing was read or written. BUGS.md M42. */
            {
                static const uint32_t users[3] = {2u, 3u, 0xFFFFFFFFu};
                static const uint32_t errs[3] = {0311u, 0311u, 0127u};
                int dk = 1;
                for (int n = 0; n < 3; n++) {
                    init_ctx(&x);
                    for (uint32_t a = 0x500; a < 0x540; a += 4u) mock_write_word(NULL, a, 0x5A5A5A5Au);
                    mock_write_word(NULL, 0x300, n == 2 ? 2u : 1u);
                    mock_write_word(NULL, 0x304, users[n]);
                    mock_write_word(NULL, 0x400, 48u);
                    mock_write_word(NULL, 0x404, 0x500u);
                    x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                    x.arg_addresses[2] = 0x400;
                    x.mon_number = 0321;
                    dk = dk && mon_dispatch(&x) == MON_ERROR && !x.halt_requested && x.error_code == errs[n];
                    for (uint32_t b = 0; b < 0x40u; b++) dk = dk && mock_read_byte(NULL, 0x500 + b) == 0x5Au;
                }
                check(dk, "ND-500 321B for user 2 and 3 (function 1): 311B, for -1 (function 2): 127B, the area untouched (G321K, G321L)");
            }

            /* Function 1, the edges (nd-lang probe G321L, lane 2): the count is unsigned and
             * cut at 48; count 0 writes nothing; count 9 writes 9 bytes; all without an error
             * return. The record here is UEDAT holding 0x1200 + k in halfword k. */
            {
                uint16_t rec[MON_UE_DATA_WORDS];
                for (uint32_t k = 0; k < MON_UE_DATA_WORDS; k++) rec[k] = (uint16_t)(0x1200u + k);
                mon_ue_data_put(rec);
                static const uint32_t cnt[4] = {0u, 50u, 9u, 0xFFFFFFFFu};
                static const uint32_t got[4] = {0u, 48u, 9u, 48u};
                ok = 1;
                for (int n = 0; n < 4; n++) {
                    init_ctx(&x);
                    for (uint32_t a = 0x500; a < 0x540; a += 4u) mock_write_word(NULL, a, 0x5A5A5A5Au);
                    mock_write_word(NULL, 0x300, 1u);
                    mock_write_word(NULL, 0x304, 0u);
                    mock_write_word(NULL, 0x400, cnt[n]);
                    mock_write_word(NULL, 0x404, 0x500u);
                    x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                    x.arg_addresses[2] = 0x400;
                    x.mon_number = 0321;
                    ok = ok && mon_dispatch(&x) == MON_SUCCESS && !x.halt_requested;
                    for (uint32_t b = 0; b < 0x40u; b++) {
                        const uint8_t want = b < got[n]
                            ? (uint8_t)((b & 1u) ? (0x1200u + b / 2u) & 0xFFu : (0x1200u + b / 2u) >> 8)
                            : 0x5Au;
                        ok = ok && mock_read_byte(NULL, 0x500 + b) == want;
                    }
                }
                check(ok, "ND-500 321B function 1: count 0 writes nothing, 50 and 37777777777B write "
                          "48 bytes, 9 writes 9 bytes, no error return (G321L B, C, D, H)");
            }

            /* Function 2 writes the record from the area (nd-lang probes G321K, G321L, G321M,
             * lane 2, as SYSTEM and as a user without SYSTEM rights alike): count 48 stores 24
             * halfwords that function 1 then gives back; count 10 stores 5 halfwords and keeps
             * the rest; user 1 is the same as user 0; count 0 stores nothing; count 50 and
             * 37777777777B store 48 bytes; the area is not written; no error return. */
            {
                static const uint16_t none[MON_UE_DATA_WORDS] = {0};
                static const uint32_t cnt[5] = {48u, 10u, 0u, 50u, 0xFFFFFFFFu};
                static const uint32_t usr[5] = {0u, 1u, 0u, 0u, 1u};
                static const uint32_t put[5] = {48u, 10u, 0u, 48u, 48u};
                ok = 1;
                for (int n = 0; n < 5; n++) {
                    mon_ue_data_put(none);
                    init_ctx(&x);
                    for (uint32_t k = 0; k < 0x20u; k++) {
                        mock_write_byte(NULL, 0x500 + 2u * k, (uint8_t)(0x90u + k));
                        mock_write_byte(NULL, 0x501 + 2u * k, (uint8_t)(0x10u + k));
                    }
                    mock_write_word(NULL, 0x300, 2u);
                    mock_write_word(NULL, 0x304, usr[n]);
                    mock_write_word(NULL, 0x400, cnt[n]);
                    mock_write_word(NULL, 0x404, 0x500u);
                    x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                    x.arg_addresses[2] = 0x400;
                    x.mon_number = 0321;
                    ok = ok && mon_dispatch(&x) == MON_SUCCESS && !x.halt_requested;
                    uint16_t rec[MON_UE_DATA_WORDS];
                    mon_ue_data_get(rec);
                    for (uint32_t k = 0; k < MON_UE_DATA_WORDS; k++) {
                        const uint16_t want = 2u * k < put[n] ? (uint16_t)(((0x90u + k) << 8) | (0x10u + k)) : 0u;
                        ok = ok && rec[k] == want;
                    }
                    for (uint32_t k = 0; k < 0x20u; k++) {
                        ok = ok && mock_read_byte(NULL, 0x500 + 2u * k) == (uint8_t)(0x90u + k) &&
                             mock_read_byte(NULL, 0x501 + 2u * k) == (uint8_t)(0x10u + k);
                    }
                }
                check(ok, "ND-500 321B function 2: count 48 stores 24 halfwords, 10 stores 5, 0 none, "
                          "50 and 37777777777B 48 bytes; user 1 as user 0; the area kept (G321K, G321L)");
                mon_ue_data_put(none);
            }

            /* Functions 3 to 8 (no ND-500 program found calls them) stop by name. A user other than 0 and 1
             * (2, 3 and -1, G321K H, G321L G, K, L) is checked above: 311B and 127B. */
            {
                static const struct { uint32_t fn, user; const char *what; } g[] = {
                    {3u, 0u, "ND-500 321B function 3: not measured, stops by name"},
                    {8u, 0u, "ND-500 321B function 8: not measured, stops by name"},
                };
                for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                    init_ctx(&x);
                    mock_write_word(NULL, 0x300, g[k].fn);
                    mock_write_word(NULL, 0x304, g[k].user);
                    mock_write_word(NULL, 0x400, 48u);
                    mock_write_word(NULL, 0x404, 0x500u);
                    x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                    x.arg_addresses[2] = 0x400;
                    x.mon_number = 0321;
                    check(mon_dispatch(&x) == MON_ERROR && x.halt_requested, g[k].what);
                }
                /* Function 2 with an odd count: count 9 kept the low byte of halfword 4, count 1
                 * gave 0 in the low byte of halfword 0 (G321M), no rule found; stops by name. */
                init_ctx(&x);
                mock_write_word(NULL, 0x300, 2u);
                mock_write_word(NULL, 0x304, 0u);
                mock_write_word(NULL, 0x400, 9u);
                mock_write_word(NULL, 0x404, 0x500u);
                x.arg_count = 3; x.arg_addresses[0] = 0x300; x.arg_addresses[1] = 0x304;
                x.arg_addresses[2] = 0x400;
                x.mon_number = 0321;
                check(mon_dispatch(&x) == MON_ERROR && x.halt_requested,
                      "ND-500 321B function 2 with an odd count: no rule measured, stops by name (G321M)");
            }
        }

        /* 65B from an ND-100 program (nd-lang probes MONQR, MONQS, MONQT on lane 2): A the error
         * number; CR LF, the text, CR LF as 64B prints it, then the program ends */
        {
            static const struct { uint16_t a; const char *out; const char *what; } g[] = {
                {056, "\r\nNO SUCH FILE NAME\r\n", "ND-100 65B A 56B: the text, then the program ends (MONQR)"},
                {0, "\r\n\r\n", "ND-100 65B A 0: an empty text, then the program ends (MONQS)"},
                {0177777, "\r\n\r\n", "ND-100 65B A 177777B: an empty text, then the program ends (MONQT)"},
                {0127252, "\r\n\r\n", "ND-100 65B A 127252B: an empty text, then the program ends (MONRE)"},
                {0106160, "\r\n\r\n", "ND-100 65B A 106160B: an empty text, then the program ends (MPAN)"},
                {010066, "\r\n\r\n", "ND-100 65B A 10066B: an empty text, then the program ends (MB6C)"},
            };
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = g[k].a; c.d = 2; c.t = 3; c.x = 4;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r == MON_SUCCESS && ctx.program_ended && ctx.halt_requested && strcmp(out_text, g[k].out) == 0,
                      g[k].what);
            }
        }

        /* The error device's report after 65B from an ND-100 background program (nd-lang
         * docs/measurements/p2-3-to-p2-7-lane2-2026-12-20.md, P2-4, ACC-S-32-203900A and CPU-TYPE on lane 2,
         * terminal 1, error device 1): CR LF, "ERROR   * 15B:35B * <date> * BAKnn.<return address>B", then
         * "SINTRAN III Runtime System", "File-system error" and the text, each indented 10, each ending CR LF.
         * The host prints it after its @ (mon_error_report_take). An empty text gives the code in octal
         * (10066B, nd-lang 65b-lane2-2026-12-17.md). */
        {
            static const struct { uint16_t a; uint16_t ret; const char *tail; const char *what; } g[] = {
                {056, 066154, ".66154B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                              "          No such file name\r\n", "65B A 56B: the report, BAKnn.66154B (ACC-S-32)"},
                {0123, 0215, ".215B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                             "          Not open for sequential write\r\n", "65B A 123B: the report, BAKnn.215B (CPU-TYPE)"},
                {046, 010, ".10B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                           "          No such user name\r\n", "65B A 46B: the report (lane B probe QERB)"},
                {0366, 010, ".10B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                            "          Program is active\r\n", "65B A 366B: the report's own words (QERC)"},
                {0260, 010, ".10B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                            "          File access reentrant segments are not loaded\r\n",
                 "65B A 260B: the report's own words (QERD)"},
                {010066, 0100, ".100B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                               "          10066B\r\n", "65B A 10066B: the report gives the code in octal (65b-lane2)"},
            };
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                char report[512];
                char head[48];
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = g[k].a; c.d = 2; c.t = 3; c.x = 4;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065; ctx.return_address = g[k].ret;
                out_len = 0; out_text[0] = '\0';
                (void)mon_error_report_take(report, sizeof report);
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                const size_t n = mon_error_report_take(report, sizeof report);
                snprintf(head, sizeof head, "\r\nERROR   * 15B:35B * ");
                const size_t tl = strlen(g[k].tail);
                char bak[16];
                snprintf(bak, sizeof bak, " * BAK%02u", (unsigned)mon_session()->background_no);
                /* "\r\nERROR   * 15B:35B * " then "yyyy-mm-dd hh:mm:ss", " * BAKnn", the tail */
                const bool shape = n == strlen(head) + 19u + strlen(bak) + tl && strncmp(report, head, strlen(head)) == 0 &&
                                   report[strlen(head) + 4] == '-' && report[strlen(head) + 7] == '-' &&
                                   report[strlen(head) + 10] == ' ' && report[strlen(head) + 13] == ':' &&
                                   strncmp(report + strlen(head) + 19u, bak, strlen(bak)) == 0 &&
                                   strcmp(report + n - tl, g[k].tail) == 0;
                check(r == MON_SUCCESS && ctx.program_ended && shape, g[k].what);
                check(mon_error_report_take(report, sizeof report) == 0u, "the report is taken once");
            }
            /* UEFLG bit 2 (321B function 3 with 4, as UE-INSTALL-C01 sets it): 65B with 46B printed NOTHING on the own
             * terminal and the program ended, while the console's report was written the same, with the text (nd-lang
             * probe M65UF, lane 2 boot 52, MLB52.cmds, 2026-12-25: "BAK01.37B" ... "No such user name", on the console
             * and from terminal 39 alike; the control M65UE without the bit printed NO SUCH USER NAME). This passed as
             * soon as it was written: the handler already went through mon_print_error_text; it pins the measurement. */
            {
                static const char tail[] = ".37B\r\n          SINTRAN III Runtime System\r\n          File-system error\r\n"
                                           "          No such user name\r\n";
                char report[512];
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 046; c.d = 1; c.t = 01747; c.x = 020362;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065; ctx.return_address = 037;
                out_len = 0; out_text[0] = '\0';
                (void)mon_error_report_take(report, sizeof report);
                mon_session()->ue_flags = 04u;
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                mon_session()->ue_flags = 0u;
                const size_t n = mon_error_report_take(report, sizeof report);
                check(r == MON_SUCCESS && ctx.program_ended && out_len == 0 && n > sizeof tail &&
                          strcmp(report + n - (sizeof tail - 1u), tail) == 0,
                      "65B A 46B with UEFLG bit 2: nothing on the own terminal, the console report with the text (M65UF)");
            }
            /* not measured: the report's text for a code above 377B that has a text (1000B: MONRG measured the
             * text through 64B, not the error device's report); stopped by name first */
            {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 01000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065; ctx.return_address = 0100;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r1 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r1 == MON_ERROR && ctx.halt_requested && !ctx.program_ended && out_text[0] == '\0',
                      "65B A 1000B: the report's text is not measured, stops by name");
            }
            /* From an RT program (nd-lang probe MRT1, RT program RTP65 loaded with RT-LOADER,
             * docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.19 (4)): the same report with the
             * RT program's name and the address after the MON, "RTP65.2B"; the program ended (PASSIVE after) */
            {
                MonRtProgram rp;
                memset(&rp, 0, sizeof rp);
                (void)snprintf(rp.name, sizeof rp.name, "%s", "RTP65");
                MonSession *ses = mon_session();
                MonRtProgram *was_rt = ses->rt_program;
                ses->rt_program = &rp;
                char report[512];
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.a = 010066;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 065;
                ctx.return_address = 02;
                (void)mon_error_report_take(report, sizeof report);
                out_len = 0;
                out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r2 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                const size_t n2 = mon_error_report_take(report, sizeof report);
                static const char tail[] = " * RTP65.2B\r\n          SINTRAN III Runtime System\r\n"
                                           "          File-system error\r\n          10066B\r\n";
                check(r2 == MON_SUCCESS && ctx.program_ended && n2 > sizeof tail &&
                          strncmp(report, "\r\nERROR   * 15B:35B * ", 22) == 0 &&
                          strcmp(report + n2 - (sizeof tail - 1u), tail) == 0,
                      "65B A 10066B from an RT program: the report names it, RTP65.2B (MRT1)");
                ses->rt_program = was_rt;
            }
            /* a program on terminal 39: the block is the console's still, named by its own background program
             * (BAK02 for terminal 39, as OTH5 showed for 105B; new-planc 215b-105b-other-user-2026-12-18.md) */
            {
                char report[512];
                const uint16_t was = mon_session()->terminal_no;
                mon_session_set_terminal(mon_session(), 047);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 056; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065; ctx.return_address = 010;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r2 = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                const size_t n2 = mon_error_report_take(report, sizeof report);
                char bak[24];
                snprintf(bak, sizeof bak, " * BAK%02u.10B\r\n", (unsigned)mon_session()->background_no);
                check(r2 == MON_SUCCESS && ctx.program_ended && n2 > 0u && mon_session()->background_no != 1u &&
                          strstr(report, bak) != NULL && strstr(report, "          No such file name\r\n") != NULL,
                      "65B on terminal 39: the report for the console, BAKnn of terminal 39");
                mon_session_set_terminal(mon_session(), was);
            }
            /* not measured, stopped by name before anything is printed: an error device other than 1 */
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 056; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 065; ctx.return_address = 0100;
            out_len = 0; out_text[0] = '\0';
            mon_error_device_set(37u);
            mon_file_table_set_console(&capture_console);
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            mon_error_device_set(1u);
            check(r == MON_ERROR && ctx.halt_requested && !ctx.program_ended && out_text[0] == '\0',
                  "65B with error device 37: the report there is not measured, stops by name");
        }

        /* 64B A 41102B from an ND-100 program (nd-lang probe MPAL on lane 2, the code ID-SERVICE-B03 gives;
         * docs/measurements/round23-lane2-2026-12-13.md): CR LF, an empty text, CR LF, back at P+1 with
         * A D T X as loaded */
        {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 041102; c.d = 2; c.t = 3; c.x = 4;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 064;
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            check(r == MON_SUCCESS && !ctx.halt_requested && strcmp(out_text, "\r\n\r\n") == 0 && c.a == 041102 &&
                      c.t == 3 && c.x == 4,   /* D: MPAL gave 2, as loaded; ndmonlib gives the code (BUGS.md M134) */
                  "ND-100 64B A 41102B: an empty text, back with A D T X as loaded (MPAL)");
        }

        /* 64B A 2102B from an ND-100 program: the ND-500 monitor's report of a second DEFINE-STANDARD-DOMAIN of a
         * name already defined (lane 2 boot 138, row DOCQ2B, SINTRAN III VSX/500 L: 60B gave 2102B, then 64B
         * at P=176516 with A=2102B printed CR LF, the text, CR LF through 2B, back at P+1 with A D T X as loaded) */
        {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 02102; c.d = 024; c.t = 3; c.x = 01413;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 064;
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            mon_file_table_set_console(NULL);
            check(r == MON_SUCCESS && !ctx.halt_requested &&
                      strcmp(out_text, "\r\nND-500(0) error:      Name already used\r\n") == 0 && c.a == 02102 &&
                      c.t == 3 && c.x == 01413,   /* D: boot 138 gave 24B, as loaded; ndmonlib gives the code (BUGS.md M134) */
                  "ND-100 64B A 2102B: ND-500(0) error: Name already used (boot 138)");
        }

        /* 65B from an ND-500 program (nd-lang probes G65A to G65F on lane 2) */
        {
            static const struct { uint32_t no; const char *out; const char *what; } g[] = {
                {056, "\r\nNO SUCH FILE NAME\r\n", "ND-500 65B 56B: the text, then the program ends (G65A)"},
                {0, "\r\n\r\n", "ND-500 65B 0: an empty text, then the program ends (G65B)"},
                {0177777, "\r\n\r\n", "ND-500 65B 177777B: an empty text, then the program ends (G65C)"},
                {1, "\r\n\"      1\" ERROR CODE OUTSIDE RANGE\r\n", "ND-500 65B 1: the number and the words (G65D)"},
                {07644, "\r\nND-500(0) trap:       Protect violation\r\n", "ND-500 65B 7644B: the trap's text (G65E)"},
            };
            MonContext x;
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                init_ctx(&x);
                mock_write_word(NULL, 0x300, g[k].no);
                x.arg_count = 1; x.arg_addresses[0] = 0x300; x.mon_number = 065;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_dispatch(&x);
                mon_file_table_set_console(NULL);
                check(r == MON_SUCCESS && x.program_ended && x.halt_requested && strcmp(out_text, g[k].out) == 0,
                      g[k].what);
            }
            init_ctx(&x);
            mock_write_word(NULL, 0x300, 0xFFFFFFFFu);
            x.arg_count = 1; x.arg_addresses[0] = 0x300; x.mon_number = 065;
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            const MonResult r1 = mon_dispatch(&x);
            mon_file_table_set_console(NULL);
            check(r1 == MON_ERROR && x.error_flag && x.error_code == 0174 && !x.halt_requested && out_text[0] == '\0',
                  "ND-500 65B -1: 174B, nothing printed, the program goes on (G65F)");
            init_ctx(&x);
            mock_write_word(NULL, 0x300, 01101);
            x.arg_count = 1; x.arg_addresses[0] = 0x300; x.mon_number = 065;
            check(mon_dispatch(&x) == MON_ERROR && x.halt_requested && !x.program_ended,
                  "ND-500 65B 1101B: SINTRAN III stopped MONRG there (OUTSIDE SEGMENT BOUNDS), not built, stops by name");
        }

        /* 64B from an ND-100 program for codes above 377B (nd-lang probes MONRF, MONRG on lane 2):
         * CR LF, the text, CR LF, back at P+1; 1101B was not measured (SINTRAN stopped the probe) */
        {
            static const struct { uint16_t a; const char *out; int stops; const char *what; } g[] = {
                {0400, "\r\n\r\n", 0, "ND-100 64B A 400B: an empty text (MONRG)"},
                {07605, "\r\nND-500(0) trap:       Zero\r\n", 0, "ND-100 64B A 7605B: the trap text (MONRF)"},
                {0101400, "\r\nOctobus error:        Unknown\r\n", 0, "ND-100 64B A 101400B: the Octobus text (MONRF)"},
                {01101, "", 1, "ND-100 64B A 1101B: not measured, stops by name"},
            };
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = g[k].a; c.d = 2; c.t = 3; c.x = 4;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 064;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                if (g[k].stops) check(r == MON_ERROR && ctx.halt_requested && out_text[0] == '\0', g[k].what);
                else check(r == MON_SUCCESS && !ctx.halt_requested && strcmp(out_text, g[k].out) == 0, g[k].what);
            }
        }

        /* 32B from an ND-100 program (nd-lang probe MONQM on lane 2): X the text, A D T loaded
         * 1 2 3; the bytes up to the first 047B written, back at P+1 with A D T as loaded and X
         * at the word after the one with the 047B (MONQM run again 2026-12-01: X 112B for ABC' at
         * 110B ... 126B for AB 240B 247B C ' at 123B; the first run's note "X as loaded" was wrong) */
        {
            static const struct { const char *text; const char *out; uint16_t words; const char *what; } g[] = {
                {"ABC'", "ABC", 2, "ND-100 32B ABC': ABC, X + 2 (MONQM 1)"},
                {"A\r\n'", "A\r\n", 2, "ND-100 32B A CR LF ': the CR LF written, X + 2 (MONQM 2)"},
                {"ab'", "ab", 2, "ND-100 32B ab': lower case kept, X + 2 (MONQM 3)"},
                {"'", "", 1, "ND-100 32B ' alone: nothing written, X + 1 (MONQM 4)"},
                {"AB\240\247C'", "AB 'C", 3, "ND-100 32B 247B is not an end: AB 'C, X + 3 (MONQM 7)"},
            };
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                memset(m50_mem, 0, sizeof m50_mem);
                m50_text(0300, g[k].text);
                c.a = 1; c.d = 2; c.t = 3; c.x = 0300;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 032;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 1 && c.d == 2 &&
                          c.t == 3 && c.x == 0300 + g[k].words && strcmp(out_text, g[k].out) == 0, g[k].what);
            }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            memset(m50_mem, 0, sizeof m50_mem);
            for (uint16_t w = 0; w < 0400u; w++) m50_mem[0300 + w] = 0040501u;   /* "AA", no apostrophe */
            c.x = 0300; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 032;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 32B with no 047B in 512 bytes: not measured, stops by name");
        }

        /* 104B from an ND-100 program (nd-lang probes MONQV and MONQW on lane 2): A the address of a
         * list of two addresses; (0,2), (177777B,1) and (100000B,2) back at once at P+1 with A D T X as
         * loaded (a negative count is no wait); (1,0), (1,5) and (1,177777B) end the program:
         * "  ERROR 12 AT     30; ILLEGAL TIME PARAMETER", CR LF, CR LF, CR LF before the "@", with the
         * address after the MON (nd-lang docs/measurements/moncall-104b-units-nd100-2026-12-11.md). */
        {
            static const struct { uint16_t count, unit; int ends; const char* what; } cases[] = {
                {0u, 2u, 0, "ND-100 104B (0,2): P+1, A D T X kept (MONQV 3)"},
                {0177777u, 1u, 0, "ND-100 104B (177777B,1): a negative count, back at once, A D T X kept (MONQW)"},
                {0100000u, 2u, 0, "ND-100 104B (100000B,2): a negative count, back at once, A D T X kept (MONQW)"},
                {1u, 0u, 1, "ND-100 104B (1,0): ERROR 12 ILLEGAL TIME PARAMETER, the program ended (MONQW)"},
                {1u, 5u, 1, "ND-100 104B (1,5): ERROR 12 ILLEGAL TIME PARAMETER, the program ended (MONQW)"},
                {1u, 0177777u, 1, "ND-100 104B (1,177777B): ERROR 12, the program ended (MONQW)"},
            };
            for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                memset(m50_mem, 0, sizeof m50_mem);
                m50_mem[0416] = cases[k].count;
                m50_mem[0417] = cases[k].unit;
                m50_mem[0420] = 0416u; m50_mem[0421] = 0417u;
                c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0104; ctx.return_address = 030u;
                out_len = 0; out_text[0] = '\0';
                mon_file_table_set_console(&capture_console);
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_file_table_set_console(NULL);
                if (!cases[k].ends) {
                    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0420u && c.d == 2u &&
                              c.t == 3u && c.x == 4u,
                          cases[k].what);
                } else {
                    static const char want[] = "\r\n  ERROR 12 AT     30; ILLEGAL TIME PARAMETER\r\n\r\n";
                    check(ctx.halt_requested && ctx.program_ended && strcmp(out_text, want) == 0, cases[k].what);
                }
            }
        }

        /* 267B with the forms VISI-SERVER-A05, WP-PRINT-N09 and others use (nd-lang probe M2TU on lane 2,
         * 2026-12-22): (0,1) back at P+1 with A 0, D T X as loaded, after 1 basic time unit; (1,3) the same
         * after 5670B units (one minute); (77777B,4) not back after 90 s (ESCAPE then gave USER BREAK AT
         * the MON). Unit 3 is a minute as measured; that unit 4 is an hour is the manual's word only (not
         * measured: only "not back after 90 s" was seen). */
        {
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            memset(m50_mem, 0, sizeof m50_mem);
            m50_mem[0416] = 0u;
            m50_mem[0417] = 1u;
            m50_mem[0420] = 0416u;
            m50_mem[0421] = 0417u;
            c.a = 0420u;
            c.d = 2u;
            c.t = 3u;
            c.x = 4u;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0267;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0u &&
                      c.d == 2u && c.t == 3u && c.x == 4u,
                  "ND-100 267B (0,1): P+1, A 0, D T X kept (M2TU 1)");
            check(mon_clock_hold_ms(1, 3) == 60000,
                  "267B (1,3): one minute, 5670B basic units (M2TU 2)");
            /* lane B, nd-lang probe LBTU on lane 2 (from M2TU, 2026-12-22): (5,2) back after 372B basic units, 5 s;
             * (24B,2) after 1750B, 20 s; both P+1, A 0, D T X kept */
            check(mon_clock_hold_ms(5, 2) == 5000, "267B (5,2): five seconds (LBTU)");
            check(mon_clock_hold_ms(024, 2) == 20000, "267B (24B,2): twenty seconds (LBTU)");
            /* nd-lang probe M2T4 on lane 2 (2026-12-22): (1,4) back at P+1, A 0, D T X kept, after a basic time
             * of 2:137440B less 0:000000 = 180000 units of 20 ms, one hour of the machine's own clock */
            check(mon_clock_hold_ms(1, 4) == 3600000,
                  "267B (1,4): one hour, 180000 basic units (M2T4)");
            check(mon_clock_hold_ms(077777, 4) == 077777LL * 3600000LL,
                  "267B (77777B,4): the manual's 32767 hours, far past the 90 s M2TU 3 waited");
        }

        /* 267B from an ND-100 program (nd-lang probe MONTO on lane 2): A the address of a list of
         * two addresses; (0,2) back at P+1 with A 0 (time elapsed) and D T X as loaded, also with
         * No Wait on for the own terminal's input when no 1B has missed before it (MONTO run 1) */
        {
            for (int k = 0; k < 2; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                memset(m50_mem, 0, sizeof m50_mem);
                m50_mem[0416] = 0u;   /* NoTimeUnits */
                m50_mem[0417] = 2u;   /* UnitType */
                m50_mem[0420] = 0416u; m50_mem[0421] = 0417u;
                c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
                mon_set_input_no_wait(1u, k == 1);
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267;
                const MonResult r = mon_nd100_dispatch(&ctx, &c);
                mon_set_input_no_wait(1u, false);
                if (k == 0)
                    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0u && c.d == 2u &&
                              c.t == 3u && c.x == 4u,
                          "ND-100 267B (0,2): P+1, A 0, D T X kept (MONTO 3)");
                else
                    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0u,
                          "ND-100 267B with No Wait on and no 1B before: the time, A 0 (MONTO run 1, 5)");
            }
            /* No Wait on, then a 1B of device 1 that finds no byte: the 267B ends at the first byte
             * typed with A 1 (MONTO run 2, 5); with nothing typed it runs its time, A 0 (MONTO with no
             * input); a further 267B with no new miss, and bytes waiting at the start, stop by name. */
            for (int k = 0; k < 5; k++) {
                mon_clear_console_queue();
                mon_queue_console_input("");
                mon_set_input_no_wait(1u, true);
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                memset(m50_mem, 0, sizeof m50_mem);
                c.t = 1u;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
                (void)mon_nd100_dispatch(&ctx, &c);
                check(mon_session()->tmout_arm == 1u, "ND-100 1B under No Wait with no byte: arms the 267B early end");
                m50_mem[0416] = (k == 1) ? 1u : 764u;   /* (764B,1) as MONTO 5; (1,1) for the time case */
                m50_mem[0417] = 1u;
                m50_mem[0420] = 0416u; m50_mem[0421] = 0417u;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
                if (k == 3) mon_queue_console_input("X");
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1; ctx.instruction_address = 0500;
                MonResult r = mon_nd100_dispatch(&ctx, &c);
                if (k == 3) {
                    check(r == MON_ERROR && ctx.halt_requested, "ND-100 267B armed with a byte already waiting: stops by name (M68)");
                } else if (k == 4) {
                    /* ESCAPE typed during an armed wait ends the program with a user break, as the unarmed wait
                     * does (M2TU, VISI-SERVER-A05): lane 2 boot 269 (new-planc row MHR21, MONTO case 5, (764B,1)
                     * after a 1B miss under No Wait) printed "USER BREAK AT 44B", the word after the MON, and @.
                     * BUGS M68. */
                    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested,
                          "ND-100 267B armed (764B,1), ESCAPE case: waits");
                    mon_queue_console_input("\033");
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1;
                    ctx.instruction_address = 0500; ctx.wait_retry = 1; ctx.wait_result = MON_WAIT_WOKEN;
                    r = mon_nd100_dispatch(&ctx, &c);
                    check(r == MON_ERROR && ctx.halt_requested && ctx.user_break,
                          "ND-100 267B armed: ESCAPE during the wait ends the program with a user break (M68, boot 269)");
                    mon_clear_console_queue();
                } else if (k == 1) {
                    /* (1,1): the first slice; made again after it, the time is up */
                    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested, "ND-100 267B armed: waits in slices");
                    while (ctx.wait_requested) {
                        mon_clock_hold(MON_CLOCK_SLICE_MS);
                        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1;
                        ctx.instruction_address = 0500; ctx.wait_retry = 1;
                        r = mon_nd100_dispatch(&ctx, &c);
                    }
                    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0u && c.d == 2u,
                          "ND-100 267B armed, nothing typed: the time, A 0 (MONTO with no input)");
                    /* A further 267B after that one, with no new 1B miss: it still ends at the first byte typed,
                     * A 1 (nd-lang probe MONZN on lane 2, MON lane low's boot 162: case 1 (2,1) ran its time, A 0;
                     * case 2 (764B,1) came back when X was typed, after 536B units, A 1). */
                    m50_mem[0416] = 764u;
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1; ctx.instruction_address = 0502;
                    r = mon_nd100_dispatch(&ctx, &c);
                    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested,
                          "ND-100 267B after one that ran its time: waits (MONZN 2)");
                    mon_queue_console_input("X");
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1;
                    ctx.instruction_address = 0502; ctx.wait_retry = 1;
                    r = mon_nd100_dispatch(&ctx, &c);
                    check(r == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested && c.skip == 0 &&
                              c.a == 1u && c.d == 2u && c.t == 3u && c.x == 4u,
                          "ND-100 267B after one that ran its time: ends at the typed byte, A 1 (MONZN 2)");
                } else {
                    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested,
                          "ND-100 267B armed (764B,1): not answered yet, waits");
                    mon_queue_console_input("X");   /* typed during the wait */
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1;
                    ctx.instruction_address = 0500; ctx.wait_retry = 1;
                    r = mon_nd100_dispatch(&ctx, &c);
                    check(r == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested && c.skip == 0 &&
                              c.a == 1u && c.d == 2u && c.t == 3u && c.x == 4u,
                          "ND-100 267B armed: ends at the typed byte, A 1, D T X kept (MONTO run 2, 5)");
                    if (k == 2) {
                        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                        c.a = 0420u;
                        mon_clear_console_queue();
                        mon_queue_console_input("");
                        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1; ctx.instruction_address = 0502;
                        r = mon_nd100_dispatch(&ctx, &c);
                        check(r == MON_ERROR && ctx.halt_requested,
                              "ND-100 267B again with no new 1B miss and no byte read: not measured, stops by name (M68)");
                        /* A byte read after that early end, then 267B with bytes waiting: the whole time,
                         * A 0, not ended by the bytes (nd-lang probe MONZB B and C on lane 2) */
                        mon_queue_console_input("X");
                        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                        c.t = 1u;
                        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
                        (void)mon_nd100_dispatch(&ctx, &c);
                        check(c.skip == 1 && c.a == 'X', "ND-100 1B after the early end: the byte");
                        mon_queue_console_input("AB");
                        m50_mem[0416] = 1u;
                        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                        c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
                        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1; ctx.instruction_address = 0504;
                        r = mon_nd100_dispatch(&ctx, &c);
                        int slices = 0;
                        while (r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested) {
                            slices++;
                            mon_clock_hold(MON_CLOCK_SLICE_MS);
                            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0267; ctx.waits_made = 1;
                            ctx.instruction_address = 0504; ctx.wait_retry = 1;
                            r = mon_nd100_dispatch(&ctx, &c);
                        }
                        check(r == MON_SUCCESS && !ctx.halt_requested && slices > 0 && c.skip == 0 && c.a == 0u &&
                                  c.d == 2u && c.t == 3u && c.x == 4u,
                              "ND-100 267B after the early end and a byte read, bytes waiting: the time, A 0 (MONZB B, C)");
                    }
                }
                mon_set_input_no_wait(1u, false);
                mon_session()->tmout_arm = 0u;
                mon_clear_console_queue();
            }
        }

        /* 71B and 72B from an ND-100 program (nd-lang tests/moncall/golden/nd100/M71.out and
         * M72.out, lane 2): T the device; every case back at P+1 with A D T X as loaded */
        {
            static const uint16_t dev[] = {1u, 0u, 0777u, 0100u, 0177777u};
            for (size_t k = 0; k < sizeof dev / sizeof dev[0]; k++) {
                for (int call = 0; call < 2; call++) {
                    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                    c.a = 0123456u; c.d = 0123456u; c.t = dev[k]; c.x = 0123456u;
                    memset(&ctx, 0, sizeof ctx); ctx.mon_number = call == 0 ? 071 : 072;
                    const MonResult r = mon_nd100_dispatch(&ctx, &c);
                    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0123456u &&
                              c.d == 0123456u && c.t == dev[k] && c.x == 0123456u &&
                              mon_get_escape_enabled(1) == (call == 1),
                          call == 0 ? "ND-100 71B: P+1, A D T X kept, escape off (M71 01-05)"
                                    : "ND-100 72B: P+1, A D T X kept, escape on (M72 01-05)");
                }
            }
        }

        /* 263B from an ND-100 program (nd-lang probe MONQK on lane 2): T the device, A the IOFlag,
         * D 7 and X 3 loaded; the skip with T the type and A:D the attributes, or P+1 with the
         * code in A and D T X kept */
        {
            static const struct { uint16_t t, a, skip, ra, rd, rt; const char *what; } g[] = {
                {1, 0, 1, 0, 05, 1, "ND-100 263B T 1 A 0: skip, A 0 D 5B T 1 (MONQK 1)"},
                {1, 1, 1, 0, 045, 1, "ND-100 263B T 1 A 1: skip, A 0 D 45B T 1 (MONQK 2)"},
                {1, 2, 1, 0, 045, 1, "ND-100 263B T 1 A 2: skip, as A 1 (MONQK 5)"},
                {0, 0, 0, 033, 7, 0, "ND-100 263B T 0: 33B in A at P+1, D and T kept (MONQK 3)"},
                {0777, 0, 0, 033, 7, 0777, "ND-100 263B T 777B: 33B in A at P+1, D and T kept (MONQK 4)"},
                {0105, 0, 0, 033, 7, 0105, "ND-100 263B T 105B, no file open on it, A 0: 33B in A at P+1 (M2DN 1)"},
                {0105, 1, 0, 033, 7, 0105, "ND-100 263B T 105B, no file open on it, A 1: 33B in A at P+1 (M2DN 2)"},
                {0150, 0, 0, 033, 7, 0150, "ND-100 263B T 150B, no file open on it: 33B in A at P+1 (M2DN 3)"},
                {0177, 0, 0, 033, 7, 0177, "ND-100 263B T 177B, no file open on it: 33B in A at P+1 (M2DN 4)"},
                /* the lane-2 pack's terminal lines (nd-lang probes M2DT and M2DU): an MTAD line, whose
                 * datafield's word -2 is one of the two MTAD driver addresses (CHMTA 016063B), gives
                 * DevAttr bit 1000B, IOFlag 0 and 1 alike; 44B to 47B and 60B to 62B are not MTAD lines */
                {063, 0, 1, 0, 01005, 1, "ND-100 263B T 63B A 0: skip, D 1005B (M2DT 1)"},
                {063, 1, 1, 0, 01005, 1, "ND-100 263B T 63B A 1: skip, D 1005B (M2DT 2)"},
                {07, 1, 1, 0, 01005, 1, "ND-100 263B T 7 A 1: skip, D 1005B (M2DT 4)"},
                {017, 0, 1, 0, 01005, 1, "ND-100 263B T 17B A 0: skip, D 1005B (M2DU)"},
                {052, 1, 1, 0, 01005, 1, "ND-100 263B T 52B A 1: skip, D 1005B (M2DU)"},
                {077, 0, 1, 0, 01005, 1, "ND-100 263B T 77B A 0: skip, D 1005B (M2DU)"},
                {044, 1, 1, 0, 05, 1, "ND-100 263B T 44B A 1: skip, D 5B (M2DU)"},
                {047, 0, 1, 0, 05, 1, "ND-100 263B T 47B A 0: skip, D 5B (M2DT 9)"},
                {062, 1, 1, 0, 05, 1, "ND-100 263B T 62B A 1: skip, D 5B (M2DT 10)"},
                {01040, 0, 1, 0, 01005, 1, "ND-100 263B T 1040B A 0: skip, D 1005B (M2DU)"},
            };
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.t = g[k].t; c.a = g[k].a; c.d = 7; c.x = 3;
                memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
                mon_nd100_dispatch(&ctx, &c);
                check(!ctx.halt_requested && c.skip == (int)g[k].skip && c.a == g[k].ra && c.d == g[k].rd &&
                          c.t == g[k].rt && c.x == 3, g[k].what);
            }
            /* T 13B A 1 (nd-lang probe M2DT, lane 2, 2026-12-17): P+1, 33B in A, D 7 and T kept, X 3 */
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = 013; c.a = 1; c.d = 7; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
            mon_nd100_dispatch(&ctx, &c);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 033 && c.d == 7 && c.t == 013 && c.x == 3,
                  "ND-100 263B T 13B A 1: 33B in A at P+1, D and T kept (M2DT)");
            /* T 100B, the scratch file open from log in, A 0 and A 1 (nd-lang probe MONQK cases 6 and 7):
             * the skip, A 0 D 0 T 7, X 3 */
            check(mon_ensure_scratch_file() == 0100, "ND-100 263B: the scratch file is open as 100B");
            for (uint16_t io = 0; io < 2u; io++) {
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.t = 0100; c.a = io; c.d = 7; c.x = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
                mon_nd100_dispatch(&ctx, &c);
                check(!ctx.halt_requested && c.skip == 1 && c.a == 0 && c.d == 0 && c.t == 7 && c.x == 3,
                      io == 0 ? "ND-100 263B T 100B A 0: skip, A 0 D 0 T 7 (MONQK 6)"
                              : "ND-100 263B T 100B A 1: skip, A 0 D 0 T 7 (MONQK 7)");
            }
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = 1; c.a = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 263B IOFlag 3: not measured, stops by name");
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = 3; c.a = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                  "ND-100 263B device 3: not measured, stops by name");
            {   /* device 1 from a session whose own terminal is an MTAD line: lane 2 was only asked from
                 * the console (1) and from 47B, neither an MTAD line */
                const uint32_t own = mon_session()->terminal_no;
                mon_session()->terminal_no = 063;
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.t = 1; c.a = 0; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0263;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
                      "ND-100 263B device 1 from MTAD line 63B: not measured, stops by name");
                mon_session()->terminal_no = own;
            }
        }

        /* 221B from an ND-100 program (nd-lang tests/moncall M221 on lane 2): X the name, A D the
         * start address, T the address of the page count; made: the skip; again: 076B in A at P+1 */
        m50_text(03200, "M221N-A'");
        m50_mem[03300] = 0; m50_mem[03301] = 0;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.x = 03200; c.t = 03300; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0221;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1,
              "ND-100 221B M221N-A, 0 0: made, the skip return (M221 01)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.x = 03200; c.t = 03300; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0221;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 076,
              "ND-100 221B the same name again: 076B in A at P+1 (M221 02)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        m50_text(03200, "M221N-B'");
        c.x = 03200; c.t = 03300; c.a = 047; c.d = 0155023; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0221;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1,
              "ND-100 221B A 47B D 155023B, page count 0: made, the skip (MONPW 01)");
        /* lane B QC4, QC5, QC6 and QC8 on lane 2 (2026-12-22, ~/laneB-keep/q221b): with 0 pages the start
         * address is never used: an indexed file, the skip return, A left as loaded */
        {
            static const struct
            {
                const char *name;
                uint16_t a, d;
                const char *what;
            } q[] = {
                {"QC4N'", 047u, 0155022u,
                 "ND-100 221B A 47B D 155022B, 0 pages: made, skip, A 47B kept (QC4)"},
                {"QC5N'", 0u, 1u, "ND-100 221B A 0 D 1, 0 pages: made, skip, A 0 (QC5)"},
                {"QC6N'", 1u, 0u, "ND-100 221B A 1 D 0, 0 pages: made, skip, A 1 kept (QC6)"},
                {"QC8N'", 0177777u, 0177777u,
                 "ND-100 221B A D 177777B, 0 pages: made, skip, A kept (QC8)"},
            };
            for (size_t k = 0; k < sizeof q / sizeof q[0]; k++)
            {
                m50_text(03200, q[k].name);
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.t = 03300;
                c.a = q[k].a;
                c.d = q[k].d;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0221;
                check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == q[k].a &&
                          c.t == 03300 && c.x == 03200 && !ctx.halt_requested,
                      q[k].what);
            }
        }
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        m50_mem[03301] = 1;
        c.x = 03200; c.t = 03300; c.d = 5; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0221;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested && ctx.halt_reason &&
                  strstr(ctx.halt_reason, "needs an ND disc image") != NULL,
              "ND-100 221B with a start page and a page count on a PC folder: refused, an ND disc image is needed (M118)");
        m50_mem[03301] = 0;
        /* 257B from an ND-100 program (nd-lang probe MONQA on lane 2): X the name, A the type */
        m50_text(03200, "M221N-A'"); m50_text(03240, "DATA'"); m50_text(03250, "ZZNOSUCHQ'");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.x = 03250; c.a = 03240; c.t = 1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0257;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 056 && c.t == 1,
              "ND-100 257B no such file: 056B at P+1, T kept (MONQA 01)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.x = 03200; c.a = 03240; c.t = 1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0257;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0255,
              "ND-100 257B a file that is there, not open: 255B FILE NOT OPEN (MONQA 03)");
        {
            const uint16_t f0 = (uint16_t)(nd100_open(&ctx, &c, "M221N-A'", "DATA'", 0) == MON_SUCCESS ? c.a : 0);
            m50_text(03200, "M221N-A'"); m50_text(03240, "DATA'");   /* nd100_open cleared the memory */
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.x = 03200; c.a = 03240; c.t = 1; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0257;
            const MonResult r257 = mon_nd100_dispatch(&ctx, &c);
            check(f0 >= 0100 && r257 == MON_SUCCESS && c.skip == 1 && c.t == f0 && c.a == 1,
                  "ND-100 257B a file open with access 0: the skip, T the file, A 1 (MONQA 02)");
            mon_file_close(f0);
        }
        /* 257B with the type, the own user or a shortened part in the name (nd-lang probe M2QT on lane 2, SYSTEM,
         * 2026-12-22; XIN0001U-A00 asks for UE-ERMSG--C:ERR with A the type ERR): MQT-AB-CD:ERR, MQT--CD:ERR and
         * (SYSTEM)MQT-AB-CD:ERR the skip as the bare name, T the file, A 1 for access 0; MQT-AB-CD:DATA (a type
         * the file has not) 056B; MQT-AB-CD:ERR after 43B 255B. A is the type ERR in every case: the type in the
         * name is the one used. */
        {
            char own[96];
            snprintf(own, sizeof own, "(%s)M221N-A:DATA'", mon_config_get_current_user());
            static const char *const nm[4] = {"M221N-A:DATA'", "M2-A:DATA'", NULL, "M221N-A:ERR'"};
            const uint16_t fq =
                (uint16_t)(nd100_open(&ctx, &c, "M221N-A'", "DATA'", 0) == MON_SUCCESS ? c.a : 0);
            for (int k = 0; k < 5; k++)
            {
                memset(m50_mem, 0, sizeof m50_mem);
                if (k == 4)
                    mon_file_close(fq);
                m50_text(03200, k == 2 ? own : (k == 4 ? nm[0] : nm[k]));
                m50_text(03240, "ERR'");
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.a = 03240;
                c.t = 1;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0257;
                const MonResult rq = mon_nd100_dispatch(&ctx, &c);
                char what[260];
                if (k < 3)
                {
                    snprintf(
                        what, sizeof what,
                        "ND-100 257B %s, type ERR in A, open: the skip, T the file, A 1 (M2QT %d)",
                        k == 2 ? own : nm[k], k == 2 ? 4 : k + 1);
                    check(fq >= 0100 && rq == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                              c.t == fq && c.a == 1,
                          what);
                }
                else
                {
                    snprintf(what, sizeof what, "ND-100 257B %s: %s (M2QT %d)",
                             k == 3 ? nm[3] : nm[0],
                             k == 3 ? "a type the file has not, 056B" : "after 43B, 255B",
                             k == 3 ? 3 : 5);
                    check(rq == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                              c.a == (k == 3 ? 056u : 0255u),
                          what);
                }
                if (ctx.halt_requested)
                    printf("     halt: %s\n", ctx.halt_reason ? ctx.halt_reason : "?");
            }
            m50_text(03200, "M221N-A'");
            m50_text(03240, "DATA'");
        }
        /* A file only user SYSTEM has, not open, asked for by another user with no user named (nd-lang probe M2QU on
         * lane 2, run as LANE2, 2026-12-22: FMAC-1408D and the shortened FMAC-14 with type PROG 255B FILE NOT OPEN,
         * ZZNOFIL 056B): the own directory first, then SYSTEM's, as 50B looks (UE-RUN-C03 asks for UE-ERMSG-SW-D:ERR,
         * the file being (SYSTEM)UE-ERMSG-SW-D00:ERR). */
        {
            char sd[700], sf[760];
            snprintf(sd, sizeof sd, "%s/SYSTEM", root);
            mkdir(sd, 0700);
            snprintf(sf, sizeof sf, "%s/M2QU-ABCDEF.ERR", sd);
            FILE *qf = fopen(sf, "wb");
            if (qf)
            {
                fputs("x", qf);
                fclose(qf);
            }
            static const char *const qn[3] = {"M2QU-ABCDEF'", "M2QU-AB'", "ZZNOFILQ'"};
            static const unsigned qa[3] = {0255u, 0255u, 056u};
            for (int k = 0; k < 3; k++)
            {
                memset(m50_mem, 0, sizeof m50_mem);
                m50_text(03200, qn[k]);
                m50_text(03240, "ERR'");
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.a = 03240;
                c.t = 1;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0257;
                const MonResult rq = mon_nd100_dispatch(&ctx, &c);
                char what[200];
                snprintf(what, sizeof what,
                         "ND-100 257B %s, SYSTEM's file or none, not open: %03oB (M2QU %d)", qn[k],
                         qa[k], k + 1);
                check(rq == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == qa[k], what);
            }
            remove(sf);
            /* A name that shortens two of SYSTEM's files, none open, asked for by another user (nd-lang probe M2QV on
             * lane 2, run as LANE2, 2026-12-23; XIN0001U-A00, user UTILITY, asks for UE-ERMSG--C:ERR, SYSTEM having
             * UE-ERMSG-EN-C09:ERR and UE-ERMSG-SW-C09:ERR): P+1 with 057B AMBIGUOUS FILE NAME, the type in A or in
             * the name alike (M2QV 1 and 3) */
            {
                static const char *const vf[2] = {"M2QV-EN-C09.ERR", "M2QV-SW-C09.ERR"};
                for (int k = 0; k < 2; k++)
                {
                    snprintf(sf, sizeof sf, "%s/%s", sd, vf[k]);
                    FILE *vq = fopen(sf, "wb");
                    if (vq)
                    {
                        fputs("x", vq);
                        fclose(vq);
                    }
                }
                static const char *const vn[2] = {"M2QV--C'", "M2QV--C:ERR'"};
                for (int k = 0; k < 2; k++)
                {
                    memset(m50_mem, 0, sizeof m50_mem);
                    m50_text(03200, vn[k]);
                    m50_text(03240, "ERR'");
                    memset(&c, 0, sizeof c);
                    c.read_word = m50_read;
                    c.write_word = m50_write;
                    c.skip = -1;
                    c.x = 03200;
                    c.a = 03240;
                    c.t = 1;
                    memset(&ctx, 0, sizeof ctx);
                    ctx.mon_number = 0257;
                    const MonResult rv = mon_nd100_dispatch(&ctx, &c);
                    char what[200];
                    snprintf(what, sizeof what,
                             "ND-100 257B %s, two of SYSTEM's files, none open: 057B (M2QV %d)",
                             vn[k], k == 0 ? 1 : 3);
                    check(rv == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 057u,
                          what);
                }
                for (int k = 0; k < 2; k++)
                {
                    snprintf(sf, sizeof sf, "%s/%s", sd, vf[k]);
                    remove(sf);
                }
            }
            m50_text(03200, "M221N-A'");
            m50_text(03240, "DATA'");
        }
        /* 257B on the same file open with access 0 to 5 (nd-lang probe M2QAC on lane 2, SYSTEM, 2026-12-22;
         * DS-SUPPORT-D04 opens with access 3): the skip, T the file, the code 1 0 2 0 2 1 in A, and D 0
         * (D was loaded with 125252B before the call; rerun 2026-12-23 with D stored alone - the first run
         * stored STD then STT, so its D column was A). Access 6 and 7 did not open there (112B and
         * 114B: the file was not contiguous), so 257B on them was not measured. */
        {
            static const uint16_t code[6] = {1u, 0u, 2u, 0u, 2u, 1u};
            for (uint16_t k = 0u; k < 6u; k++) {
                const uint16_t fk = (uint16_t)(nd100_open(&ctx, &c, "M221N-A'", "DATA'", k) == MON_SUCCESS ? c.a : 0);
                m50_text(03200, "M221N-A'"); m50_text(03240, "DATA'");
                memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
                c.x = 03200; c.a = 03240; c.t = 1; c.d = 0125252; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0257;
                const MonResult rk = mon_nd100_dispatch(&ctx, &c);
                char what[120];
                snprintf(what, sizeof what,
                         "ND-100 257B a file open with access %u: the skip, T the file, A %u, D 0 "
                         "(M2QAC)",
                         (unsigned)k, (unsigned)code[k]);
                check(fk >= 0100 && rk == MON_SUCCESS && c.skip == 1 && c.t == fk &&
                          c.a == code[k] && c.d == 0u,
                      what);
                if (fk >= 0100) mon_file_close(fk);
            }
        }
        /* 50B after MON 33B: the name and the type are read through the alternative page table (nd-lang
         * probe M2SGR case 2 on lane 2, 2026-12-22: only M2SR-B:DATA existed; 'M2SR-B'' and 'DATA''
         * written behind page table 2 only, 'M2SR-A'' in the program's own page at the same address: the
         * skip, file 101B). Here the list hook's memory holds M221N-A:DATA, read_word's memory a name no
         * file has. */
        {
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            memset(m50_mem, 0, sizeof m50_mem);
            memset(m50_alt, 0, sizeof m50_alt);
            m50_text(0100, "ZZNOSUCHQ'");
            m50_text(0200, "DATA'");
            {
                static const char nm[] = "M221N-A'", ty[] = "DATA'";
                for (size_t i = 0; i < sizeof nm - 1u; i += 2)
                    m50_alt[0100 + i / 2] =
                        (uint16_t)(((uint8_t)nm[i] << 8) |
                                   (i + 1 < sizeof nm - 1u ? (uint8_t)nm[i + 1] : 0u));
                for (size_t i = 0; i < sizeof ty - 1u; i += 2)
                    m50_alt[0200 + i / 2] =
                        (uint16_t)(((uint8_t)ty[i] << 8) |
                                   (i + 1 < sizeof ty - 1u ? (uint8_t)ty[i + 1] : 0u));
            }
            c.read_list_word = m50_alt_read;
            c.x = 0100;
            c.a = 0200;
            c.t = 1;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 050;
            const MonResult ra = mon_nd100_dispatch(&ctx, &c);
            check(ra == MON_SUCCESS && c.a >= 0100,
                  "ND-100 50B: the name and the type are read through read_list_word (M2SGR 2)");
            if (ra == MON_SUCCESS)
                mon_file_close(c.a);
        }
        /* 257B with a SHORTENED name, X the name, A the type (nd-lang probe M2QAB on lane 2, SYSTEM, 2026-12-22;
         * NOTIS-DRAW-B asks for UE-ERMSG-EN-C:ERR, the file being UE-ERMSG-EN-C09:ERR): the short name answers as
         * the full one. MQAB-ABCDEF:ERR not open: MQAB-ABC and MQAB-ABCDEF 255B at P+1 (cases 01, 02, 05); opened
         * by 50B as MQAB-ABC with access 0: both the skip, T the file, A 1 (cases 03, 04). */
        {
            char hq[256];
            FILE *fq = mon_translate_path("MQAB-ABCDEF", "ERR", hq, sizeof hq) == 0
                           ? fopen(hq, "wb")
                           : NULL;
            check(fq != NULL, "M2QAB: MQAB-ABCDEF:ERR made");
            if (fq)
                fclose(fq);
            static const char *const qn[2] = {"MQAB-ABC'", "MQAB-ABCDEF'"};
            for (int q = 0; q < 2; q++)
            {
                m50_text(03200, qn[q]);
                m50_text(03240, "ERR'");
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.a = 03240;
                c.t = 1;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0257;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0255 &&
                          !ctx.halt_requested,
                      q ? "M2QAB 02: 257B MQAB-ABCDEF:ERR not open: 255B"
                        : "M2QAB 01: 257B the short MQAB-ABC:ERR not open: 255B");
            }
            const uint16_t fq0 =
                (uint16_t)(nd100_open(&ctx, &c, "MQAB-ABC'", "ERR'", 0) == MON_SUCCESS ? c.a : 0);
            check(fq0 >= 0100, "M2QAB: 50B MQAB-ABC:ERR access 0 opened the file");
            for (int q = 0; q < 2; q++)
            {
                m50_text(03200, qn[q]);
                m50_text(03240, "ERR'");
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.a = 03240;
                c.t = 1;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0257;
                const MonResult rq = mon_nd100_dispatch(&ctx, &c);
                check(rq == MON_SUCCESS && c.skip == 1 && c.t == fq0 && c.a == 1,
                      q ? "M2QAB 04: 257B MQAB-ABCDEF:ERR open: the skip, T the file, A 1"
                        : "M2QAB 03: 257B the short MQAB-ABC:ERR open: the skip, T the file, A 1");
            }
            if (fq0 >= 0100)
                mon_file_close(fq0);
            m50_text(03200, qn[0]);
            m50_text(03240, "ERR'");
            memset(&c, 0, sizeof c);
            c.read_word = m50_read;
            c.write_word = m50_write;
            c.skip = -1;
            c.x = 03200;
            c.a = 03240;
            c.t = 1;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0257;
            check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0255,
                  "M2QAB 05: 257B the short MQAB-ABC:ERR after 43B closed it: 255B");
            if (fq)
                unlink(hq);
        }
        /* 257B with a short name that fits TWO files of the user (nd-lang probe M2QAD on lane 2, SYSTEM,
         * 2026-12-23; XIN0001U-A00 asks for UE-ERMSG--C:ERR, SYSTEM having UE-ERMSG-EN-C09 and -SW-C09:ERR):
         * MQAD--C with MQAD-EN-C1:ERR and MQAD-SW-C1:ERR P+1, A and D 057B AMBIGUOUS FILE NAME, both closed
         * (case 01) and with MQAD-EN-C1 open (case 03); MQAD-EN-C, which fits one, 255B (case 02). */
        {
            char he[256], hs[256];
            FILE *fe = mon_translate_path("MQAD-EN-C1", "ERR", he, sizeof he) == 0 ? fopen(he, "wb")
                                                                                   : NULL;
            FILE *fs = mon_translate_path("MQAD-SW-C1", "ERR", hs, sizeof hs) == 0 ? fopen(hs, "wb")
                                                                                   : NULL;
            check(fe != NULL && fs != NULL, "M2QAD: MQAD-EN-C1:ERR and MQAD-SW-C1:ERR made");
            if (fe)
                fclose(fe);
            if (fs)
                fclose(fs);
            static const char *const dn[3] = {"MQAD--C'", "MQAD-EN-C'", "MQAD--C'"};
            static const uint16_t dw[3] = {057, 0255, 057};
            /* D after the call, D loaded 125252B before it (M2QAD rerun 2026-12-23 with D stored alone; the first
             * run stored STD then STT, so its D column was A) */
            static const uint16_t dd[3] = {0125252, 0, 0125252};
            static const char *const dm[3] = {
                "M2QAD 01: 257B MQAD--C:ERR, two files it fits, none open: 057B in A, D kept",
                "M2QAD 02: 257B MQAD-EN-C:ERR, one file it fits, not open: 255B in A, D 0",
                "M2QAD 03: 257B MQAD--C:ERR, two files it fits, one open: 057B in A, D kept"};
            uint16_t fd0 = 0;
            for (int q = 0; q < 3; q++)
            {
                if (q == 2)
                    fd0 = (uint16_t)(nd100_open(&ctx, &c, "MQAD-EN-C1'", "ERR'", 0) == MON_SUCCESS
                                         ? c.a
                                         : 0);
                m50_text(03200, dn[q]);
                m50_text(03240, "ERR'");
                memset(&c, 0, sizeof c);
                c.read_word = m50_read;
                c.write_word = m50_write;
                c.skip = -1;
                c.x = 03200;
                c.a = 03240;
                c.t = 1;
                c.d = 0125252;
                memset(&ctx, 0, sizeof ctx);
                ctx.mon_number = 0257;
                check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == dw[q] &&
                          c.d == dd[q] && !ctx.halt_requested,
                      dm[q]);
            }
            check(fd0 >= 0100, "M2QAD: 50B MQAD-EN-C1:ERR access 0 opened the file");
            if (fd0 >= 0100)
                mon_file_close(fd0);
            if (fe)
                unlink(he);
            if (fs)
                unlink(hs);
        }
        {
            char hp[256];
            if (mon_translate_path("M221N-A", "DATA", hp, sizeof hp) == 0) unlink(hp);
            if (mon_translate_path("M221N-B", "DATA", hp, sizeof hp) == 0) unlink(hp);
        }
    }

    /* 2B to the numbers 200B to 3777B from an ND-100 program (nd-lang probes MONUE to MONUL on lane 2,
     * docs/measurements/moncall-2b-devices-200b-3777b-2026-12-11.md): 5 for the devices of the
     * lane-2 system, 123B for the rest up to 3400B; 1206B took the byte and 3401B ended the program
     * with ERROR 14, both stop by name, as does 3402B and above (not measured). BUGS.md M10. */
    {
        static const struct { uint16_t dev; int want; } dv[] = {
            {0200, 05}, {0235, 05}, {0236, 0123}, {0275, 0123}, {0276, 05}, {0500, 05}, {0501, 0123},
            {0543, 05}, {01005, 05}, {01006, 0123}, {01236, 05}, {01250, 0123}, {01261, 05},
            {01540, 05}, {01560, 05}, {02000, 0123}, {03311, 05}, {03312, 0123}, {03400, 0123},
            {01206, -1}, {03401, -1}, {03500, -1},
        };
        int ok = 1;
        char bad[200] = "";
        for (size_t i = 0; i < sizeof dv / sizeof dv[0]; i++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = dv[i].dev; c.a = 0102; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 02;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            const int good = dv[i].want < 0 ? (ctx.halt_requested != 0)
                                            : (r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == dv[i].want);
            if (!good && ok) snprintf(bad, sizeof bad, " (first wrong: %oB, A %o)", (unsigned)dv[i].dev, (unsigned)c.a);
            ok = ok && good;
        }
        char msg[300];
        snprintf(msg, sizeof msg, "ND-100 2B to 200B-3777B: 5, 123B or a stop by name as lane 2 (MONUE-MONUL)%s", bad);
        check(ok, msg);
    }

    /* 74B and 75B from an ND-100 program (nd-lang probe MONPS on lane 2): T the file, the pointer
     * a double word in A (high) and D (low), the skip return; a file not open 132B at P+1 */
    {
        const uint16_t fw = (uint16_t)(nd100_open(&ctx, &c, "\"MPS-A\"'", "DATA'", 0) == MON_SUCCESS ? c.a : 0);
        for (uint16_t ch = 0101; ch <= 0105; ch++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = fw; c.a = ch; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 02;
            (void)mon_nd100_dispatch(&ctx, &c);
        }
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fw; c.a = 07777; c.d = 07777; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 075;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 5 && c.t == fw,
              "ND-100 75B after 5 bytes written: skip, 0 5 (MONPS 07)");
        mon_file_close(fw);
        const uint16_t fr = (uint16_t)(nd100_open(&ctx, &c, "MPS-A'", "DATA'", 1) == MON_SUCCESS ? c.a : 0);
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 075;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 0,
              "ND-100 75B opened again with access 1: 0 0 (MONPS 10)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; c.a = 0; c.d = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 074;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 3 && c.t == fr,
              "ND-100 74B to 0 3: skip, A D T as loaded (MONPS 11 form)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0104, "ND-100 1B then gives byte 3, D");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 075;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.a == 0 && c.d == 4,
              "ND-100 75B after that read: 0 4 (MONPS 13: one more than the byte read)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = fr; c.a = 0; c.d = 040; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 074;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 74B past the end of the file's bytes: stops by name (the disc space is not known)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0121; c.d = 07777; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 075;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0132 && c.d == 07777,
              "ND-100 75B on 121B, not open: P+1, 132B, D as loaded (MONPS 05)");
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.t = 0121; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 074;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.a == 0132, "ND-100 74B on 121B: 132B (MONPS 06)");
        mon_file_close(fr);
    }
    mon_file_table_reset();
}

static void write_user_list(const char* text);
/* 117B random reads of a contiguous file made by 221B with 62B pages and never written (MON lane high probe M117R
 * on lane 2, boot 9b, 2026-12-25; NOTIS-IR's REGISTRERA-DOKUMENT reads block 2 of its IR-SDB-TX made so). Block
 * size 2000B words (one page), count 2000B words, the buffer filled with 052525B first: blocks 0, 2 and 61B gave
 * P+1 with A 0 and the words 0; block 62B, the page after the file's last, gave A 022B with the buffer untouched. */
static void test_117B_contiguous_never_written(void) {
    MonContext ctx;
    MonNd100 c;
    printf("== 117B on a contiguous file never written (M117R) ==\n");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 1000, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    check(call_m23_221(&ctx, "ZQRP", 0u, 062u) == MON_SUCCESS && size_of("ZQRP.DATA") == 0,
          "221B ZQRP, 0, 62B pages: made, 0 bytes (M117R 01)");
    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "ZQRP", "DATA") == MON_SUCCESS, "50B access 2 (M117R 02)");
    const uint32_t fn = mock_read_word(NULL, 0x100);
    OpenFileEntry* e = mon_file_table_get((int)fn);
    check(e != NULL, "the file is open");
    if (!e) return;   /* the check above has failed */
    e->block_size = 2048u;   /* 76B 2000B words, one page (M117R 03) */
    static const uint32_t blocks[4] = {0u, 2u, 061u, 062u};
    for (int i = 0; i < 4; i++) {
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write;
        for (uint32_t w = 0; w < 02000u; w++) m50_mem[04000u + w] = 052525u;
        MonArgs_117B a;
        memset(&a, 0, sizeof a);
        memset(&ctx, 0, sizeof ctx);
        a.FileNo = fn; a.WaitFlag = 0u; a.BlockNo = blocks[i]; a.Count = 2048u;
        a.Buff.c = &c; a.Buff.addr = 04000u;
        const MonResult r = mon_work_117B_ReadFromFile(&ctx, &a);
        int all = 1;
        for (uint32_t w = 0; w < 02000u; w++)
            if (m50_mem[04000u + w] != (i < 3 ? 0u : 052525u)) all = 0;
        if (i < 3)
            check(r == MON_SUCCESS && !ctx.halt_requested && all,
                  "117B inside the 62B pages: A 0, every word 0 (M117R 04-06)");
        else
            check(r == MON_ERROR && ctx.error_code == MON_ERR_NO_SUCH_PAGE && all,
                  "117B block 62B, after the last page: 022B, the buffer untouched (M117R 07)");
    }
    (void)mon_file_close((int)fn);
    {
        char p[1024];   /* the user list was this test's own, as test_m23_50B_221B_as_sintran's */
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
}

static void test_m23_50B_221B_as_sintran(void) {
    MonContext ctx;
    uint32_t fa, fb;
    printf("== M23: 50B OpenFile, 221B CreateFile as SINTRAN III ==\n");
    /* the 4-page file is charged to its owner (test_221B_pages_as_sintran) */
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 1000, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");

    check(call_m23_221(&ctx, "M23-A", 0u, 0u) == MON_SUCCESS && size_of("M23-A.DATA") == 0,
          "221B 'M23-A', 0, 0: made M23-A:DATA, the default type (M221 01)");
    check(call_m23_221(&ctx, "M23-A", 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_FILE_ALREADY_EXISTS,
          "221B the same name again: 076B (M221 02)");
    check(call_m23_221(&ctx, "M23-B", 0u, 4u) == MON_SUCCESS && size_of("M23-B.DATA") == 0,
          "221B 4 contiguous pages: the file holds 0 bytes (M221 03)");
    /* nd-lang tests/oracle/filelib H02 and M02 (PLANC-500 G on lane 2, golden H02.out): 221B (name, 0, 1), then at
     * once OPEN(f,'D',...), access code 10B: the open succeeds. A page count with start address 0 makes a contiguous
     * file (manual 221B NoOfPages; CREATE-FILE with pages gave a contiguous file on lane 2, nd-lang
     * docs/measurements/sintran-commands-2026-12-02.md), and code 10B on a contiguous file needs R and W only. */
    check(call_m23_221(&ctx, "H02DATA", 0u, 1u) == MON_SUCCESS &&
              call_open(&ctx, 0, 8, "H02DATA", "DATA") == MON_SUCCESS && !ctx.halt_requested,
          "221B 1 page, then 50B access 10B: opened (H02, M02)");
    (void)mon_file_close((int)mock_read_word(NULL, 0x100));
    check(call_m23_221(&ctx, "M23-C:SYMB", 0u, 0u) == MON_SUCCESS && size_of("M23-C.SYMB") == 0,
          "221B a type in the name: M23-C:SYMB (M221 04)");
    check(call_m23_221(&ctx, "\"M23-F\"", 0u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_CHARACTER &&
              size_of("M23-F.DATA") == -1,
          "221B a name in quotes: 021B, nothing made (M221 07)");
    /* A start page with a page count places the file at that page of the pack (nd-lang probe MONRJ on lane 2):
     * a PC folder has no page map, so the call is refused by name and nothing is made (BUGS.md M118). */
    check(call_m23_221(&ctx, "M23-S", 5u, 1u) == MON_ERROR && ctx.halt_requested && ctx.halt_reason &&
              strstr(ctx.halt_reason, "needs an ND disc image") != NULL && size_of("M23-S.DATA") == -1,
          "221B start page 5, 1 page on a PC folder: refused, an ND disc image is needed, nothing made (M118)");

    /* 50B: a file open for write is not opened again (M50 02 and 08) */
    check(call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"M23-D\"", "DATA") == MON_SUCCESS, "50B new file, access 0");
    fa = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "M23-D", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_OPEN_FOR_WRITE_BY_YOU,
          "50B the same file, access 1, while open for write: 116B (M50 02)");
    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "\"M23-E\"", "SYMB") == MON_SUCCESS, "50B new file, access 2");
    fb = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_RAND_READ, "M23-E:SYMB", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_OPEN_FOR_WRITE_BY_YOU,
          "50B the same file by name and type, access 3, while open for read or write: 116B (M50 08)");
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "M23-E", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "50B the name without its type, default type DATA: 056B (M50 09)");
    check(call_open(&ctx, 0, 0xFFFFFFFFu, "M23-E:SYMB", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_ACCESS_CODE,
          "50B access code -1 on a file open for write: 104B, the code before the open check (M50 07)");
    check(call_open(&ctx, 0, 11u, "M23-NONE", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "50B access code 11 on a file that does not exist: 056B (M50 11)");
    check(call_open(&ctx, 0, 0xFFFFFFFFu, "M23-NONE", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_ACCESS_CODE,
          "50B access code -1 on a file that does not exist: 104B before the name (tutorial T1902)");
    check(call_open(&ctx, 0, 0xFFFFFFFFu, "\"M23-G\"", "DATA") == MON_ERROR && size_of("M23-G.DATA") == -1,
          "50B access code -1 on a new name in quotes makes no file");
    check(call_open(&ctx, 0, 10u, "M23-E:SYMB", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_OPEN,
          "50B access code 10 on a file open for write: 105B, not 116B (M50 06)");
    check(call_open(&ctx, 0, 11u, "M23-E:SYMB", "DATA") == MON_ERROR && ctx.halt_requested,
          "50B access code 11 on a file open for write: not measured, stops by name");
    check(call_open(&ctx, 0, 11u, "\"M23-I\"", "DATA") == MON_SUCCESS && size_of("M23-I.DATA") == 0,
          "50B access code 11 on a new name in quotes: the file is made (probe G50V case 16)");
    check(call_open(&ctx, 0, 10u, "\"M23-H\"", "DATA") == MON_SUCCESS && size_of("M23-H.DATA") == 0,
          "50B access code 10 on a new name in quotes: the file is made (M50 10)");
    {
        uint32_t fh = mock_read_word(NULL, 0x100);
        OpenFileEntry* eh = mon_file_table_get((int)fh);
        check(eh != NULL && eh->access_mode == 10u, "50B access code 10: the entry keeps code 10");
        mon_file_close((int)fh);
    }
    check(call_open(&ctx, 0, 11u, "M23-A", "DATA") == MON_SUCCESS,
          "50B access code 11 on a file that is there: opened (nd-lang filelib/H02 READ)");
    mon_file_close((int)mock_read_word(NULL, 0x100));
    check(call_open(&ctx, 0, 10u, "M23-A", "DATA") == MON_SUCCESS,
          "50B access code 10 on a file that is there: opened (nd-lang filelib/H02 WRITE)");
    mon_file_close((int)mock_read_word(NULL, 0x100));
    check(call_open(&ctx, 0, 0x100u, "M23-E:SYMB", "DATA") == MON_ERROR && ctx.halt_requested,
          "50B access code 400B: not measured, stops by name (no wrap round to 0)");
    mon_file_close((int)fa);
    mon_file_close((int)fb);
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "M23-D", "DATA") == MON_SUCCESS,
          "50B after the close the file opens again");
    mon_file_close((int)mock_read_word(NULL, 0x100));
    {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
}

/* 50B on a file the program already has open, as SINTRAN III VSX/500 L gave it to the
 * PLANC-500 probe G5DA on lane 2 (nd-lang docs/measurements/moncall-50b-open-twice-2026-12-01.md);
 * all files closed before each pair. */
static void test_open_twice_50B_as_sintran(void) {
    MonContext ctx;
    uint32_t f1, f2;
    printf("== 50B OpenFile on a file already open (probe G5DA) ==\n");
    check(call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"G5-A\"", "DATA") == MON_SUCCESS, "50B new file G5-A, access 0");
    mon_file_close((int)mock_read_word(NULL, 0x100));

    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "G5-A", "DATA") == MON_SUCCESS, "50B access 2 (G5DA 11)");
    f1 = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "G5-A", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_OPEN,
          "50B access 2, then 2 again: 105B (G5DA 12)");
    mon_file_close((int)f1);

    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "G5-A", "DATA") == MON_SUCCESS, "50B access 1 (G5DA 21)");
    f1 = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "G5-A", "DATA") == MON_SUCCESS, "50B access 1, then 1 again: opened (G5DA 22)");
    f2 = mock_read_word(NULL, 0x100);
    check(f2 != f1, "50B access 1 twice: two file numbers (G5DA 21, 22)");
    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "G5-A", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_OPEN,
          "50B access 1, then 2: 105B (G5DA 32)");
    check(call_open(&ctx, 0, ACCESS_RAND_READ, "G5-A", "DATA") == MON_SUCCESS,
          "50B access 1, then 3: opened (probe MONLO, sessions-2026-12-02 section 6)");
    mon_file_close((int)mock_read_word(NULL, 0x100));
    mon_file_close((int)f1);
    mon_file_close((int)f2);

    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "G5-A", "DATA") == MON_SUCCESS, "50B access 2 (G5DA 41)");
    f1 = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "G5-A", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_OPEN_FOR_WRITE_BY_YOU,
          "50B access 2, then 1: 116B (G5DA 42)");
    mon_file_close((int)f1);

    check(call_open(&ctx, 0, ACCESS_SEQ_WRITE, "G5-A", "DATA") == MON_SUCCESS, "50B access 0 (G5DA 51)");
    f1 = mock_read_word(NULL, 0x100);
    check(call_open(&ctx, 0, ACCESS_SEQ_WRITE, "G5-A", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_OPEN,
          "50B access 0, then 0 again: 105B (G5DA 52)");
    check(call_open(&ctx, 0, ACCESS_RAND_RDWR, "G5-A", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_OPEN,
          "50B access 0, then 2: 105B (probe MONLO, sessions-2026-12-02 section 6)");
    mon_file_close((int)f1);
}

/* 43B CloseFile -1 leaves the scratch file open: after it SINTRAN III gave the next open 101B,
 * as before it (probe G5DA on lane 2). */
static void test_close_all_keeps_scratch_43B(void) {
    MonContext ctx;
    int sf;
    uint32_t fo;
    printf("== 43B CloseFile -1 and the scratch file (probe G5DA) ==\n");
    mon_file_table_reset();
    sf = mon_open_scratch_file("(SCRATCH)SCRATCH43", "DATA");
    check(sf >= 0, "a scratch file is open");
    check(call_open(&ctx, 0, ACCESS_SEQ_WRITE, "\"G43-A\"", "DATA") == MON_SUCCESS, "50B new file G43-A");
    fo = mock_read_word(NULL, 0x100);
    init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0xFFFFFFFFu);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x100;
    ctx.mon_number = 35;   /* 43B */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "43B -1: normal return");
    check(mon_file_table_get(sf) != NULL && mon_file_table_get(sf)->in_use, "43B -1: the scratch file is still open");
    check(mon_file_table_get((int)fo) != NULL && !mon_file_table_get((int)fo)->in_use, "43B -1: the other file is closed");
    check(call_open(&ctx, 0, ACCESS_SEQ_READ, "G43-A", "DATA") == MON_SUCCESS &&
              mock_read_word(NULL, 0x100) == fo,
          "50B after 43B -1: the same number again, not the scratch file's (G5DA 11)");
    mon_file_table_reset();
}

/* 104B SuspendProgram as SINTRAN III VSX/500 L gave it to probe G104 on lane 2
 * (nd-lang docs/measurements/moncall-104b-2026-12-01.md). */
static MonResult call_hold(MonContext* ctx, int32_t count, int32_t unit) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x100, (uint32_t)count);
    mock_write_word(NULL, 0x104, (uint32_t)unit);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x100;
    ctx->arg_addresses[1] = 0x104;
    ctx->mon_number = 68;   /* 104B octal = 68 decimal */
    return mon_dispatch(ctx);
}

static void test_hold_104B_as_sintran(void) {
    MonContext ctx;
    struct timespec t0, t1;
    long ms;
    printf("== 104B SuspendProgram (probe G104) ==\n");
    clock_gettime(CLOCK_MONOTONIC, &t0);
    check(call_hold(&ctx, 5, 1) == MON_SUCCESS && !ctx.halt_requested, "104B 5 basic time units: normal return");
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    check(ms >= 100, "104B 5 basic time units: the program waited 100 ms or more (50 units a second, G104 case 2)");
    check(call_hold(&ctx, 0, 2) == MON_SUCCESS && !ctx.halt_requested, "104B 0 seconds: normal return at once (G104 case 3)");
    check(call_hold(&ctx, 1, 0) == MON_ERROR && ctx.halt_requested,
          "104B unit type 0: SINTRAN III ended the program (ILLEGAL TIME PARAMETER, G104 case 4); stops by name");
    check(call_hold(&ctx, 1, 5) == MON_ERROR && ctx.halt_requested, "104B unit type 5: not measured, stops by name");
    check(call_hold(&ctx, -1, 2) == MON_ERROR && ctx.halt_requested, "104B a negative count: not measured, stops by name");
}

/* The restart flag set from another thread 100 ms into a wait, and the waits woken, as mon_xmsg does when a message
 * reaches a port the background program armed with XFWAK. */
static void* set_restart_later(void* arg) {
    const struct timespec d = {0, 100000000L};
    (void)nanosleep(&d, NULL);
    __atomic_store_n((uint8_t*)arg, (uint8_t)1u, __ATOMIC_RELEASE);
    mon_wait_wake();
    return NULL;
}

/* 104B of a background program under a run library, a message to its armed port during the wait: lane 2 probes XWTB
 * with XWTS and XWTM with XWRP (nd-lang docs/measurements/bg-hold-letter-lane2-2026-12-19.md,
 * bg-hold-answer-lane2-2026-12-19.md): the HOLD of 30 s ended at once, back at P+1. */
static void test_hold_104B_restart_flag(void) {
    static volatile int stop;
    MonContext ctx;
    MonWaitState st;
    struct timespec t0, t1;
    printf("== 104B of a background program: a message to its armed port ends the wait ==\n");
    const MonSession* s = mon_session();
    if (!s || s->rt_program || s->background_no < 1u || s->background_no > MON_BACKGROUND_MAX) {
        check(0, "104B restart flag: the console session is a background program");
        return;
    }
    uint8_t* const flag = &mon_system()->background_restart[s->background_no - 1u];
    *flag = 0u;
    memset(&st, 0, sizeof st);
    st.makes_waits = 1;
    st.stop = &stop;
    stop = 0;
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x100, 100u);   /* 100 seconds */
    mock_write_word(NULL, 0x104, 2u);
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x100;
    ctx.arg_addresses[1] = 0x104;
    ctx.mon_number = 68;
    mon_wait_enter(&st, &ctx);
    check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested && mon_wait_note(&st, &ctx) == 1 && st.pending,
          "104B restart flag: the wait is asked for");
    if (!st.pending) return;
    pthread_t th;
    check(pthread_create(&th, NULL, set_restart_later, flag) == 0, "104B restart flag: the second thread starts");
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const MonWaitResult r = mon_wait_make(&st);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    (void)pthread_join(th, NULL);
    const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    check(r == MON_WAIT_WOKEN && ms < 1000, "104B restart flag: the wait of 100 s ends at once");
    ctx.wait_requested = 0;
    mon_wait_enter(&st, &ctx);
    check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested && !ctx.error_flag &&
              *flag == 0u,
          "104B restart flag: made again, the normal return (P+1), the flag taken");
}

/* 104B under a run library: the call does not hold the thread it is made on. It asks for a wait,
 * the library makes it on the program's thread, and the call is made again. The same answer. */
static void test_hold_104B_waits_outside(void) {
    static volatile int stop;
    MonContext ctx;
    MonWaitState st;
    struct timespec t0, t1;
    long ms;
    printf("== 104B SuspendProgram under a run library ==\n");
    memset(&st, 0, sizeof st);
    st.makes_waits = 1;
    st.stop = &stop;
    mon_timeq_reset();   /* no host tick: the call steps the time queue from the host clock (nd100x, nd500x) */
    for (int round = 0; round < 2; round++) {   /* 0: to the end of the time, 1: stopped */
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x100, round == 0 ? 10u : 100u);   /* 10 units: 200 ms; 100 seconds */
        mock_write_word(NULL, 0x104, round == 0 ? 1u : 2u);
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.mon_number = 68;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (round == 1) {   /* not made: a call that held the thread would not come back */
            stop = 1;
        }
        mon_wait_enter(&st, &ctx);
        check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested, "104B: normal return");
        check(mon_wait_note(&st, &ctx) == 1 && st.pending, "104B asks for the wait");
        if (!st.pending) return;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        check(ms < 100, "104B has not held the thread of the calls");
        if (round == 0)
            check(mon_timeq_hold_count() == 1u && mon_timeq_hold_left(mon_session()) == 10,
                  "104B 10 units: the program waits in the time queue, 10 ticks");
        const MonWaitResult r = mon_wait_make(&st);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        if (round == 1) {
            check(r == MON_WAIT_ABORTED && ms < 1000, "104B 100 seconds: the stop flag ends the wait");
            continue;
        }
        check(r == MON_WAIT_TIMEOUT && ms >= 200 && ms < 1000, "104B 10 basic time units: 200 ms waited");
        ctx.wait_requested = 0;
        mon_wait_enter(&st, &ctx);
        check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.wait_requested && !ctx.error_flag,
              "104B made again: the normal return, no second wait");
        check(mon_timeq_hold_count() == 0u && mon_timeq_hold_left(mon_session()) == -1,
              "104B answered: out of the time queue");
        /* woken early (a byte typed that is not an ESCAPE): what the queue has left is waited for */
        ctx.wait_retry = 0; ctx.wait_requested = 0;
        check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested, "104B again: waits");
        mon_timeq_hold_begin(mon_session(), NULL, 2);   /* as if 8 of its 10 ticks had gone */
        ctx.wait_requested = 0;
        ctx.wait_retry = 1; ctx.wait_result = MON_WAIT_WOKEN; ctx.wait_left_ms = 60;
        check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested && ctx.call_wait.timeout_ms <= 40 &&
                  ctx.call_wait.timeout_ms >= 20,
              "104B woken early: waits for the ticks the queue has left");
        mon_timeq_hold_end(mon_session());
    }
    stop = 0;
}

/* The wait of mon_clock_hold_call_until with no run library (267B) lasts the whole time, measured in
 * nanoseconds, 30 times (sintranx BUGS S74: a 104B made through it was once seen to wait under
 * 100 ms for 5 basic time units; that code was not kept, and this path never came back short here). */
static int never_early(void) {
    return 0;
}

static void test_hold_until_whole_time(void) {
    MonContext ctx;
    int short_waits = 0;
    printf("== mon_clock_hold_call_until: the whole time ==\n");
    for (int round = 0; round < 30; round++) {
        struct timespec t0, t1;
        init_ctx(&ctx);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        const int held = mon_clock_hold_call_until(&ctx, 20, "test", never_early);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const int64_t ns = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec);
        if (held != 0 || ns < 20000000LL) short_waits++;
    }
    check(short_waits == 0, "mon_clock_hold_call_until 20 ms, no run library: never shorter than 20 ms (30 rounds)");
}

/* A typed console for 104B: the bytes typed are in typed_keys; wait_for_input_until returns at once
 * when more than `seen` are there, else sleeps its time and gives 0. */
static uint8_t typed_keys[16];
static size_t typed_count;
static size_t typed_waits;
static int typed_peek(void* c) {
    (void)c;
    return typed_count ? typed_keys[0] : -1;
}
static int typed_read(void* c) {
    (void)c;
    if (!typed_count) return -1;
    const int k = typed_keys[0];
    memmove(typed_keys, typed_keys + 1, --typed_count);
    return k;
}
static void typed_write(void* c, int ch) {
    (void)c;
    (void)ch;
}
static bool typed_available(void* c) {
    (void)c;
    return typed_count > 0;
}
static size_t typed_peek_waiting(void* c, uint8_t* out, size_t max) {
    (void)c;
    for (size_t i = 0; i < max && i < typed_count; i++) out[i] = typed_keys[i];
    return typed_count;
}
static bool typed_is_typed(void* c) {
    (void)c;
    return true;
}
static int typed_wait_until(void* c, size_t seen, int64_t ms) {
    (void)c;
    typed_waits++;
    if (typed_count > seen) return 1;
    struct timespec req = {(time_t)(ms / 1000), (long)((ms % 1000) * 1000000L)};
    nanosleep(&req, NULL);
    return typed_count > seen ? 1 : 0;
}

static void type_keys(const char* keys, size_t n) {
    memcpy(typed_keys + typed_count, keys, n);
    typed_count += n;
}

/* 104B of 5 seconds under a run library on a typed terminal; keys typed after the call asked for its
 * wait. Lane 2, probe TAH (nd-lang docs/measurements/type-ahead-2026-12-09.md section 2 case f):
 * WHO-IS-ON RETURN and ESCAPE typed during the wait gave USER BREAK at once, and the line was never
 * run. A byte that is not an ESCAPE: the wait goes on for what is left. */
static void test_hold_104B_typed_escape(void) {
    static volatile int stop;
    ConsoleIO con;
    memset(&con, 0, sizeof con);
    con.read_char = typed_read;
    con.write_char = typed_write;
    con.char_available = typed_available;
    con.peek_char = typed_peek;
    con.peek_waiting = typed_peek_waiting;
    con.is_typed = typed_is_typed;
    con.wait_for_input_until = typed_wait_until;
    ConsoleIO* keep = mon_file_table_get_console();
    mon_file_table_set_console(&con);
    printf("== 104B SuspendProgram: a key typed during the wait ==\n");
    for (int round = 0; round < 2; round++) {   /* 0: a line and ESCAPE, 1: one letter */
        MonContext ctx;
        MonWaitState st;
        struct timespec t0, t1;
        memset(&st, 0, sizeof st);
        st.makes_waits = 1;
        st.stop = &stop;
        typed_count = 0;
        typed_waits = 0;
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x100, 5u);   /* 5 seconds */
        mock_write_word(NULL, 0x104, 2u);
        ctx.arg_count = 2;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.mon_number = 68;
        mon_wait_enter(&st, &ctx);
        check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested &&
                  ctx.call_wait.wait == mon_wait_time_or_typed && ctx.call_wait.timeout_ms == 5000,
              "104B on a typed terminal: the wait a typed byte ends, of the whole time");
        check(mon_wait_note(&st, &ctx) == 1 && st.pending, "104B asks for the wait");
        if (!st.pending) break;
        if (round == 0) {
            type_keys("WHO\r\033", 5);
        } else {
            type_keys("X", 1);
        }
        clock_gettime(CLOCK_MONOTONIC, &t0);
        const MonWaitResult r = mon_wait_make(&st);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        check(r == MON_WAIT_WOKEN && ms < 1000, "104B: the typed byte ends the wait at once");
        ctx.wait_requested = 0;
        mon_wait_enter(&st, &ctx);
        const MonResult again = mon_dispatch(&ctx);
        if (round == 0) {
            check(again == MON_ERROR && ctx.halt_requested && ctx.user_break,
                  "104B: ESCAPE behind typed bytes ends the program with a user break (TAH case f)");
            check(typed_count == 0 && mon_session()->tin_count == 0,
                  "104B: the bytes typed before the ESCAPE are thrown away (TAH case f)");
        } else {
            check(again == MON_SUCCESS && !ctx.halt_requested && ctx.wait_requested &&
                      ctx.call_wait.timeout_ms > 4000 && ctx.call_wait.timeout_ms <= 5000,
                  "104B: a letter typed during the wait: it waits for the rest of the time");
        }
        mon_tin_discard();
    }
    typed_count = 0;
    mon_file_table_set_console(keep);
}

/* 267B of 5 seconds under a run library on a typed terminal, keys typed during the wait. Lane 2: ESCAPE during a
 * 267B wait ended the program with USER BREAK (nd-lang probe M2TU, (77777B,4), 2026-12-22; VISI-SERVER-A05 as
 * ND-OPERATIONS in round 57, USER BREAK AT 75276B with the MON at 075275B, WSL ~/silent-lane/r57re/job23); a line
 * typed during it did not end it (MONTO, (764B,1), the whole time). sintranx called it again and again and never
 * took the ESCAPE. */
static void test_hold_267B_typed_escape(void)
{
    static volatile int stop;
    ConsoleIO con;
    memset(&con, 0, sizeof con);
    con.read_char = typed_read;
    con.write_char = typed_write;
    con.char_available = typed_available;
    con.peek_char = typed_peek;
    con.peek_waiting = typed_peek_waiting;
    con.is_typed = typed_is_typed;
    con.wait_for_input_until = typed_wait_until;
    ConsoleIO *keep = mon_file_table_get_console();
    mon_file_table_set_console(&con);
    printf("== 267B TimeOut: a key typed during the wait ==\n");
    for (int round = 0; round < 2; round++)
    { /* 0: a line and ESCAPE, 1: one letter */
        MonContext ctx;
        MonWaitState st;
        memset(&st, 0, sizeof st);
        st.makes_waits = 1;
        st.stop = &stop;
        typed_count = 0;
        typed_waits = 0;
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x100, 5u); /* 5 seconds */
        mock_write_word(NULL, 0x104, 2u);
        mock_write_word(NULL, 0x108, 0x55u);
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.arg_addresses[2] = 0x108;
        ctx.mon_number = 0267;
        mon_wait_enter(&st, &ctx);
        check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested &&
                  ctx.call_wait.wait == mon_wait_time_or_typed,
              "267B on a typed terminal: the wait a typed byte ends");
        check(mon_wait_note(&st, &ctx) == 1 && st.pending, "267B asks for the wait");
        if (!st.pending)
            break;
        if (round == 0)
            type_keys("WHO\r\033", 5);
        else
            type_keys("X", 1);
        const MonWaitResult r = mon_wait_make(&st);
        check(r == MON_WAIT_WOKEN, "267B: the typed byte ends the wait at once");
        ctx.wait_requested = 0;
        mon_wait_enter(&st, &ctx);
        const MonResult again = mon_dispatch(&ctx);
        if (round == 0)
        {
            check(again == MON_ERROR && ctx.halt_requested && ctx.user_break,
                  "267B: ESCAPE during the wait ends the program with a user break (M2TU, "
                  "VISI-SERVER-A05)");
        }
        else
        {
            check(
                again == MON_SUCCESS && !ctx.halt_requested && ctx.wait_requested &&
                    ctx.call_wait.timeout_ms > 4000 && ctx.call_wait.timeout_ms <= 5000,
                "267B: a letter typed during the wait: it waits for the rest of the time (MONTO)");
        }
        mon_tin_discard();
    }
    typed_count = 0;
    mon_file_table_set_console(keep);
}

/* A program's thread makes a call after its session has ended: refused by name, nothing reached. */
static void test_late_call_of_ended_session(void) {
    static MonSession s;
    MonContext ctx;
    printf("== A call after mon_session_end ==\n");
    for (int round = 0; round < 2; round++) {
        mon_session_init(&s);
        if (round == 0) mon_program_load(MON_CPU_ND500, "LATE", 0);
        mon_session_end(&s);
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        mock_write_word(NULL, 0x100, 7u);
        mock_write_word(NULL, 0x104, 1u);
        mock_write_word(NULL, 0x108, 1u);
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x100;
        ctx.arg_addresses[1] = 0x104;
        ctx.arg_addresses[2] = 0x108;
        ctx.session = &s;
        ctx.mon_number = 82;   /* 122B ReserveResource */
        (void)mon_dispatch(&ctx);
        check(ctx.halt_requested && ctx.halt_reason && strstr(ctx.halt_reason, "ended") != NULL,
              "late call: the program is stopped by name");
        check(!mon_is_device_reserved(7u, 1u), "late call: no device reserved");
    }
    MonNd100 regs;
    memset(&regs, 0, sizeof regs);
    init_ctx(&ctx);
    ctx.session = &s;
    ctx.mon_number = 82;
    (void)mon_nd100_dispatch(&ctx, &regs);
    check(ctx.halt_requested && ctx.halt_reason && strstr(ctx.halt_reason, "ended") != NULL,
          "late ND-100 call: the program is stopped by name");
    mon_session_init(&s);
}

/* 263B GetDeviceType as SINTRAN III VSX/500 L answered nd-lang probe G263 (lane 2): device 1
 * type 1 with DevAttr 5B (input) and 45B (output); an open file type 7, DevAttr 0; devices 0
 * and 777B 033B with nothing written. DevAttr is one word: the word after it is not written.
 * Every other device and the ND-100 form stop by name. */
static uint32_t open_217(const char* name, uint32_t access);
static MonResult call_263B(MonContext* ctx, uint32_t dev, uint32_t io) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, io);
    mock_write_word(NULL, 0x308, 0175252u);
    mock_write_word(NULL, 0x30C, 0175252u);
    mock_write_word(NULL, 0x310, 0175252u);
    ctx->arg_count = 4;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->arg_addresses[3] = 0x30C;
    ctx->mon_number = 0263u;
    return mon_dispatch(ctx);
}
static int got_263B(uint32_t type, uint32_t attr) {
    return mock_read_word(NULL, 0x308) == type && mock_read_word(NULL, 0x30C) == attr &&
           mock_read_word(NULL, 0x310) == 0175252u;
}
static void test_263B_as_sintran(void) {
    MonContext ctx;
    uint32_t fno;
    printf("== 263B GetDeviceType (probe G263) ==\n");
    check(call_263B(&ctx, 1, 0) == MON_SUCCESS && !ctx.error_flag && got_263B(1, 05),
          "263B device 1 input: type 1, DevAttr 5B (G263 case 1)");
    check(call_263B(&ctx, 1, 1) == MON_SUCCESS && !ctx.error_flag && got_263B(1, 045),
          "263B device 1 output: type 1, DevAttr 45B (G263 case 2)");
    fno = open_217("\"G263-A\"", 2);   /* in quotes: made, as the probe did */
    check(fno >= 0100, "a file to ask about is open");
    check(call_263B(&ctx, fno, 0) == MON_SUCCESS && !ctx.error_flag && got_263B(7, 0),
          "263B an open file, input: type 7, DevAttr 0 (G263 case 3)");
    check(call_263B(&ctx, fno, 1) == MON_SUCCESS && !ctx.error_flag && got_263B(7, 0),
          "263B an open file, output: type 7, DevAttr 0 (G263 case 4)");
    mon_file_close((int)fno);
    /* nd-lang probe G2DT on lane 2 (2026-12-22, run on the console): terminals 44B and 47B by number, IOFlag 0 and 1:
     * normal return, type 1, DevAttr 5B, the word after it kept; device 1 again 5B and 45B. The ND-500 compilers ask
     * for 44B, their terminal in sintranx. */
    {
        static const unsigned g2dt[] = {044, 047};
        for (unsigned k = 0; k < 2u; k++)
            for (unsigned io = 0; io < 2u; io++)
            {
                char what[100];
                snprintf(what, sizeof what,
                         "263B terminal %oB, IOFlag %u: type 1, DevAttr 5B (G2DT)", g2dt[k], io);
                check(call_263B(&ctx, g2dt[k], io) == MON_SUCCESS && !ctx.error_flag &&
                          got_263B(1, 05),
                      what);
            }
    }
    check(call_263B(&ctx, 0, 0) == MON_ERROR && ctx.error_code == MON_ERR_NO_SUCH_LOGICAL_UNIT &&
              got_263B(0175252u, 0175252u),
          "263B device 0: 033B, nothing written (G263 case 5)");
    check(call_263B(&ctx, 0777, 0) == MON_ERROR && ctx.error_code == MON_ERR_NO_SUCH_LOGICAL_UNIT &&
              got_263B(0175252u, 0175252u),
          "263B device 777B: 033B, nothing written (G263 case 6)");
    check(call_263B(&ctx, 2, 0) == MON_ERROR && ctx.halt_requested,
          "263B device 2: not measured, stops by name");
    check(call_263B(&ctx, 1, 2) == MON_ERROR && ctx.halt_requested,
          "263B IOFlag 2: not measured, stops by name");
}

/* 503B InputString as SINTRAN III VSX/500 L answered nd-lang probe G503 on lane 2: a disk
 * file opened for sequential write (access 0) gives 127B for break strategies 1 to 6, nothing
 * written. The system tables 3 to 6, as break or echo strategy, were not measured on the
 * terminal: a read that asks for one stops by name. */
static MonResult call_503B(MonContext* ctx, uint32_t dev, int32_t bs, int32_t es) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x304, 200);
    mock_write_word(NULL, 0x308, 0175252u);
    mock_write_word(NULL, 0x310, (uint32_t)bs);
    mock_write_word(NULL, 0x314, (uint32_t)es);
    ctx->arg_count = 6;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->arg_addresses[3] = 0x400;
    ctx->arg_addresses[4] = 0x310;
    ctx->arg_addresses[5] = 0x314;
    ctx->mon_number = 0503u;
    return mon_dispatch(ctx);
}
/* 503B on the terminal with break and echo strategies 3 to 6, as SINTRAN III VSX/500 L read
 * the lines of nd-lang probes G503S and G503Y on lane 2 (moncall-503b-432b-327b-2026-12-01.md
 * section 2): the tables BRK3..BRK6 and ECH3..ECH6 carved from 044-S3IDPIT, and TECHO's rule
 * that an echo strategy 3 to 8 drops a character it does not echo unless it breaks. The BEL
 * echoed in its place comes from the carved driver (017-S3SMPIT 055233B); lane 2 could not
 * show it on the screen. */
static const char* in503_text;
static size_t in503_pos;
static int in503_read(void* c) { (void)c; return in503_text[in503_pos] ? (int)(uint8_t)in503_text[in503_pos++] : -1; }
static bool in503_avail(void* c) { (void)c; return in503_text[in503_pos] != '\0'; }
static ConsoleIO in503_console = { .read_char = in503_read, .write_char = capture_char,
                                   .char_available = in503_avail };
/* The same bytes with a peek, so the terminal driver's ESCAPE step (mon_console_poll_user_break) sees them. */
static int in503_peek(void* c) { (void)c; return in503_text[in503_pos] ? (int)(uint8_t)in503_text[in503_pos] : -1; }
static ConsoleIO peek503_console = { .read_char = in503_read, .write_char = capture_char,
                                     .char_available = in503_avail, .peek_char = in503_peek };
/* The same bytes as a TYPED console: every byte it holds has been typed (mon_terminal_input.h). */
static bool in503_typed(void* c) { (void)c; return true; }
static ConsoleIO typed503_console = { .read_char = in503_read, .write_char = capture_char,
                                      .char_available = in503_avail, .peek_char = in503_peek,
                                      .is_typed = in503_typed };
static MonResult call_503B(MonContext* ctx, uint32_t dev, int32_t bs, int32_t es);
static bool read_503B(int32_t bs, int32_t es, const char* want, const char* echo) {
    MonContext ctx;
    out_len = 0; out_text[0] = '\0';
    memset(&mock_mem[0x400], 0, 64);
    mon_file_table_set_console(&in503_console);
    MonResult r = call_503B(&ctx, 1, bs, es);
    mon_file_table_set_console(NULL);
    size_t n = strlen(want);
    return r == MON_SUCCESS && !ctx.halt_requested && mock_read_word(NULL, 0x308) == n
           && memcmp(&mock_mem[0x400], want, n) == 0 && strcmp(out_text, echo) == 0;
}
static void test_503B_strategies_3_to_6(void) {
    const char* line = "Ab1 ,.;:-+/CD\r";
    in503_text = line; in503_pos = 0;
    check(read_503B(3, 0, "A", "A") && read_503B(3, 0, "b", "b") && read_503B(3, 0, "1 ", "1 ")
              && read_503B(3, 0, ",", ",") && read_503B(3, 0, ".", "."),
          "503B break 3: breaks on letters, space and signs, not on the digit 1 (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(5, 0, line, line), "503B break 5: the whole line (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(6, 0, line, line), "503B break 6: the whole line (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(1, 3, "1\r", "\a\a1\a\a\a\a\a\a\a\a\a\a"),
          "503B break 1, echo 3: keeps 1 and CR, a BEL for each dropped character (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(1, 4, "Ab CD\r", "Ab\a \a\a\a\a\a\a\aCD"),
          "503B break 1, echo 4: keeps Ab CD and CR (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(1, 5, line, "Ab1 ,.;:-+/CD"), "503B break 1, echo 5: the whole line, CR not echoed (G503S)");
    in503_text = line; in503_pos = 0;
    check(read_503B(1, 6, "A CD\r", "A\a\a \a\a\a\a\a\a\aCD"),
          "503B break 1, echo 6: keeps A CD and CR (G503S)");
    in503_text = "AB,CD\rAB,CD\r"; in503_pos = 0;
    check(read_503B(3, 3, "A", ""), "503B 3/3 on AB,CD: 1 byte, A kept though not echoed (G503Y)");
    check(read_503B(4, 4, "B,", "B"), "503B 4/4: B and the comma kept, only B echoed (G503Y)");
    check(read_503B(5, 5, "CD\r", "CD"), "503B 5/5: CD and CR (G503Y)");
    check(read_503B(6, 6, "ABCD\r", "AB\aCD"), "503B 6/6 on the next line: the comma neither stored nor echoed (G503Y)");
    mon_terminal_state_reset();
}

/* 70B from an ND-100 program with a command that asks (nd-lang probe MPAP on lane 2, rounds 24 and 25,
 * docs/measurements/round24-lane2-2026-12-13.md; BUGS.md M136): the question where the cursor stands, the
 * answer read on the own terminal while the call waits, echoed with its RETURN as CR LF, then the command. */
static MonResult nd100_70B_at(MonContext* ctx, MonNd100* c, const char* text, int retry) {
    if (!retry) {
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(03200, text);
    }
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 03200; c->d = 1; c->t = 2; c->x = 3;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 070;
    ctx->instruction_address = 0106;
    return mon_nd100_dispatch(ctx, c);
}

/* RELEASE-DIRECTORY through 70B with no directory name, as UE-INST-C07 gives it ("RELEASE-DIRECTORY " with a blank;
 * nd-lang probe RLDN on lane 2, as SYSTEM, docs/measurements/test-system-layout-2026-12-13.md round 28): SINTRAN
 * asks DIRECTORY NAME: at the terminal, as at the @ prompt. A name not entered answered: CR LF, DIRECTORY NOT
 * ENTERED, CR LF; an empty answer: CR LF, FILES OPEN ON THIS DIRECTORY, CR LF; each back at P+1 with A D T X as
 * loaded. With no blank the same question. */
static void test_nd100_70B_release_directory_asks(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 70B RELEASE-DIRECTORY with no name asks DIRECTORY NAME: (RLDN, lane 2) ==\n");
    mon_terminal_state_reset();
    mon_file_table_set_console(&in503_console);
    out_len = 0;
    out_text[0] = '\0';
    in503_text = "";
    in503_pos = 0;
    MonResult r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY '", 0);
    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested && c.skip == -1 &&
              strcmp(out_text, "DIRECTORY NAME: ") == 0,
          "RLDN 01: 70B RELEASE-DIRECTORY with a blank and no name asks DIRECTORY NAME: and waits");
    in503_text = "\r";
    in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY '", 1);
    check(r == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested && c.skip == 0 &&
              c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3 &&
              strcmp(out_text, "DIRECTORY NAME: \r\n\r\nFILES OPEN ON THIS DIRECTORY\r\n") == 0 &&
              !mon_session()->command_ask_on,
          "RLDN 01: an empty answer: CR LF, FILES OPEN ON THIS DIRECTORY, CR LF; P+1, A D T X as "
          "loaded");
    out_len = 0;
    out_text[0] = '\0';
    in503_text = "ND-10624A\r";
    in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 &&
              c.t == 2 && c.x == 3 &&
              strcmp(out_text, "DIRECTORY NAME: ND-10624A\r\n\r\nDIRECTORY NOT ENTERED\r\n") == 0 &&
              !mon_session()->command_ask_on,
          "RLDN 02: no blank, the answer ND-10624A: CR LF, DIRECTORY NOT ENTERED, CR LF; P+1, A D "
          "T X as loaded");
}

/* The NOTIS-ID installer's own 317B texts 16 and 40 (the NOTIS lane, lane 2, runs nid6 and nid7):
 * "SET-PERMANENT-OPE 102," and "CLOSE-FILE 102" through 70B from an ND-100 program. The short name is SINTRAN's own
 * COMAB match (SET-PERMANENT-OPEN); what either command does from an ND-100 program (its text, its return) was not
 * measured, so neither row has the ND-100 door and both stop by name. */
/* NOTIS-ID's 70B/317B texts "SET-PERMANENT-OPE 102," and "CLOSE-FILE 102" from an ND-100 program: lane 2, MON lane
 * low's boot 2 (nd-lang probe NIDPO, tools/image/lane2-commands/MLB2.cmds; transcript in WSL ~/mlow-b2/run), as
 * SYSTEM, 101 and 102 opened at @: case 1 SET-PERMANENT-OPE 102, on the open 102 and case 2 CLOSE-FILE 102 on it
 * (marked) printed nothing; case 3 SET-PERMANENT-OPE 102, (102 now closed) printed CR LF, NO FILE OPEN WITH THIS
 * NUMBER, CR LF; case 4 CLOSE-FILE 102 (closed) nothing. Each back at P+1 with A D T X as loaded (317B and 70B are
 * one body, mon_nd100_317B). Boot 1 gave cases 3 and 4's answers with 102 never opened. */
static void test_nd100_70B_notis_id_files(void) {
    MonContext ctx;
    MonNd100 c;
    char text[64];
    printf("== 70B SET-PERMANENT-OPE n, and CLOSE-FILE n from an ND-100 program (NIDPO, lane 2) ==\n");
    mon_file_table_set_console(&in503_console);
    in503_text = "";
    in503_pos = 0;
    make_file("NIDPO1.DATA", 0);
    make_file("NIDPO2.DATA", 0);
    const int f1 = mon_file_open_ex("NIDPO1", "DATA", 0, 0);
    const int f2 = mon_file_open_ex("NIDPO2", "DATA", 0, 0);
    check(f1 >= 0100 && f2 >= 0100 && f2 <= 0177, "NIDPO: two files open");
    out_len = 0; out_text[0] = '\0';
    snprintf(text, sizeof text, "SET-PERMANENT-OPE %o,'", (unsigned)f2);
    MonResult r = nd100_70B_at(&ctx, &c, text, 0);
    if (ctx.halt_requested) printf("     %s\n", ctx.halt_reason ? ctx.halt_reason : "-");
    const OpenFileEntry* e = mon_file_table_get(f2);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 &&
              c.x == 3 && out_len == 0 && e && e->in_use && e->permanent,
          "NIDPO 01: SET-PERMANENT-OPE n, on an open file: nothing printed, P+1, A D T X as loaded, the file marked");
    out_len = 0; out_text[0] = '\0';
    snprintf(text, sizeof text, "CLOSE-FILE %o'", (unsigned)f2);
    r = nd100_70B_at(&ctx, &c, text, 0);
    if (ctx.halt_requested) printf("     %s\n", ctx.halt_reason ? ctx.halt_reason : "-");
    e = mon_file_table_get(f2);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && out_len == 0 && !(e && e->in_use),
          "NIDPO 02: CLOSE-FILE n of the marked file: closed, nothing printed, P+1");
    out_len = 0; out_text[0] = '\0';
    snprintf(text, sizeof text, "SET-PERMANENT-OPE %o,'", (unsigned)f2);
    r = nd100_70B_at(&ctx, &c, text, 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 &&
              c.x == 3 && strcmp(out_text, "\r\nNO FILE OPEN WITH THIS NUMBER\r\n") == 0,
          "NIDPO 03: SET-PERMANENT-OPE n, with n not open: CR LF NO FILE OPEN WITH THIS NUMBER CR LF, P+1");
    out_len = 0; out_text[0] = '\0';
    snprintf(text, sizeof text, "CLOSE-FILE %o'", (unsigned)f2);
    r = nd100_70B_at(&ctx, &c, text, 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && out_len == 0,
          "NIDPO 04: CLOSE-FILE n with n not open: nothing printed, P+1");
    /* not measured from an ND-100 program: stop by name */
    snprintf(text, sizeof text, "SET-PERMANENT-OPE %oB,'", (unsigned)f1);
    check(nd100_70B_at(&ctx, &c, text, 0) == MON_ERROR && ctx.halt_requested,
          "SET-PERMANENT-OPE nB, from an ND-100 program (not measured): stops by name");
    snprintf(text, sizeof text, "SET-PERMANENT-OPE %o'", (unsigned)f1);
    check(nd100_70B_at(&ctx, &c, text, 0) == MON_ERROR && ctx.halt_requested,
          "SET-PERMANENT-OPE n with no comma from an ND-100 program (not measured): stops by name");
    snprintf(text, sizeof text, "CLOSE-FILE %oB'", (unsigned)f1);
    check(nd100_70B_at(&ctx, &c, text, 0) == MON_ERROR && ctx.halt_requested,
          "CLOSE-FILE nB from an ND-100 program (not measured): stops by name");
    check(nd100_70B_at(&ctx, &c, "CLOSE-FILE -1'", 0) == MON_ERROR && ctx.halt_requested,
          "CLOSE-FILE -1 from an ND-100 program (not measured): stops by name");
    mon_file_table_close_all_for_exit(NULL);
    mon_file_table_set_console(NULL);
}

/* Round 31: two 70B command lines of installation programs and 67B of the own terminal by its number (nd-lang
 * probe MPAZ on lane 2, as SYSTEM, docs/measurements/round31-lane2-2026-12-14.md). */
static void test_nd100_round31(void) {
    MonContext ctx; MonNd100 c;
    printf("== 70B SET-LOCAL-MODE and RELEASE-DIRECTORY, 67B by the own number (MPAZ, lane 2) ==\n");
    mon_file_table_set_console(&in503_console);
    in503_text = ""; in503_pos = 0;
    mon_terminal_state_reset();
    out_len = 0; out_text[0] = '\0';
    MonResult r = nd100_70B_at(&ctx, &c, "SET-LOCAL-MODE'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 &&
              c.x == 3 && out_len == 0,
          "MPAZ 01: 70B SET-LOCAL-MODE prints nothing, P+1, A D T X as loaded");
    out_len = 0; out_text[0] = '\0';
    r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY ND-10624A'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 &&
              c.x == 3 && strcmp(out_text, "\r\nDIRECTORY NOT ENTERED\r\n") == 0,
          "MPAZ 02: 70B RELEASE-DIRECTORY of a directory not entered: CR LF DIRECTORY NOT ENTERED CR LF, P+1");
    /* 67B: T the own terminal's logical device number; 270B free at the skip return (MPAZ 12, 13) */
    const uint16_t was = mon_session()->terminal_no;
    mon_session_set_terminal(mon_session(), 046);
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 0; c.d = 046; c.t = 046; c.x = 0;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 067;
    r = mon_nd100_dispatch(&ctx, &c);
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0270 && c.d == 046 && c.t == 046,
          "MPAZ 13: 67B with T the own terminal's number 46B: skip, A 270B, D T X as loaded");
    mon_session_set_terminal(mon_session(), was);
}

/* 70B SET-ERROR-DEVICE and GET-ERROR-DEVICE from an ND-100 program, as SYSTEM (nd-lang probe MSED on lane 2,
 * docs/measurements/xmsg-200b-plan-2026-12-18.md section 10; UE-FUNC-C START gives "SET-ERROR-DEVICE   37"). Every
 * case back at P+1 with A D T X as loaded. SET of 1 or 37: nothing printed; GET: "ERROR DEVICE:" and the number in
 * 7 places, no CR LF; SET of 200 or 0: "ILLEGAL UNIT" with no CR LF, the device kept; SET X: CR LF ILLEGAL PARAMETER
 * CR LF. */
static void test_nd100_msed(void) {
    MonContext ctx; MonNd100 c;
    printf("== 70B SET-ERROR-DEVICE and GET-ERROR-DEVICE from a program (MSED, lane 2) ==\n");
    mon_file_table_set_console(&in503_console);
    char was_user[sizeof mon_session()->user];
    snprintf(was_user, sizeof was_user, "%s", mon_session()->user);
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    static const struct { const char* text; const char* out; } cases[] = {
        {"SET-ERROR-DEVICE 1'", ""},
        {"GET-ERROR-DEVICE'", "ERROR DEVICE:      1"},
        {"SET-ERROR-DEVICE   37'", ""},
        {"GET-ERROR-DEVICE'", "ERROR DEVICE:     37"},
        {"SET-ERROR-DEVICE 200'", "ILLEGAL UNIT"},
        {"GET-ERROR-DEVICE'", "ERROR DEVICE:     37"},
        {"SET-ERROR-DEVICE 0'", "ILLEGAL UNIT"},
        {"SET-ERROR-DEVICE X'", "\r\nILLEGAL PARAMETER\r\n"},
        {"SET-ERROR-DEVICE 1'", ""},
        {"GET-ERROR-DEVICE'", "ERROR DEVICE:      1"},
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        out_len = 0; out_text[0] = '\0';
        MonResult r = nd100_70B_at(&ctx, &c, cases[k].text, 0);
        char what[96];
        snprintf(what, sizeof what, "MSED %02u: 70B %s", (unsigned)(k + 1u), cases[k].text);
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 &&
                  c.x == 3 && strcmp(out_text, cases[k].out) == 0, what);
    }
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was_user);
}

/* Lane 2, nd-lang probes MQXA to MQXE and MQYA (docs/measurements/moncall-104b-67b-monb1-2026-12-14.md):
 * 104B with a count of 0 and unit type 0, 5 or 177777B came back at once at P+1 with A D T X as loaded;
 * 67B with T another terminal of the pack where nobody was logged in (7, 44B, 45B, 47B) gave the skip,
 * A 270B, D T X as loaded. */
static void test_nd100_monb1_round1(void) {
    MonContext ctx; MonNd100 c;
    printf("== 104B count 0 with a bad unit, 67B of other terminals (MQX, MQY, lane 2) ==\n");
    static const uint16_t units[] = {0u, 5u, 0177777u};
    for (size_t k = 0; k < sizeof units / sizeof units[0]; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        memset(m50_mem, 0, sizeof m50_mem);
        m50_mem[0416] = 0u; m50_mem[0417] = units[k];
        m50_mem[0420] = 0416u; m50_mem[0421] = 0417u;
        c.a = 0420u; c.d = 2u; c.t = 3u; c.x = 4u;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0104; ctx.return_address = 030u;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        check(r == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested && c.skip == 0 && c.a == 0420u &&
                  c.d == 2u && c.t == 3u && c.x == 4u,
              "MQXA/B/D: 104B count 0 with unit type 0, 5 or 177777B: back at once, P+1, A D T X as loaded");
    }
    static const uint16_t terms[] = {044u, 045u, 07u, 047u};
    const uint16_t was = mon_session()->terminal_no;
    mon_session_set_terminal(mon_session(), 1u);
    for (size_t k = 0; k < sizeof terms / sizeof terms[0]; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 0; c.d = 2u; c.t = terms[k]; c.x = 4u;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 067;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0270u && c.d == 2u &&
                  c.t == terms[k] && c.x == 4u,
              "MQYA: 67B of another terminal nobody is logged in on: skip, A 270B, D T X as loaded");
    }
    mon_session_set_terminal(mon_session(), was);
}

/* 167B AttachSegment, ND-100 form (A the address of a list of one address). Lane 2, nd-lang probes M33A
 * and M33B (docs/measurements/mon33-lane2-2026-12-14.md section 1): SegmentNumber 0 with no reentrant
 * segment came back at P+1 with A D T X as loaded; 377B gave ERROR 16 SEGMENT NOT LOADED, which the
 * shells cannot tell from an attach, so it stops by name (BUGS.md M151). */
static void test_nd100_167B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 167B AttachSegment from an ND-100 program (M33A, M33B, lane 2) ==\n");
    static const uint16_t segs[] = {0u, 0377u};
    for (size_t k = 0; k < sizeof segs / sizeof segs[0]; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        memset(m50_mem, 0, sizeof m50_mem);
        m50_mem[0416] = segs[k];
        m50_mem[0420] = 0416u;
        c.a = 0420u; c.d = 1u; c.t = 2u; c.x = 3u;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0167; ctx.return_address = 011u;
        const MonResult r = mon_nd100_dispatch(&ctx, &c);
        if (k == 0) {
            check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0420u && c.d == 1u &&
                      c.t == 2u && c.x == 3u,
                  "M33A: 167B SegmentNumber 0, none attached: P+1, A D T X as loaded");
        } else {
            check(r == MON_ERROR && ctx.halt_requested && ctx.halt_reason != NULL &&
                      strstr(ctx.halt_reason, "167B AttachSegment: segment 377B") != NULL,
                  "M33B: 167B SegmentNumber 377B stops by name (ERROR 16 on lane 2, not built)");
        }
    }
}

static void test_nd100_70B_questions(void) {
    MonContext ctx; MonNd100 c;
    printf("== 70B from an ND-100 program: OPERATOR and HOLD ask and read the answer (MPAP, lane 2) ==\n");
    mon_terminal_state_reset();
    mon_file_table_set_console(&in503_console);
    /* OPERATOR alone, nothing typed yet: MESSAGE: and the call waits, not committed */
    out_len = 0; out_text[0] = '\0';
    in503_text = ""; in503_pos = 0;
    MonResult r = nd100_70B_at(&ctx, &c, "OPERATOR'", 0);
    check(r == MON_SUCCESS && ctx.wait_requested && !ctx.halt_requested && c.skip == -1 &&
              strcmp(out_text, "MESSAGE: ") == 0,
          "MPAP 1: 70B OPERATOR asks MESSAGE: and waits for the answer");
    /* HELLO and RETURN typed: the call made again reads it and prints the message */
    in503_text = "HELLO\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "OPERATOR'", 1);
    const char* tail = " TERMINAL      1:\r\nHELLO\r\n";
    check(r == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested && c.skip == 0 && c.a == 03200 &&
              c.d == 1 && c.t == 2 && c.x == 3 && strncmp(out_text, "MESSAGE: HELLO\r\n\r\n***", 21) == 0 &&
              out_len > strlen(tail) && strcmp(out_text + out_len - strlen(tail), tail) == 0,
          "MPAP 1: the answer HELLO, an empty line, ***time TERMINAL 1:, HELLO; P+1, A D T X as loaded");
    /* HOLD 1, answer 2: TIME UNIT: 2, then the wait of 1 second */
    out_len = 0; out_text[0] = '\0';
    in503_text = "2\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD 1'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && strncmp(out_text, "TIME UNIT: 2\r\n", 14) == 0 &&
              out_len == 14 && mon_command_hold_wait_ms() == mon_clock_hold_ms(1, 2),
          "MPAP 2: 70B HOLD 1 asks TIME UNIT:, the answer 2 gives the wait of HOLD 1,2");
    mon_session()->command_hold_on = false;
    /* HOLD alone, answers 1 and 2 */
    out_len = 0; out_text[0] = '\0';
    in503_text = "1\r2\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && strcmp(out_text, "NO. OF UNITS: 1\r\nTIME UNIT: 2\r\n") == 0 &&
              mon_command_hold_wait_ms() == mon_clock_hold_ms(1, 2),
          "MPAP 3: 70B HOLD asks NO. OF UNITS: and TIME UNIT:, then waits as HOLD 1,2");
    mon_session()->command_hold_on = false;
    /* an empty answer to NO. OF UNITS: was not measured: stops by name */
    in503_text = "\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD'", 0);
    check(r == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "empty answer") != NULL &&
              !mon_session()->command_ask_on,
          "70B HOLD with an empty answer to NO. OF UNITS:: not measured, stops by name");
    /* HOLD 1, an empty answer to TIME UNIT: (nd-lang probe MPAW, lane 2, round 28,
     * docs/measurements/round28-lane2-2026-12-13.md): the command body's MON 104B (S3CP 052023B) gets unit 0,
     * so the program ends with ERROR 12 at 052024B, the address after that MON */
    out_len = 0; out_text[0] = '\0';
    in503_text = "\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD 1'", 0);
    check(r == MON_SUCCESS && ctx.program_ended && !mon_session()->command_ask_on &&
              strcmp(out_text, "TIME UNIT: \r\n\r\n  ERROR 12 AT  52024; ILLEGAL TIME PARAMETER\r\n\r\n") == 0,
          "MPAW: 70B HOLD 1 with an empty answer ends the program with ERROR 12 AT 52024; ILLEGAL TIME PARAMETER");
    /* OPERATOR, an empty answer (nd-lang probe MPAT, lane 2, round 26): MESSAGE: and the RETURN's CR LF, an empty
     * line, ***time TERMINAL 1:, CR LF, the empty message and its CR LF; not asked again; P+1, A D T X as loaded */
    out_len = 0; out_text[0] = '\0';
    in503_text = "\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "OPERATOR'", 0);
    const char* empty_tail = " TERMINAL      1:\r\n\r\n";
    check(r == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested && c.skip == 0 && c.a == 03200 &&
              c.d == 1 && c.t == 2 && c.x == 3 && strncmp(out_text, "MESSAGE: \r\n\r\n***", 16) == 0 &&
              out_len > strlen(empty_tail) && strcmp(out_text + out_len - strlen(empty_tail), empty_tail) == 0 &&
              !mon_session()->command_ask_on,
          "MPAT: 70B OPERATOR with an empty answer prints the empty message, not asked again");
    /* OPERATOR, the answer A,B (probe MPAU, lane 2, round 26): the comma is part of the message */
    out_len = 0; out_text[0] = '\0';
    in503_text = "A,B\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "OPERATOR'", 0);
    const char* comma_tail = " TERMINAL      1:\r\nA,B\r\n";
    check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && strncmp(out_text, "MESSAGE: A,B\r\n\r\n***", 19) == 0 &&
              out_len > strlen(comma_tail) && strcmp(out_text + out_len - strlen(comma_tail), comma_tail) == 0,
          "MPAU: 70B OPERATOR with the answer A,B prints A,B");
    /* HOLD 1, the answer 2,3 (probe MPAV, round 26): back at P+1 with no more text; the body reads two
     * parameters, so it waits as HOLD 1,2 */
    out_len = 0; out_text[0] = '\0';
    in503_text = "2,3\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD 1'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && !mon_session()->command_ask_on &&
              strcmp(out_text, "TIME UNIT: 2,3\r\n") == 0 && mon_command_hold_wait_ms() == mon_clock_hold_ms(1, 2),
          "MPAV: 70B HOLD 1 with the answer 2,3 waits as HOLD 1,2, no more text");
    mon_session()->command_hold_on = false;
    /* HOLD, the answer 1,2 at NO. OF UNITS: (probe MPAX, round 28): TIME UNIT: not asked, back at P+1 */
    out_len = 0; out_text[0] = '\0';
    in503_text = "1,2\r"; in503_pos = 0;
    r = nd100_70B_at(&ctx, &c, "HOLD'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && !mon_session()->command_ask_on &&
              strcmp(out_text, "NO. OF UNITS: 1,2\r\n") == 0 && mon_command_hold_wait_ms() == mon_clock_hold_ms(1, 2),
          "MPAX: 70B HOLD answered 1,2 at NO. OF UNITS: is not asked TIME UNIT: and waits as HOLD 1,2");
    mon_session()->command_hold_on = false;
    /* ESCAPE at the question (BUGS M136; nd-lang probes MPAM, MPAO, MPAY at TIME UNIT:, M33E at MESSAGE:,
     * M33F at NO. OF UNITS:, lane 2, docs/measurements/mon33-lane2-2026-12-14.md): CR LF,
     * "USER BREAK AT    2176B", CR LF, and the program ends; the same 2176B for every question and every
     * place of the program's 70B (the P of the command processor's code that waits, ring 2) */
    static const char* const asks[] = {"OPERATOR'", "HOLD'", "HOLD 1'"};
    static const char* const want_esc[] = {"MESSAGE: \r\nUSER BREAK AT    2176B\r\n",
                                           "NO. OF UNITS: \r\nUSER BREAK AT    2176B\r\n",
                                           "TIME UNIT: \r\nUSER BREAK AT    2176B\r\n"};
    for (size_t k = 0; k < sizeof asks / sizeof asks[0]; k++) {
        out_len = 0; out_text[0] = '\0';
        in503_text = "\033"; in503_pos = 0;
        r = nd100_70B_at(&ctx, &c, asks[k], 0);
        check(r == MON_SUCCESS && ctx.program_ended && !mon_session()->command_ask_on &&
                  strcmp(out_text, want_esc[k]) == 0,
              "M33E/M33F/MPAY: ESCAPE at the 70B question prints USER BREAK AT    2176B and ends the program");
    }
    mon_file_table_set_console(NULL);
    mon_terminal_state_reset();
}

/* 1B on device 0 from an ND-100 program once the command line has been read: SINTRAN III's own
 * line reader in 013-S3SCP reads the next line. MON trace of lane 2 (nd-lang
 * docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 6): COS-CONN-TO-E02 gave 1B
 * with T 0; then, on the same RT description, 4B A 1 T 1 (026105B), 3B A 1 (026106B), 1B T 1 for
 * each byte of HELP,,, and RETURN (027152B), 2B of 215B and 012B (027010B); then the program's 1B
 * calls gave H E L P , , , and 215B. On the screen: HELP,,, then CR LF. */
static void test_nd100_device0_line_reader(void) {
    MonContext ctx; MonNd100 c;
    static const uint16_t want[] = { 0110, 0305, 0314, 0120, 0254, 0254, 0254, 0215 };
    printf("== 1B device 0, ND-100 form: SINTRAN III reads the next line (COS-CONN-TO-E02, lane 2) ==\n");
    mon_terminal_state_reset();
    mon_set_break_strategy(1u, 0, NULL, 0u);
    mon_set_echo_strategy(1u, 0, NULL);
    mon_set_command_buffer("");
    (void)mon_read_command_buffer_char();               /* the command line's CR is read */
    out_len = 0; out_text[0] = '\0';
    in503_text = "HELP,,,\r"; in503_pos = 0;
    mon_file_table_set_console(&in503_console);
    int ok = 1;
    for (size_t k = 0; k < sizeof want / sizeof want[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested
              && c.skip == 1 && c.a == want[k];
    }
    check(ok, "ND-100 1B device 0: H E L P , , , and 215B, as lane 2 gave");
    check(strcmp(out_text, "HELP,,,\r\n") == 0, "ND-100 1B device 0: HELP,,, then CR LF on the terminal");
    check(mon_get_break_strategy(1u) == 1 && mon_get_echo_strategy(1u) == 1,
          "ND-100 1B device 0: the reader leaves SetBreak 1 and SetEcho 1 (its 4B and 3B)");
    static const uint16_t lower[] = { 0110, 0305, 0314, 0120, 0215 };
    out_len = 0; out_text[0] = 0;
    in503_text = "help\r"; in503_pos = 0;
    ok = 1;
    for (size_t k = 0; k < sizeof lower / sizeof lower[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested
              && c.skip == 1 && c.a == lower[k];
    }
    check(ok && strcmp(out_text, "help\r\n") == 0,
          "ND-100 1B device 0: help typed is echoed as typed and given as HELP (lane 2, ETCI 027170B)");
    /* EDIT's control keys against the old line, the line read before ("HELP"): CTRL-B skips H
     * and prints %, CTRL-H copies ELP (lane 2: CTRL-B CTRL-B CTRL-H after LIST-LOCAL-CHARACTER
     * showed %%ST-LOCAL-CHARACTER, nd-lang docs/measurements/moned-keys-lane2-2026-12-09.md). */
    static const uint16_t elp[] = { 0305, 0314, 0120, 0215 };
    out_len = 0; out_text[0] = 0;
    in503_text = "\002\010\r"; in503_pos = 0;
    ok = 1;
    for (size_t k = 0; k < sizeof elp / sizeof elp[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested
              && c.skip == 1 && c.a == elp[k];
    }
    check(ok && strcmp(out_text, "%ELP\r\n") == 0,
          "ND-100 1B device 0: CTRL-B and CTRL-H edit against the old line, as EDIT 026434B and 026237B");
    /* The old line is the session's one, shared with the \ prompt: CTRL-D as the first key copied
     * the @ line that started the program (lane 2: COS-CONN-TO-E02 at C-T:). */
    mon_edit_init(&mon_session()->line_edit);
    strcpy(mon_session()->line_edit.text, "COS-CONN-TO-E02");
    mon_session()->line_edit.len = strlen("COS-CONN-TO-E02");
    out_len = 0; out_text[0] = 0;
    in503_text = "\004"; in503_pos = 0;
    ok = nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.a == 0303;
    for (int k = 1; k < 15; k++) ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested;
    ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && c.a == 0215;
    check(ok && strcmp(out_text, "COS-CONN-TO-E02\r\n") == 0,
          "ND-100 1B device 0: CTRL-D first copies the @ prompt's line (the one old line, EDIT 026205B)");
    /* CTRL-A: ^ and one back (026164B; lane 2 AB CTRL-A X showed AB^X) */
    out_len = 0; out_text[0] = 0;
    in503_text = "AB\001X\r"; in503_pos = 0;
    static const uint16_t ax[] = { 0101, 0330, 0215 };
    ok = 1;
    for (size_t k = 0; k < sizeof ax / sizeof ax[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.a == ax[k];
    }
    check(ok && strcmp(out_text, "AB^X\r\n") == 0, "ND-100 1B device 0: CTRL-A gives AB^X and the line AX");
    /* A line reaching index 150B (CWRIT 027257): lane 2, COS-CONN-TO-E02 at C-T: (nd-lang
     * docs/measurements/moned-long-line-escape-lane2-2026-12-10.md). 105 X, then Y Z RETURN: the
     * 105th X is cut, the line starts again, the message comes before RETURN's CR LF, the program
     * gets YZ. */
    static char longline[160];
    memset(longline, 'X', 105);
    strcpy(&longline[105], "YZ\r");
    static char want_echo[200];
    memset(want_echo, 'X', 105);
    strcpy(&want_echo[105], "YZ\r\nTOO LONG STRING\r\n\r\n");
    out_len = 0; out_text[0] = 0;
    in503_text = longline; in503_pos = 0;
    static const uint16_t yz[] = { 0131, 0132, 0215 };
    ok = 1;
    for (size_t k = 0; k < sizeof yz / sizeof yz[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.a == yz[k];
    }
    check(ok && strcmp(out_text, want_echo) == 0,
          "ND-100 1B device 0: the 105th character is cut, TOO LONG STRING before the CR LF, the line YZ (lane 2)");
    /* 104 X and RETURN: the CR is the byte at index 150B: CR LF, the message, an empty line. */
    memset(longline, 'X', 104);
    strcpy(&longline[104], "\r");
    memset(want_echo, 'X', 104);
    strcpy(&want_echo[104], "\r\n\r\nTOO LONG STRING\r\n");
    out_len = 0; out_text[0] = 0;
    in503_text = longline; in503_pos = 0;
    check(nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && c.a == 0215 &&
              strcmp(out_text, want_echo) == 0,
          "ND-100 1B device 0: RETURN as the 105th byte: CR LF, TOO LONG STRING, the empty line (lane 2)");
    /* After a cut, a control key before RETURN was not measured: stops by name. */
    memset(longline, 'X', 105);
    /* CTRL-A and CTRL-Q after a cut were measured at the @ prompt (the same EDIT code; nd-lang
     * docs/measurements/at-prompt-edit-lane2-2026-12-10.md); CTRL-C was not. */
    strcpy(&longline[105], "\003\r");
    in503_text = longline; in503_pos = 0;
    check(nd100_inbt0(&ctx, &c) == MON_ERROR && ctx.halt_requested && !ctx.program_ended &&
              strstr(ctx.halt_reason, "150B") != NULL,
          "ND-100 1B device 0: CTRL-C after the cut stops by name");
    check(!mon_session()->line_edit.cut_long, "ND-100 1B device 0: the cut is MONED's only, off after a stop");
    /* ESCAPE while MONED reads, no 300B handler (BUGS.md M187): GREP's first read on lane 2 gave CR LF,
     * "USER BREAK AT    2176B", CR LF and the @; GREP makes no 300B call (sintranx level-5 log). The
     * earlier "no USER BREAK" measurement was COS-CONN-TO-E02, which calls 300B SetEscapeHandling (MON at
     * 131107B, return 131110B) before its C-T: read, so its @ came from its own handler. AB typed, then ESCAPE (lane 2,
     * GREP, WSL laneB-keep/qgab): AB echoed, CR LF, the same line, CR LF, then the @. */
    mon_session()->moned_on = false;
    out_len = 0; out_text[0] = 0;
    in503_text = "AB\033"; in503_pos = 0;
    mon_file_table_set_console(&peek503_console);
    MonResult er = nd100_inbt0(&ctx, &c);
    while (er == MON_SUCCESS && !ctx.halt_requested && ctx.wait_requested && in503_text[in503_pos] != '\0') {
        er = nd100_inbt0(&ctx, &c);
    }
    check(er == MON_SUCCESS && ctx.halt_requested && ctx.program_ended &&
              strcmp(out_text, "AB\r\nUSER BREAK AT    2176B\r\n") == 0 && !mon_session()->moned_on,
          "ND-100 1B device 0: AB then ESCAPE, no 300B handler: AB, USER BREAK AT    2176B (lane 2, GREP)");
    memset(&ctx, 0, sizeof ctx);
    in503_text = "\033"; in503_pos = 0;
    out_len = 0; out_text[0] = 0;
    er = nd100_inbt0(&ctx, &c);
    check(er == MON_SUCCESS && ctx.halt_requested && ctx.program_ended &&
              strcmp(out_text, "\r\nUSER BREAK AT    2176B\r\n") == 0,
          "ND-100 1B device 0: ESCAPE as the first key, no 300B handler: USER BREAK AT    2176B (lane 2, GREP)");
    /* The whole end is written: lane 2 GREP and FONTLOAD gave "\r\nUSER BREAK AT    2176B\r\n@" with no CR LF
     * before the @ (silent lane P2-1, nd-lang docs/measurements/silent-rows-2026-12-23.md), so the host adds none. */
    check(mon_session()->last_error.end_tail_written,
          "ND-100 1B device 0: USER BREAK AT    2176B marks the end text written whole (lane 2 GREP, FONTLOAD)");
    /* ESCAPE while MONED reads, with a 300B handler on (nd-lang probe MPAC, lane 2,
     * docs/measurements/round22-lane2-2026-12-13.md section 6): the program went on at its handler with
     * A 4, T 4214B, X the handler, L 177777B and D 026125B - the return address into EDIT's loop that
     * ETCI keeps in D (NDInsight L07 carve S3CP-PARSER TCI-ETCI.md, 027127B COPY SL DD, called from
     * 026124B) - not the program's D; no stop, no end. */
    mon_session()->moned_on = false;
    mon_set_user_escape_handler(1, true, 044u);
    memset(&ctx, 0, sizeof ctx);
    in503_text = "AB"; in503_pos = 0;
    out_len = 0; out_text[0] = 0;
    mon_file_table_set_console(&peek503_console);
    er = nd100_inbt0(&ctx, &c);
    while (er == MON_SUCCESS && !ctx.halt_requested && !ctx.escape_to_handler && ctx.wait_requested &&
           in503_text[in503_pos] != '\0') {
        ctx.wait_requested = 0;
        er = nd100_inbt0(&ctx, &c);
    }
    check(er == MON_SUCCESS && !ctx.halt_requested && ctx.escape_to_handler && ctx.escape_p == 044u &&
              ctx.escape_a == 4u && ctx.escape_t == 04214u && ctx.escape_x == 044u && ctx.escape_l == 0177777u &&
              ctx.escape_set_d && ctx.escape_d == 026125u && !mon_session()->moned_on,
          "ND-100 1B device 0: ESCAPE with a 300B handler goes to the handler with D 026125B (lane 2, MPAC)");
    mon_set_user_escape_handler(1, false, 0u);
    memset(&ctx, 0, sizeof ctx);
    mon_file_table_set_console(&in503_console);
    mon_session()->moned_on = false;
    in503_text = ""; in503_pos = 0;
    check(nd100_inbt0(&ctx, &c) == MON_SUCCESS && ctx.wait_requested == 1,
          "ND-100 1B device 0: nothing typed, the next line is waited for");
    /* A line sent in one piece to a TYPED console while MONED reads (nd-lang BUGS.md P44): lane 2,
     * 110 characters and RETURN at COS-CONN-TO-E02's C-T: echoed all 110, then TOO LONG STRING, and
     * the program answered Illegal command (moned-keys-lane2-2026-12-09.md section 4): MONED takes
     * each byte as it comes, so the 72-byte type-ahead buffer (type-ahead-2026-12-09.md) never
     * fills. The 105th byte is cut (moned-long-line-escape-lane2-2026-12-10.md), so the program
     * gets the last 5 X and the CR. */
    static char burst[120];
    memset(burst, 'X', 110);
    strcpy(&burst[110], "\r");
    memset(want_echo, 'X', 110);
    strcpy(&want_echo[110], "\r\nTOO LONG STRING\r\n\r\n");
    mon_session()->moned_on = false;
    mon_tin_discard();
    out_len = 0; out_text[0] = 0;
    /* the program waits at C-T: (MONED begun) before the line is sent */
    in503_text = ""; in503_pos = 0;
    mon_file_table_set_console(&typed503_console);
    ok = nd100_inbt0(&ctx, &c) == MON_SUCCESS && ctx.wait_requested && mon_session()->moned_on;
    in503_text = burst; in503_pos = 0;
    static const uint16_t five[] = { 0330, 0330, 0330, 0330, 0330, 0215 };
    for (size_t k = 0; k < sizeof five / sizeof five[0]; k++) {
        ok &= nd100_inbt0(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && !ctx.wait_requested &&
              c.a == five[k];
    }
    check(ok && strcmp(out_text, want_echo) == 0 && in503_text[in503_pos] == 0,
          "ND-100 1B device 0: 110 X and RETURN typed at once all reach MONED, none lost to the 72-byte buffer (lane 2, P44)");
    mon_file_table_set_console(&in503_console);
    mon_session()->moned_on = false;
    mon_file_table_set_console(NULL);
    mon_set_command_buffer("");
    mon_terminal_state_reset();
}
/* 503B with break strategy 1: TBREAK (060-S3SECOM 026157B..026206B) lets ctrl-O, ctrl-P, ctrl-V,
 * ctrl-X and ctrl-Z through without breaking and sets bit 2 of DFLAG; the next character then
 * breaks whatever it is (026135B..026150B) and is not echoed (TECHO 026065B..026071B leaves
 * BRECHOFL alone while the bit is set). The lines of nd-lang probe G503C on lane 2
 * (moncall-503b-432b-327b-2026-12-01.md section 10), EchoStrat 0 unless said. */
static void test_503B_strategy_1_next_breaks(void) {
    static const char ctl[] = { 017, 020, 026, 030, 032 };
    char line[8], want[4], echo[4];
    mon_terminal_state_reset();
    in503_text = "A\017BCD\r"; in503_pos = 0;
    check(read_503B(1, 0, "A\017B", "A\017") && read_503B(1, 0, "CD\r", "CD\r"),
          "503B break 1: ctrl-O does not break, the next character breaks and is not echoed (G503C case 1)");
    in503_text = "A\001BCD\r"; in503_pos = 0;
    check(read_503B(1, 0, "A\001", "A\001") && read_503B(1, 0, "BCD\r", "BCD\r"),
          "503B break 1: ctrl-A breaks itself (G503C case 2)");
    for (int i = 1; i < 5; i++) {
        snprintf(line, sizeof line, "A%cBC\r", ctl[i]);
        snprintf(want, sizeof want, "A%cB", ctl[i]);
        snprintf(echo, sizeof echo, "A%c", ctl[i]);
        in503_text = line; in503_pos = 0;
        check(read_503B(1, 0, want, echo) && read_503B(1, 0, "C\r", "C\r"),
              "503B break 1: ctrl-P, ctrl-V, ctrl-X, ctrl-Z make the next character break (G503C cases 3 to 6)");
    }
    in503_text = "A\017\017BC\r"; in503_pos = 0;
    check(read_503B(1, 0, "A\017\017", "A\017") && read_503B(1, 0, "BC\r", "BC\r"),
          "503B break 1: a second ctrl-O is the next character and breaks (G503C case 8)");
    in503_text = "\017BC\r"; in503_pos = 0;
    check(read_503B(1, 0, "\017B", "\017") && read_503B(1, 0, "C\r", "C\r"),
          "503B break 1: ctrl-O first on the line (G503C case 10)");
    in503_text = "A\017BCD\r"; in503_pos = 0;
    check(read_503B(1, 5, "ACD\r", "A\a\aCD"),
          "503B break 1, echo 5: ctrl-O dropped, and the next character too: bit 15 of BRECHOFL "
          "stays set and a dropped character does not break (G503C case 11)");
    in503_text = "A\017BCD\r"; in503_pos = 0;
    check(read_503B(2, 0, "A\017", "A\017") && read_503B(2, 0, "BCD\r", "BCD\r"),
          "503B break 2: the rule is for table BRK1 only, ctrl-O breaks as BRK2 says (G503C case 12)");
    mon_terminal_state_reset();
}

/* A typed byte with bit 7 set through the terminal driver step. GETBIT (060-S3SECOM 026013B)
 * clears bit 7 before any table lookup, and the 8-bit paths of TECHO and TBREAK (026037B,
 * 026111B..026134B) are keyed on TINFO bit 5 (58BIT) and bit 6 (5UMOD), not on 336B function
 * 12B: on lane 2 after 336B function 12B (array 1 0) the comma came as 254B and did not break on
 * a user table with bit 7 set (nd-lang probe G503Z, moncall-503b-432b-327b-2026-12-01.md
 * section 2; ndmonlib BUGS.md M34). */
static void test_terminal_step_bit7(void) {
    static const uint32_t words[4] = { 0xFFFF0001u, 0x00000003u, 0, 0 };   /* -1 1 0 3 (G503Z) */
    BitTable128 t, ta;
    MonTermFlags f;
    MonTermChar r;
    bit_table_from_words(&t, words, 4);
    bit_table_clear(&ta);
    bit_table_set_bit(&ta, 0101);                                        /* A only */
    memset(&f, 0, sizeof f);
    r = mon_terminal_char_step(&f, BREAK_STRAT_LAST_USER, &t, ECHO_STRAT_ALL, NULL, true, 0254);
    check(!r.brk && !r.drop && r.echo,
          "terminal step: 254B after 336B function 12B, table bit 7 set: kept, no break (G503Z)");
    memset(&f, 0, sizeof f);
    r = mon_terminal_char_step(&f, BREAK_STRAT_LAST_USER, &ta, ECHO_STRAT_ALL, NULL, true, 0301);
    check(r.brk, "terminal step: GETBIT clears bit 7, 301B breaks on a table with A (026013B)");
    memset(&f, 0, sizeof f);
    f.tinfo = TERM_TINFO_8BIT;
    r = mon_terminal_char_step(&f, BREAK_STRAT_LAST_USER, &ta, ECHO_STRAT_ALL, NULL, false, 0301);
    check(r.drop && !r.brk && !r.echo, "terminal step: 58BIT without 5UMOD refuses 301B (026121B)");
    memset(&f, 0, sizeof f);
    f.tinfo = TERM_TINFO_8BIT | TERM_TINFO_UMOD;
    r = mon_terminal_char_step(&f, BREAK_STRAT_NONE, NULL, ECHO_STRAT_ALL, NULL, false, 0302);
    check(!r.brk && !r.drop && !r.echo,
          "terminal step: 58BIT and 5UMOD, no table: no break, no echo (026126B, 026044B)");
    memset(&f, 0, sizeof f);
    f.tinfo = TERM_TINFO_8BIT | TERM_TINFO_UMOD;
    r = mon_terminal_char_step(&f, BREAK_STRAT_CONTROL, NULL, ECHO_STRAT_ALL, NULL, false, 0302);
    check(r.brk && !r.drop, "terminal step: 58BIT and 5UMOD with a table: 302B breaks (026130B)");
}

/* 503B sets the terminal's own break and echo tables (NINST, 026-S3IMPIT 141360B..141512B):
 * -1 none, 0 to 8 a table, and 9 or more, or a negative value other than -1, keeps the table the
 * terminal had. The lines of nd-lang probes G503S and G503K on lane 2
 * (moncall-503b-432b-327b-2026-12-01.md section 11). */
static void test_503B_keeps_the_terminal_table(void) {
    uint32_t bt[4] = { 0, 0, 0, 0 };
    mon_terminal_state_reset();
    in503_text = "Ab1 ,.;:-+/CD\rAb1 ,.;:-+/CD\r"; in503_pos = 0;
    check(read_503B(1, 0, "Ab1 ,.;:-+/CD\r", "Ab1 ,.;:-+/CD\r")
              && read_503B(9, 0, "Ab1 ,.;:-+/CD\r", "Ab1 ,.;:-+/CD\r"),
          "503B break 9 after a read with 1: the whole line (G503S case 21)");
    in503_text = "AB"; in503_pos = 0;
    check(read_503B(0, 0, "A", "A") && read_503B(9, 0, "B", "B"),
          "503B break 9 after a read with 0: one byte (G503S case 22)");
    mon_set_break_strategy(1, 0, bt, 64);
    in503_text = "AB\r"; in503_pos = 0;
    check(read_503B(9, 0, "A", "A") && read_503B(1, 0, "B\r", "B\r"),
          "503B break 9 after 4B SetBreak 0: one byte (G503K K1)");
    in503_text = "FG\r"; in503_pos = 0;
    check(read_503B(9, 0, "FG\r", "FG\r"), "503B break 9 after a read with 1: the whole line (G503K K4)");
    in503_text = "UV\rWX\r"; in503_pos = 0;
    check(read_503B(10, 0, "UV\r", "UV\r") && read_503B(-2, 0, "WX\r", "WX\r"),
          "503B break 10 and -2 keep the table too (G503K K8, K9)");
    in503_text = "Ab,\rCd,\r"; in503_pos = 0;
    check(read_503B(1, 6, "A\r", "A\a\a") && read_503B(1, 9, "C\r", "C\a\a"),
          "503B echo 9 keeps echo table 6: d and the comma dropped (G503K K10, K11)");
    mon_terminal_state_reset();
}

/* One ND-100 call with T, A and D as given; the registers after it in *c. */
static MonResult fl_call(MonContext* ctx, MonNd100* c, uint16_t mon, uint16_t t, uint16_t a, uint16_t d) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->t = t; c->a = a; c->d = d;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* 120B from an ND-100 program, list at 3000B (file, wait flag, buffer 4000B, block, count). */
static MonResult fl_120(MonContext* ctx, MonNd100* c, uint16_t fno, uint16_t block, uint16_t words) {
    static const uint16_t list[] = { 03010, 03011, 04000, 03012, 03013 };
    for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
    m50_mem[03010] = fno; m50_mem[03011] = 0; m50_mem[03012] = block;
    m50_mem[03013] = words; m50_mem[03014] = 0;
    return fl_call(ctx, c, 0120, 0, 03000, 0);
}

/* The byte count after a 120B that writes at the byte pointer (block -1): it becomes the end of
 * the write, also when the file had more bytes. nd-lang probes FLD and FLG on lane 2
 * (docs/measurements/file-last-page-lane2-2026-12-14.md section 2): on the scratch file 100B
 * with 69632 bytes, 74B to 0, then 120B of 35B words (58 bytes) at block 0 left 62B at 69632
 * (FLD 07), at block -1 gave 62B 72B and 75B 72B (FLG 07, 10), and the next program found 72B
 * (FLC). CC-100-A writes its text to 100B so (round 10 log, call #103) and CC-COM-100 reads the
 * count with 62B. A write at the pointer that starts after byte 0 and ends before the count was
 * not measured: the program stops by name. */
static void test_nd100_120B_at_pointer_sets_end(void) {
    MonContext ctx; MonNd100 c;
    printf("== 120B at the byte pointer sets the byte count (FLD, FLG, lane 2) ==\n");
    const uint16_t f = (uint16_t)(nd100_open(&ctx, &c, "\"FLG-A\"'", "DATA'", 2) == MON_SUCCESS ? c.a : 0);
    check(f >= 0100, "50B FLG-A, access 2");
    for (uint16_t w = 0; w < 0400; w++) m50_mem[04000 + w] = 052501;
    int ok = 1;
    for (uint16_t b = 0; b < 8; b++) ok &= fl_120(&ctx, &c, f, b, 0400) == MON_SUCCESS && c.a == 0;
    check(ok, "120B blocks 0 to 7, 400B words: 4096 bytes");
    check(fl_call(&ctx, &c, 062, f, 0, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 010000,
          "62B: 0 10000B");
    for (uint16_t w = 0; w < 040; w++) m50_mem[04000 + w] = 041102;
    check(fl_call(&ctx, &c, 074, f, 0, 0) == MON_SUCCESS, "74B to 0 0");
    check(fl_120(&ctx, &c, f, 0, 035) == MON_SUCCESS && c.a == 0, "120B block 0, 35B words: A 0");
    check(fl_call(&ctx, &c, 062, f, 0, 0) == MON_SUCCESS && c.a == 0 && c.d == 010000,
          "62B after a write at block 0: the count is kept, 0 10000B (FLD 07)");
    check(fl_call(&ctx, &c, 074, f, 0, 0) == MON_SUCCESS, "74B to 0 0 again");
    check(fl_120(&ctx, &c, f, 0177777, 035) == MON_SUCCESS && c.a == 0, "120B block -1, 35B words: A 0");
    check(fl_call(&ctx, &c, 062, f, 0, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 072,
          "62B after a write at the pointer: 0 72B, the end of the write (FLG 07)");
    check(fl_call(&ctx, &c, 075, f, 07777, 07777) == MON_SUCCESS && c.a == 0 && c.d == 072,
          "75B: 0 72B (FLG 10)");
    check(fl_call(&ctx, &c, 074, f, 0, 010) == MON_SUCCESS, "74B to 0 10B");
    check(fl_120(&ctx, &c, f, 0177777, 2) == MON_ERROR && ctx.halt_requested,
          "120B at the pointer from byte 10B ending before the count (not measured): stops by name");
    mon_file_close(f);
}

static void test_503B_as_sintran(void) {
    MonContext ctx;
    uint32_t fno;
    printf("== 503B InputString (probe G503) ==\n");
    fno = open_217("\"G503-A\"", 0);
    check(fno >= 0100, "a file open for sequential write");
    for (int32_t s = 1; s <= 6; s++) {
        check(call_503B(&ctx, fno, s, 0) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NUMBER_RANGE &&
                  !ctx.halt_requested && mock_read_word(NULL, 0x308) == 0175252u,
              "503B on a file open for write: 127B, nothing written (G503)");
    }
    mon_file_close((int)fno);
    test_terminal_step_bit7();
    test_503B_strategies_3_to_6();
    test_nd100_device0_line_reader();
    test_nd100_167B();
    test_nd100_70B_questions();
    test_nd100_round31();
    test_nd100_70B_release_directory_asks();
    test_nd100_70B_notis_id_files();
    test_nd100_msed();
    test_nd100_monb1_round1();
    test_nd100_120B_at_pointer_sets_end();
    test_503B_strategy_1_next_breaks();
    test_503B_keeps_the_terminal_table();
}

/* The second TERMINAL file number as SINTRAN III VSX/500 L answered nd-lang probes G5T2 and
 * G5TN on lane 2: TERMINAL opened twice gives 1, then 130B. On 130B 2B writes to the terminal,
 * 45B answers as for file 1 (114054B, status 3, file number 1), 263B IOFlag 0 type 1 DevAttr 5B,
 * 120B gives 174B with NoOfBytes kept; after 43B on 130B, 2B gives 123B and 45B 002B. */
static MonResult call_gtypr_45B(MonContext* ctx, uint32_t unit);
static MonResult call_120B(MonContext* ctx, uint32_t fno, uint32_t n) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, fno);
    mock_write_word(NULL, 0x304, 0);
    mock_write_word(NULL, 0x308, 0xFFFFFFFFu);
    mock_write_word(NULL, 0x30C, n);
    ctx->arg_count = 5;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x400;
    ctx->arg_addresses[3] = 0x308;
    ctx->arg_addresses[4] = 0x30C;
    ctx->mon_number = 0120u;
    return mon_dispatch(ctx);
}
static void test_second_terminal_number(void) {
    MonContext ctx;
    printf("== the second TERMINAL number 130B (probes G5T2, G5TN) ==\n");
    check(mon_file_open("TERMINAL", "SYMB", 2) == 1, "TERMINAL: file 1");
    check(mon_file_open("TERMINAL", "SYMB", 2) == 0130, "TERMINAL again: 130B");
    check(call_outbt(&ctx, 0130, 'X') == MON_SUCCESS && !ctx.error_flag,
          "2B on 130B: normal return (G5TN case 3)");
    check(call_gtypr_45B(&ctx, 0130) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0114054u &&
              mock_read_word(NULL, 0x308) == 3u && mock_read_word(NULL, 0x30C) == 1u,
          "45B on 130B: 114054B, status 3, file number 1 (G5TN cases 5 to 7)");
    check(call_263B(&ctx, 0130, 0) == MON_SUCCESS && !ctx.error_flag && got_263B(1, 05),
          "263B on 130B IOFlag 0: type 1, DevAttr 5B (G5T2)");
    check(call_263B(&ctx, 0130, 1) == MON_ERROR && ctx.halt_requested,
          "263B on 130B IOFlag 1: not measured, stops by name");
    check(call_120B(&ctx, 0130, 5) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              !ctx.halt_requested && mock_read_word(NULL, 0x30C) == 5u,
          "120B on 130B: 174B, NoOfBytes left at 5 (G5TN case 11)");
    memset(&mock_mem[0x400], 0, 8);
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 0130);
    mock_write_word(NULL, 0x304, 0);
    mock_write_word(NULL, 0x308, 0xFFFFFFFFu);
    mock_write_word(NULL, 0x30C, 5);
    ctx.arg_count = 5;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x400;
    ctx.arg_addresses[3] = 0x308;
    ctx.arg_addresses[4] = 0x30C;
    ctx.mon_number = 0117u;
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER &&
              !ctx.halt_requested && mock_read_word(NULL, 0x30C) == 5u && mock_mem[0x400] == 0,
          "117B on 130B: 174B, NoOfBytes left at 5, nothing read (G5TI case 5)");
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 0130);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 043u;
    check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.error_flag, "43B on 130B: normal (G5TN case 12)");
    check(call_outbt(&ctx, 0130, 'Z') == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_SEQ_WRITE,
          "2B on 130B after the close: 123B (G5TN case 13)");
    check(call_gtypr_45B(&ctx, 0130) == MON_ERROR && ctx.error_code == MON_ERR_BAD_FILE_NUMBER,
          "45B on 130B after the close: 002B (G5TN case 14)");
    mon_file_table_close_all_but_scratch(NULL);
}

/* 220B DirectOpen as SINTRAN III VSX/500 L answered nd-lang probe G220 (user LANE2): the same
 * as 50B. 327B function 2 on an open disk file, called directly (call 0xf80000d7 with the three
 * arguments, as this context gives them; nd-lang probe G327W, lane 2, 2026-12-23): the normal return,
 * W1 0, BlockSize 400B written; on the terminal 133B, BlockSize kept. Through MONITOR_CALL (probe
 * G327) the PLANC variable kept -7: the package does not hand the variable itself to SINTRAN. */
static MonResult call_327B_2(MonContext* ctx, uint32_t fno) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, 2);
    mock_write_word(NULL, 0x304, fno);
    mock_write_word(NULL, 0x308, (uint32_t)-7);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->mon_number = 0327u;
    return mon_dispatch(ctx);
}
static void test_g220_g327_as_sintran(void) {
    MonContext ctx;
    uint32_t f1, f2;
    printf("== 220B DirectOpen (probe G220), 327B function 2 (probe G327) ==\n");
    f1 = open_217("\"G220-A\"", 2);
    check(f1 >= 0100, "a file G220-A is made");
    mon_file_close((int)f1);
    check(call_open_mon(&ctx, 144u, 0, 1, "G220-A", "DATA") == MON_SUCCESS && !ctx.halt_requested,
          "220B G220-A:DATA access 1: normal return (G220 case 1)");
    f1 = mock_read_word(NULL, 0x100);
    check(f1 >= 0100, "220B gave a file number (101B on lane 2)");
    check(call_open_mon(&ctx, 144u, 0, 1, "G220-A", "DATA") == MON_SUCCESS,
          "220B the same file again with access 1: a second number (G220 case 7)");
    f2 = mock_read_word(NULL, 0x100);
    check(f2 >= 0100 && f2 != f1, "the second open has another number (102B on lane 2)");
    check(call_327B_2(&ctx, f1) == MON_SUCCESS && !ctx.error_flag &&
              mock_read_word(NULL, 0x308) == 0400u,
          "327B function 2 on an open disk file, direct call: normal, BlockSize 400B (G327W cases 1 and 2)");
    mon_file_close((int)f2);
    mon_file_close((int)f1);
    check(call_327B_2(&ctx, 1) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE &&
              mock_read_word(NULL, 0x308) == (uint32_t)-7,
          "327B function 2 on the terminal: 133B, BlockSize kept (G327 and G327W case 3)");
    check(call_327B_2(&ctx, 0110) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN &&
              mock_read_word(NULL, 0x308) == (uint32_t)-7,
          "327B function 2 on 110B, not open: 132B, BlockSize not written (G32B)");
    {
        /* G32C on lane 2: every number below 100B; 133B where SINTRAN's LOGPH table has a
         * datafield (read live: 1 2 3 7 17B 44B-47B 52B-77B), 132B elsewhere, BlockSize kept. */
        bool all = true;
        for (uint32_t n = 0; n < 0100u; n++) {
            bool dev = n == 1 || n == 2 || n == 3 || n == 7 || n == 017 || (n >= 044 && n <= 047) || n >= 052;
            all = all && call_327B_2(&ctx, n) == MON_ERROR && !ctx.halt_requested
                  && ctx.error_code == (dev ? MON_ERR_NOT_MASS_STORAGE : MON_ERR_FILE_NOT_OPEN)
                  && mock_read_word(NULL, 0x308) == (uint32_t)-7;
        }
        check(all, "327B function 2 below 100B: 133B on the logical devices, 132B on the rest (G32C)");
    }
    check(call_open_mon(&ctx, 144u, 0, 1, "NOSUCHX", "DATA") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "220B NOSUCHX:DATA: 056B (G220 case 3)");
    check(call_open_mon(&ctx, 144u, 0, 2, "TERMINAL", "SYMB") == MON_SUCCESS &&
              mock_read_word(NULL, 0x100) == 1u,
          "220B TERMINAL: file 1 (G220 case 4)");
    mon_file_table_close_all_but_scratch(NULL);
}

/* 334B GetErrorMessage as SINTRAN III VSX/500 L answered nd-lang probes G334 and G33A on lane 2:
 * the text 64B prints, ERROR CODE OUTSIDE RANGE without the number for a number with no text of
 * its own and for 0, 400B and 177777B, an apostrophe after it, the normal return; bytes after
 * the apostrophe are not written by ndmonlib (BUGS.md M30). */
static MonResult call_334B(MonContext* ctx, uint32_t no) {
    init_ctx(ctx);
    memset(&mock_mem[0x400], '+', 128);
    mock_write_word(NULL, 0x300, no);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x400;
    ctx->mon_number = 0334u;
    return mon_dispatch(ctx);
}
static int got_334B(const char* text) {
    size_t n = strlen(text);
    return memcmp(&mock_mem[0x400], text, n) == 0 && mock_mem[0x400 + n] == '\'' &&
           mock_mem[0x400 + n + 1] == '+' && mock_mem[0x400 + 127] == '+';
}
/* 400B ErrorReturn (probe G400): the program ends, nothing printed */
static void test_400B_ends_program(void) {
    MonContext ctx;
    printf("== 400B ErrorReturn (probe G400) ==\n");
    init_ctx(&ctx);
    ctx.arg_count = 0;
    ctx.mon_number = 0400u;
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.halt_requested && ctx.program_ended,
          "400B: the program ends as at 0B (G400)");
}

static void test_334B_as_sintran(void) {
    MonContext ctx;
    printf("== 334B GetErrorMessage (probes G334, G33A) ==\n");
    check(call_334B(&ctx, 056) == MON_SUCCESS && !ctx.error_flag && got_334B("NO SUCH FILE NAME"),
          "334B 56B: NO SUCH FILE NAME' (G334 case 1)");
    check(call_334B(&ctx, 0132) == MON_SUCCESS && got_334B("NO FILE OPEN WITH THIS NUMBER"),
          "334B 132B: NO FILE OPEN WITH THIS NUMBER' (G334 case 4)");
    check(call_334B(&ctx, 0331) == MON_SUCCESS &&
              got_334B("PLEASE TERMINATE CURRENT SERVICE BEFORE REQUESTING NEW SERVICE"),
          "334B 331B: the longest text, 63 bytes with the apostrophe (G33A)");
    check(call_334B(&ctx, 1) == MON_SUCCESS && got_334B("ERROR CODE OUTSIDE RANGE"),
          "334B 1: ERROR CODE OUTSIDE RANGE' without the number (G33A)");
    check(call_334B(&ctx, 0) == MON_SUCCESS && got_334B("ERROR CODE OUTSIDE RANGE"),
          "334B 0: ERROR CODE OUTSIDE RANGE' (G33A)");
    check(call_334B(&ctx, 0400) == MON_SUCCESS && got_334B("ERROR CODE OUTSIDE RANGE"),
          "334B 400B: ERROR CODE OUTSIDE RANGE' (G33A)");
    check(call_334B(&ctx, 0177777) == MON_SUCCESS && got_334B("ERROR CODE OUTSIDE RANGE"),
          "334B 177777B: ERROR CODE OUTSIDE RANGE' (G33A)");
    static const struct { uint32_t no; const char* text; } nd500[] = {
        {0401, "ERROR CODE OUTSIDE RANGE"}, {04000, "ERROR CODE OUTSIDE RANGE"}, {010000, "ERROR CODE OUTSIDE RANGE"},
        {01000, "ND-500(0) error:  ND-500(0) open file table is full"},
        {01001, "ND-500(0) error:  File is neither contiguous nor magnetic tape"},
        {07643, "ND-500(0) trap:   Instruction sequence error"},
        {07644, "ND-500(0) trap:   Protect violation"},
        {07645, "ND-500(0) trap:   Trap handler missing"},
    };
    for (size_t k = 0; k < sizeof nd500 / sizeof nd500[0]; k++) {
        char what[96];
        snprintf(what, sizeof what, "334B %oB: %s' (G33D, G33E)", (unsigned)nd500[k].no, nd500[k].text);
        check(call_334B(&ctx, nd500[k].no) == MON_SUCCESS && !ctx.error_flag && got_334B(nd500[k].text), what);
    }
    check(call_334B(&ctx, 01002) == MON_ERROR && ctx.halt_requested && mock_mem[0x400] == '+',
          "334B 1002B: not measured, stops by name, nothing written");
}

/* M8: 143B ExecutionInfo gives the owner's directory and user index from
 * USERS.JSON in the root, as SINTRAN III gives the ones of the user file
 * (probe MC31: M8C, slot [013] -> 0 1 1 11); no entry for the user stops the call by name. */
static void test_executioninfo_143B_user_index_M8(void) {
    MonContext ctx;
    char path[1024];
    FILE* f;
    printf("== M8: 143B ExecutionInfo, the user index of the user file ==\n");
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, root);
    unlink(path);
    init_ctx(&ctx);
    memset(mock_mem, 0x23, sizeof(mock_mem));
    ctx.arg_count = 4;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.arg_addresses[3] = 0x30C;
    ctx.mon_number = 99u;                       /* 143B */
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested || ctx.break_requested, "143B: no list -> stopped by name");
    check(mock_mem[0x300] == 0x23, "143B: no list -> nothing written");

    f = fopen(path, "w");
    if (!f) { check(0, "the list can be made"); return; }
    /* TESTUSER stands for M8C of MC31, slot 13B = 11 */
    fputs("{ \"users\": [\n"
          "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
          "  { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 9 },\n"
          "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 }\n"
          "] }\n", f);
    fclose(f);
    init_ctx(&ctx);
    memset(mock_mem, 0x23, sizeof(mock_mem));
    ctx.arg_count = 4;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.arg_addresses[3] = 0x30C;
    ctx.mon_number = 99u;
    check(mon_dispatch(&ctx) == MON_SUCCESS, "143B: listed user -> success");
    check(mock_read_word(NULL, 0x300) == 0u && mock_read_word(NULL, 0x304) == 1u &&
          mock_read_word(NULL, 0x308) == 1u && mock_read_word(NULL, 0x30C) == 11u,
          "143B: 0 1 1 11, as SINTRAN III for M8C");
    {
        /* ND-100: A the mode, T the input, D the output, X the index, back at P+1 (M143, MONP1) */
        MonNd100 c;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 01111; c.d = 02222; c.t = 03333; c.x = 04444;
        init_ctx(&ctx);
        ctx.mon_number = 0143;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 0 && c.a == 0 && c.t == 1 && c.d == 1 &&
                  c.x == 11u,
              "ND-100 143B: A 0, T 1, D 1, X the index, back at P+1");
    }
    {
        /* 13B from an ND-100 program (nd-lang probe MONPH): T 1 skips; 0, 777B, 100B give 002B */
        static const struct { uint16_t t; int ok; } k13[] = { {1, 1}, {0, 0}, {0777, 0}, {0100, 0} };
        for (size_t k = 0; k < sizeof k13 / sizeof k13[0]; k++) {
            MonNd100 c;
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.t = k13[k].t; c.d = 02222; c.x = 04444;
            init_ctx(&ctx);
            ctx.mon_number = 013;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            check(k13[k].ok ? (r == MON_SUCCESS && c.skip == 1)
                            : (r == MON_ERROR && c.skip == 0 && c.a == 02),
                  "ND-100 13B: T 1 skip; T 0, 777B, 100B 002B at P+1 (MONPH 01 to 04)");
            check(c.d == 02222 && c.x == 04444 && c.t == k13[k].t, "ND-100 13B: D, T, X as loaded (MONPH)");
        }
    }

    mon_config_set_current_user("NOBODY");
    init_ctx(&ctx);
    ctx.arg_count = 4;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.arg_addresses[3] = 0x30C;
    ctx.mon_number = 99u;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested || ctx.break_requested, "143B: a user not in the list -> stopped");
    mon_config_set_current_user("TESTUSER");
    unlink(path);
}

/* M8: 144B functions other than 0 stop by name, with nothing written; 327B functions
 * 1, 2 and 4 as measured (probe MC31); 100B 1013B. */
static void test_devicefunction_144B_fsmty_327B_100B_M8(void) {
    static const uint32_t funcs[2] = { 11u, 16u };           /* 13B, 20B (function 1: G144W test) */
    MonContext ctx;
    uint32_t fno;
    char path[1024];
    FILE* f;
    int k;
    printf("== M8: 144B functions other than 0, 327B functions 1 2 4, 100B ==\n");
    host_path_of(path, sizeof(path), "M8D.DATA");
    f = fopen(path, "wb");
    if (!f) { check(0, "the test file can be made"); return; }
    for (k = 0; k < 8192; k++) fputc((k * 7 + k / 256) & 0xFF, f);
    fclose(f);
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "M8D", "DATA") != MON_SUCCESS) {
        check(0, "the file opens");
        unlink(path);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    for (k = 0; k < 2; k++) {
        init_ctx(&ctx);
        memset(&mock_mem[0x800], 35, 1024);
        mock_write_word(NULL, 0x300, funcs[k]);
        mock_write_word(NULL, 0x308, fno);
        mock_write_word(NULL, 0x30C, 1024u);
        mock_write_word(NULL, 0x310, 3u);
        ctx.arg_count = 5;
        ctx.arg_addresses[0] = 0x300;
        ctx.arg_addresses[1] = 0x800;
        ctx.arg_addresses[2] = 0x308;
        ctx.arg_addresses[3] = 0x30C;
        ctx.arg_addresses[4] = 0x310;
        ctx.mon_number = 100u;                  /* 144B */
        (void)mon_dispatch(&ctx);
        check(ctx.halt_requested || ctx.break_requested, "144B function 13B, 20B: stopped by name");
        check(mock_mem[0x800] == 35 && mock_mem[0x800 + 1023] == 35, "144B: buffer not written");
    }

    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, fno);
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.mon_number = 215u;                      /* 327B */
    check(mon_dispatch(&ctx) == MON_SUCCESS, "327B function 1 on an open disk file: success");

    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 2u);
    mock_write_word(NULL, 0x304, 1u);
    mock_write_word(NULL, 0x308, (uint32_t)-7);
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.mon_number = 215u;
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE,
          "327B function 2 on the terminal: 133B");

    init_ctx(&ctx);
    mock_write_word(NULL, 0x304, fno);
    ctx.mon_number = 215u;
    ctx.arg_count = 3;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    mock_write_word(NULL, 0x308, (uint32_t)-7);
    /* The arguments as a direct call gives them: SINTRAN III wrote 400B there (nd-lang G327W, lane 2,
     * 2026-12-23). MC31 (ND-100, the value in A) and G327 (MONITOR_CALL, which does not hand SINTRAN
     * the variable itself) saw their own -7 kept; that is not this form. */
    check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested &&
              mock_read_word(NULL, 0x308) == 0400u,
          "327B function 2 on a disk file, direct call: normal return, 400B written (G327W)");

    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 4u);
    ctx.mon_number = 215u;
    ctx.arg_count = 5;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x308;
    ctx.arg_addresses[3] = 0x30C;
    ctx.arg_addresses[4] = 0x310;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested || ctx.break_requested, "327B function 4: stopped by name");

    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 6u);
    ctx.mon_number = 215u;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x300;
    ctx.arg_addresses[1] = 0x304;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested || ctx.break_requested, "327B function 6: stopped by name");

    mon_file_close((int)fno);
    unlink(path);

    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 0u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 64u;                       /* 100B */
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_ND500_ILLEGAL_MON_CALL,
          "100B from the ND-500: 1013B");
}


/* 144B function 0 on an open disk file, as SINTRAN III gave it to PLANC-500 (probes MC33,
 * MC34, MC35, lane 2): a byte count in DeviceParam1, DeviceParam2 an output that gets it,
 * the byte pointer moved on by a good read; 1005B for an odd count, 126B on a sequential
 * open, 3B at the end, 22B past the end with the bytes there written. */
static MonResult call_144B_read(MonContext* ctx, uint32_t fno, uint32_t p1, uint32_t p2) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, 0u);
    mock_write_word(NULL, 0x308, fno);
    mock_write_word(NULL, 0x30C, p1);
    mock_write_word(NULL, 0x310, p2);
    ctx->arg_count = 5;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x800;
    ctx->arg_addresses[2] = 0x308;
    ctx->arg_addresses[3] = 0x30C;
    ctx->arg_addresses[4] = 0x310;
    ctx->mon_number = 100u;                     /* 144B */
    return mon_dispatch(ctx);
}

static void call_74B(MonContext* ctx, uint32_t fno, uint32_t bp) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x320, fno);
    mock_write_word(NULL, 0x324, bp);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x320;
    ctx->arg_addresses[1] = 0x324;
    ctx->mon_number = 60u;                      /* 74B */
    (void)mon_dispatch(ctx);
}

static uint8_t m8d_byte(int k) { return (uint8_t)((k * 7 + k / 256) & 0xFF); }

static void test_devicefunction_144B_read_M8(void) {
    MonContext ctx;
    uint32_t fno;
    char path[1024];
    FILE* f;
    int k;
    int same;
    printf("== M8: 144B function 0 on an open disk file, as SINTRAN III ==\n");
    host_path_of(path, sizeof(path), "M8D.DATA");
    f = fopen(path, "wb");
    if (!f) { check(0, "the test file can be made"); return; }
    for (k = 0; k < 8192; k++) fputc(m8d_byte(k), f);
    fclose(f);

    if (call_open(&ctx, 0, ACCESS_RAND_READ, "M8D", "DATA") != MON_SUCCESS) {
        check(0, "the file opens with access 3");
        unlink(path);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    call_74B(&ctx, fno, 0u);

    memset(&mock_mem[0x800], 35, 64);
    check(call_144B_read(&ctx, fno, 5u, 99u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTECOUNT,
          "144B 5 bytes: 1005B");
    check(mock_read_word(NULL, 0x310) == 99u && mock_mem[0x800] == 35,
          "144B 5 bytes: DeviceParam2 and the buffer left alone");

    check(call_144B_read(&ctx, fno, 6u, 0u) == MON_SUCCESS, "144B 6 bytes: success");
    same = 1;
    for (k = 0; k < 6; k++) same &= mock_mem[0x800 + k] == m8d_byte(k);
    check(same && mock_mem[0x806] == 35, "144B 6 bytes: bytes 0-5, byte 6 of the buffer left");
    check(mock_read_word(NULL, 0x310) == 6u, "144B: DeviceParam2 gets the byte count");

    memset(&mock_mem[0x800], 35, 64);
    check(call_144B_read(&ctx, fno, 6u, 0u) == MON_SUCCESS, "144B 6 more bytes: success");
    same = 1;
    for (k = 0; k < 6; k++) same &= mock_mem[0x800 + k] == m8d_byte(6 + k);
    check(same, "144B: the byte pointer moved on, bytes 6-11");

    call_74B(&ctx, fno, 8180u);
    memset(&mock_mem[0x800], 35, 128);
    check(call_144B_read(&ctx, fno, 100u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_NO_SUCH_PAGE,
          "144B 100 bytes from 8180 of 8192: 22B");
    same = 1;
    for (k = 0; k < 12; k++) same &= mock_mem[0x800 + k] == m8d_byte(8180 + k);
    check(same && mock_mem[0x800 + 12] == 35 && mock_read_word(NULL, 0x310) == 100u,
          "144B past the end: the 12 bytes there written, DeviceParam2 100");
    memset(&mock_mem[0x800], 35, 64);
    check(call_144B_read(&ctx, fno, 10u, 0u) == MON_SUCCESS, "144B 10 bytes after it: success");
    check(mock_mem[0x800] == m8d_byte(8180), "144B past the end: the byte pointer stayed");

    call_74B(&ctx, fno, 8192u);
    memset(&mock_mem[0x800], 35, 64);
    check(call_144B_read(&ctx, fno, 10u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_END_OF_FILE,
          "144B at the end: 3B");
    check(mock_mem[0x800] == 35 && mock_read_word(NULL, 0x310) == 10u,
          "144B at the end: nothing written, DeviceParam2 10");

    check(call_144B_read(&ctx, fno, 0u, 0u) == MON_ERROR && (ctx.halt_requested || ctx.break_requested),
          "144B 0 bytes: stopped by name (not measured)");
    mon_file_close((int)fno);

    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "M8D", "DATA") != MON_SUCCESS) {
        check(0, "the file opens with access 1");
        unlink(path);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    memset(&mock_mem[0x800], 35, 64);
    check(call_144B_read(&ctx, fno, 6u, 0u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_RAND_READ,
          "144B on access 1: 126B");
    check(mock_mem[0x800] == 35 && mock_read_word(NULL, 0x310) == 6u,
          "144B on access 1: nothing written, DeviceParam2 6");
    mon_file_close((int)fno);

    if (call_open(&ctx, 0, ACCESS_SEQ_RDWR, "M8D", "DATA") == MON_SUCCESS) {
        fno = mock_read_word(NULL, 0x100);
        (void)call_144B_read(&ctx, fno, 6u, 0u);
        check(ctx.halt_requested || ctx.break_requested, "144B on access 4: stopped by name");
        mon_file_close((int)fno);
    }
    unlink(path);
}


/* 144B function 1 (Write-Record) on an open disk file, 62B and 75B from the ND-500, as SINTRAN
 * III VSX/500 L gave them to nd-lang probe G144W on lane 2 (MONITOR_CALL(144B, 1, buf(0), fno,
 * p1, q), q set to 12345 before each call). */
static MonResult call_144B_fn(MonContext* ctx, uint32_t fn, uint32_t fno, uint32_t p1) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x300, fn);
    mock_write_word(NULL, 0x308, fno);
    mock_write_word(NULL, 0x30C, p1);
    mock_write_word(NULL, 0x310, 12345u);
    ctx->arg_count = 5;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x800;
    ctx->arg_addresses[2] = 0x308;
    ctx->arg_addresses[3] = 0x30C;
    ctx->arg_addresses[4] = 0x310;
    ctx->mon_number = 100u;                     /* 144B */
    return mon_dispatch(ctx);
}

/* 75B (byte pointer) or 62B (bytes in file) of an open file from the ND-500; -1 on an error */
static int64_t call_ptr_or_size(MonContext* ctx, uint32_t mon, uint32_t fno) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x330, fno);
    mock_write_word(NULL, 0x334, 0xFFFFFFFEu);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x330;
    ctx->arg_addresses[1] = 0x334;
    ctx->mon_number = mon;
    if (mon_dispatch(ctx) != MON_SUCCESS) return -1;
    return (int64_t)mock_read_word(NULL, 0x334);
}
#define PTR_75B(c, f)  call_ptr_or_size((c), 61u, (f))
#define SIZE_62B(c, f) call_ptr_or_size((c), 50u, (f))

static void call_73B_nd500(MonContext* ctx, uint32_t fno, uint32_t mbp) {
    init_ctx(ctx);
    mock_write_word(NULL, 0x340, fno);
    mock_write_word(NULL, 0x344, mbp);
    ctx->arg_count = 2;
    ctx->arg_addresses[0] = 0x340;
    ctx->arg_addresses[1] = 0x344;
    ctx->mon_number = 59u;                      /* 73B */
    (void)mon_dispatch(ctx);
}

static uint8_t g144w_byte(int k) { return (uint8_t)((k % 200) + 33); }

static void test_devicefunction_144B_write_G144W(void) {
    MonContext ctx;
    uint32_t fno;
    char path[1024], path2[1024];
    FILE* f;
    int k, same;
    static const uint8_t want30[30] = { 33, 34, 65, 65, 37, 38, 33, 34, 35, 36, 37, 38 };
    printf("== G144W: 144B function 1 on an open disk file, 62B and 75B, as SINTRAN III ==\n");
    host_path_of(path, sizeof(path), "G144B.DATA");
    f = fopen(path, "wb");
    if (!f) { check(0, "the test file can be made"); return; }
    fclose(f);
    if (call_open(&ctx, 0, ACCESS_RAND_RDWR, "G144B", "DATA") != MON_SUCCESS) {
        check(0, "the file opens with access 2");
        unlink(path);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    for (k = 0; k < 2048; k++) mock_mem[0x800 + k] = g144w_byte(k);
    check(PTR_75B(&ctx, fno) == 0 && SIZE_62B(&ctx, fno) == 0, "G144W 20: just opened, pointer 0, size 0");

    check(call_144B_fn(&ctx, 1u, fno, 6u) == MON_SUCCESS, "G144W 21: 6 bytes written");
    check(mock_read_word(NULL, 0x310) == 12345u, "G144W 21: DeviceParam2 not written");
    check(PTR_75B(&ctx, fno) == 6 && SIZE_62B(&ctx, fno) == 6, "G144W 21: pointer 6, size 6");
    check(call_144B_fn(&ctx, 1u, fno, 6u) == MON_SUCCESS, "G144W 22: 6 more");
    check(PTR_75B(&ctx, fno) == 12 && SIZE_62B(&ctx, fno) == 12, "G144W 22: pointer 12, size 12");

    call_74B(&ctx, fno, 2u);
    mock_mem[0x800] = 65;
    mock_mem[0x801] = 65;
    check(call_144B_fn(&ctx, 1u, fno, 2u) == MON_SUCCESS, "G144W 23: 2 bytes at 2");
    check(PTR_75B(&ctx, fno) == 4 && SIZE_62B(&ctx, fno) == 4,
          "G144W 23: pointer 4, and the size is the end of the write, 4");

    call_74B(&ctx, fno, 20u);
    check(call_144B_fn(&ctx, 1u, fno, 4u) == MON_SUCCESS, "G144W 24: 4 bytes at 20");
    check(PTR_75B(&ctx, fno) == 24 && SIZE_62B(&ctx, fno) == 24, "G144W 24: pointer 24, size 24");

    check(call_144B_fn(&ctx, 1u, fno, 5u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_BYTECOUNT,
          "G144W 25: 5 bytes, 1005B");
    check(mock_read_word(NULL, 0x310) == 12345u && PTR_75B(&ctx, fno) == 24 && SIZE_62B(&ctx, fno) == 24,
          "G144W 25: nothing moved");
    check(call_144B_fn(&ctx, 1u, fno, 0u) == MON_SUCCESS, "G144W 26: 0 bytes, success");
    check(PTR_75B(&ctx, fno) == 24 && SIZE_62B(&ctx, fno) == 24, "G144W 26: nothing moved");

    call_74B(&ctx, fno, 0u);
    memset(&mock_mem[0x800], 46, 64);
    check(call_144B_fn(&ctx, 0u, fno, 30u) == MON_SUCCESS, "G144W 27: read 30 of a 24-byte file: success");
    check(mock_read_word(NULL, 0x310) == 24u && PTR_75B(&ctx, fno) == 30,
          "G144W 27: DeviceParam2 24, pointer 30");
    same = 1;
    for (k = 0; k < 12; k++) same &= mock_mem[0x800 + k] == want30[k];
    check(same, "G144W 27: bytes 4-11 written before the size went down to 4 are still read");
    check(mock_mem[0x800 + 20] == 65 && mock_mem[0x800 + 21] == 65 && mock_mem[0x800 + 22] == 35
          && mock_mem[0x800 + 23] == 36, "G144W 27: bytes 20-23");

    call_73B_nd500(&ctx, fno, 10u);
    check(SIZE_62B(&ctx, fno) == 11, "G144W 28: 73B 10, size 11");
    call_73B_nd500(&ctx, fno, 100u);
    check(SIZE_62B(&ctx, fno) == 101, "G144W 29: 73B 100, size 101");
    mon_file_close((int)fno);

    /* access 1 and 3: 125B, nothing written */
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "G144B", "DATA") == MON_SUCCESS) {
        fno = mock_read_word(NULL, 0x100);
        check(SIZE_62B(&ctx, fno) == 101, "G144W 42: the size 101 was kept at the close");
        check(call_144B_fn(&ctx, 1u, fno, 6u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_RAND_WRITE
              && mock_read_word(NULL, 0x310) == 12345u, "G144W 43: access 1, 125B");
        mon_file_close((int)fno);
    }
    if (call_open(&ctx, 0, ACCESS_RAND_READ, "G144B", "DATA") == MON_SUCCESS) {
        fno = mock_read_word(NULL, 0x100);
        call_74B(&ctx, fno, 0u);
        check(call_144B_fn(&ctx, 1u, fno, 6u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_RAND_WRITE,
              "G144W 45: access 3, 125B");
        mon_file_close((int)fno);
    }
    /* access 2 again: 4 bytes at 0 make the size 4 */
    if (call_open(&ctx, 0, ACCESS_RAND_RDWR, "G144B", "DATA") == MON_SUCCESS) {
        fno = mock_read_word(NULL, 0x100);
        for (k = 0; k < 4; k++) mock_mem[0x800 + k] = (uint8_t)(k < 2 ? 65 : g144w_byte(k));
        check(call_144B_fn(&ctx, 1u, fno, 4u) == MON_SUCCESS && PTR_75B(&ctx, fno) == 4
              && SIZE_62B(&ctx, fno) == 4, "G144W 51: 4 bytes at 0 on a 101-byte file, size 4");
        call_74B(&ctx, fno, 0u);
        check(call_144B_fn(&ctx, 0u, fno, 30u) == MON_SUCCESS && mock_read_word(NULL, 0x310) == 4u
              && PTR_75B(&ctx, fno) == 30, "G144W 52: read 30, DeviceParam2 4, pointer 30");
        check(mock_mem[0x800 + 4] == 37 && mock_mem[0x800 + 11] == 38, "G144W 52: bytes 4-11 still there");
        mon_file_close((int)fno);
    }
    unlink(path);

    /* COBOL-85-K01's form: access 2 on a new file, 74B 0, 2048 bytes, 73B 48 */
    host_path_of(path2, sizeof(path2), "G144A.DATA");
    f = fopen(path2, "wb");
    if (!f) { check(0, "the second test file can be made"); return; }
    fclose(f);
    if (call_open(&ctx, 0, ACCESS_SEQ_WRITE, "G144A", "DATA") == MON_SUCCESS) {
        fno = mock_read_word(NULL, 0x100);
        check(call_144B_fn(&ctx, 1u, fno, 6u) == MON_ERROR && ctx.error_code == MON_ERR_NOT_OPEN_RAND_WRITE,
              "G144W 41: access 0, 125B");
        mon_file_close((int)fno);
    }
    if (call_open(&ctx, 0, ACCESS_RAND_RDWR, "G144A", "DATA") != MON_SUCCESS) {
        check(0, "the second file opens with access 2");
        unlink(path2);
        return;
    }
    fno = mock_read_word(NULL, 0x100);
    for (k = 0; k < 2048; k++) mock_mem[0x800 + k] = g144w_byte(k);
    call_74B(&ctx, fno, 0u);
    check(call_144B_fn(&ctx, 1u, fno, 2048u) == MON_SUCCESS && mock_read_word(NULL, 0x310) == 12345u
          && PTR_75B(&ctx, fno) == 2048 && SIZE_62B(&ctx, fno) == 2048, "G144W 13: 2048 bytes, size 2048");
    call_73B_nd500(&ctx, fno, 48u);
    check(SIZE_62B(&ctx, fno) == 49 && PTR_75B(&ctx, fno) == 2048, "G144W 14: 73B 48, size 49");
    call_74B(&ctx, fno, 0u);
    memset(&mock_mem[0x800], 46, 64);
    check(call_144B_fn(&ctx, 0u, fno, 64u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_LAST_WORD,
          "G144W 15: read 64 of 49 bytes: 234B");
    check(mock_read_word(NULL, 0x310) == 50u && PTR_75B(&ctx, fno) == 64,
          "G144W 15: DeviceParam2 50, pointer 64");
    same = 1;
    for (k = 0; k < 64; k++) same &= mock_mem[0x800 + k] == g144w_byte(k);
    check(same, "G144W 15: all 64 bytes of the page read");
    call_74B(&ctx, fno, 40u);
    memset(&mock_mem[0x800], 46, 64);
    check(call_144B_fn(&ctx, 0u, fno, 16u) == MON_ERROR && ctx.error_code == MON_ERR_ODD_LAST_WORD
          && mock_read_word(NULL, 0x310) == 10u && PTR_75B(&ctx, fno) == 56,
          "G144W 16: read 16 from 40: 234B, DeviceParam2 10, pointer 56");
    check(mock_mem[0x800] == g144w_byte(40) && mock_mem[0x800 + 15] == g144w_byte(55), "G144W 16: bytes 40-55");
    mon_file_close((int)fno);
    unlink(path2);
}

/* 320B UELogin: one parameter holding 36 gives 153B and leaves it, as SINTRAN III did for a
 * direct CALLG from the ND-500 (probe MC36); another value stops by name. */
static void test_uelogin_320B_M8(void) {
    MonContext ctx;
    printf("== M8: 320B UELogin, as SINTRAN III ==\n");
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 36u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 208u;                      /* 320B */
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_ADDRESS,
          "320B with 36: 153B");
    check(mock_read_word(NULL, 0x300) == 36u, "320B: the parameter left as it was");
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 5u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 208u;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested || ctx.break_requested, "320B with 5: stopped by name");
}

/* 70B CallCommand with CREATE-FILE, as SINTRAN III did it (nd-lang probes MC41 to MC44,
 * docs/measurements/moncalls-m10-2026-11-30.md): the file is made and nothing printed;
 * FILE ALREADY EXISTS, ILLEGAL CHARACTER IN PARAMETER and NOT DECIMAL NUMBER are printed
 * after an empty line; no error return in any of these. A command that is not carried out
 * stops by name, and so does 70B with no runner. The text comes as a PLANC-500 BYTES
 * descriptor [count:4][address:4], ended by an apostrophe. */
static int run_cmd(void* cpu, void* machine, const char* command, char* why, size_t why_max) {
    (void)cpu; (void)machine;
    return mon_command_run(command, why, why_max);
}
static MonResult call_70B(MonContext* ctx, const char* text) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memcpy(&mock_mem[0x400], text, strlen(text));
    mock_write_word(NULL, 0x310, (uint32_t)strlen(text));
    mock_write_word(NULL, 0x314, 0x400u);
    ctx->arg_count = 1;
    ctx->arg_addresses[0] = 0x310;
    ctx->mon_number = 56u;                       /* 70B */
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_dispatch(ctx);
    mon_file_table_set_console(NULL);
    return r;
}
/* 70B SET-FILE-ACCESS from an ND-500 program (nd-lang probe M70SF, lane 2, user LANE2, 2026-12-22; the form
 * LINKAGE-LOAD-H02:DOM gives as its 45th call). The same answers as from an ND-100 program (MONSF): no error return
 * in any case; done prints nothing; "SET-FI-ACC" and the full name the same; a file not there printed
 * CR LF NO SUCH FILE NAME CR LF; a parameter left out asked OWN ACCESS at the terminal (not built: stops by name). */
static void test_callcommand_70B_set_file_access_nd500(void) {
    MonContext ctx;
    char path[1024], owner[64], rwhy[200];
    unsigned word = 0;
    printf("== 70B CallCommand from the ND-500, SET-FILE-ACCESS as SINTRAN III (M70SF) ==\n");
    host_path_of(path, sizeof(path), "M70SF.DESC"); unlink(path);
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    mon_set_call_command(run_cmd);
    check(call_70B(&ctx, "SET-FI-ACC,M70SF:DESC,R,R,RWACD'") == MON_SUCCESS && !ctx.error_flag &&
              !ctx.halt_requested && strcmp(out_text, "\r\nNO SUCH FILE NAME\r\n") == 0,
          "ND-500 70B SET-FI-ACC, no such file: NO SUCH FILE NAME, no error return (M70SF b)");
    if (ctx.halt_requested || ctx.error_flag)
        printf("     halt %d error %d: %s; printed '%s'\n", ctx.halt_requested, ctx.error_flag,
               ctx.halt_reason ? ctx.halt_reason : "-", out_text);
    (void)call_70B(&ctx, "CREATE-FILE M70SF:DESC,0'");
    check(call_70B(&ctx, "SET-FI-ACC,M70SF:DESC,R,R,RWACD'") == MON_SUCCESS && !ctx.error_flag &&
              !ctx.halt_requested && out_text[0] == '\0' &&
              mon_rights_of_file(path, &word, owner, sizeof owner, rwhy, sizeof rwhy) == 0 &&
              (word & 077777u) == (1u << 10 | 1u << 5 | 037u),
          "ND-500 70B SET-FI-ACC name,R,R,RWACD: set, nothing printed, no error return (M70SF a)");
    (void)call_70B(&ctx, "SET-FI-ACC,M70SF:DESC,RWACD,RWACD,RWACD'");
    check(call_70B(&ctx, "SET-FILE-ACCESS,M70SF:DESC,R,R,RWACD'") == MON_SUCCESS && !ctx.error_flag &&
              !ctx.halt_requested && out_text[0] == '\0' &&
              mon_rights_of_file(path, &word, owner, sizeof owner, rwhy, sizeof rwhy) == 0 &&
              (word & 077777u) == (1u << 10 | 1u << 5 | 037u),
          "ND-500 70B SET-FILE-ACCESS (full name): the same (M70SF c)");
    check(call_70B(&ctx, "SET-FI-ACC,M70SF:DESC,R,R'") == MON_ERROR && ctx.halt_requested,
          "ND-500 70B SET-FI-ACC with a parameter left out: SINTRAN asks (M70SF d), not built, stops by name");
    mon_set_call_command(NULL);
    unlink(path);
    {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
}
/* 70B CallCommand from an ND-500 program, errors of five commands (nd-lang probe M9E, lane 2, WSL ~/mlow-m9e, BUGS M9):
 * DELETE-FILE, RENAME-FILE, EXPAND-FILE and SET-FILE-ACCESS of a file that is not there each printed CR LF NO SUCH
 * FILE NAME CR LF, CREATE-FILE with a too-long type CR LF TOO LONG PARAMETER CR LF; every one took the normal return
 * (no ROUTINEERROR, ERRCODE 0) and the program went on. (The probe's own report line starts with CR LF, which is the
 * empty line after each text in its output.) */
static void test_callcommand_70B_errors_nd500_M9E(void) {
    static const struct { const char* cmd; const char* text; const char* tag; } cases[] = {
        {"DELETE-FILE M9ENOFILE:DATA'", "\r\nNO SUCH FILE NAME\r\n", "M9E 1 DELETE-FILE"},
        {"RENAME-FILE M9ENOFILE:DATA,M9ENEW:DATA'", "\r\nNO SUCH FILE NAME\r\n", "M9E 2 RENAME-FILE"},
        {"EXPAND-FILE M9ENOFILE:DATA,1'", "\r\nNO SUCH FILE NAME\r\n", "M9E 3 EXPAND-FILE"},
        {"SET-FILE-ACCESS M9ENOFILE:DATA,R,R,R'", "\r\nNO SUCH FILE NAME\r\n", "M9E 4 SET-FILE-ACCESS"},
        {"CREATE-FILE M9EA:TOOLONGTYPE,0'", "\r\nTOO LONG PARAMETER\r\n", "M9E 5 CREATE-FILE, type too long"},
    };
    MonContext ctx;
    char path[1024];
    printf("== 70B CallCommand from the ND-500, five command errors as SINTRAN III (M9E) ==\n");
    host_path_of(path, sizeof(path), "M9ENOFILE.DATA"); unlink(path);
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    mon_set_call_command(run_cmd);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const MonResult r = call_70B(&ctx, cases[i].cmd);
        check(r == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested && strcmp(out_text, cases[i].text) == 0,
              cases[i].tag);
        if (r != MON_SUCCESS || ctx.halt_requested || ctx.error_flag || strcmp(out_text, cases[i].text) != 0)
            printf("     r %d halt %d error %d: %s; printed '%s'\n", (int)r, ctx.halt_requested, ctx.error_flag,
                   ctx.halt_reason ? ctx.halt_reason : "-", out_text);
    }
    mon_set_call_command(NULL);
    host_path_of(path, sizeof(path), "M9EA.TOOLONGTYPE"); unlink(path);
    snprintf(path, sizeof path, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(path);
}
/* 70B SET-PERMANENT-OPEN from an ND-500 program: the PLANC linker's SET-DOMAIN gives "SET-PERMANENT-OPEN 101B" on
 * its open file (the application lane, lane 2, WSL ~/app-keep/spo2: no text, the linker went on). The command's
 * worker (006-S3FS 124542B) reads one number and calls SETPO, the 236B routine (mon_file_table_set_permanent). A
 * number that is not open was not measured through 70B: stops by name. */
static void test_callcommand_70B_set_permanent_open(void) {
    MonContext ctx;
    char text[64];
    printf("== 70B SET-PERMANENT-OPEN from the ND-500 ==\n");
    make_file("M70PO.DATA", 0);
    const int fn = mon_file_open_ex("M70PO", "DATA", 0, 0);
    check(fn > 0, "70B SET-PERMANENT-OPEN: a file open");
    mon_set_call_command(run_cmd);
    snprintf(text, sizeof text, "SET-PERMANENT-OPEN %oB'", (unsigned)fn);
    check(call_70B(&ctx, text) == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested && out_text[0] == '\0',
          "SET-PERMANENT-OPEN <open file>B: nothing printed, normal return (spo2)");
    if (ctx.halt_requested) printf("     %s\n", ctx.halt_reason ? ctx.halt_reason : "-");
    mon_file_table_close_all_but_scratch(NULL);
    const OpenFileEntry* e = mon_file_table_get(fn);
    check(e && e->in_use, "the file is marked: 43B -1 leaves it open");
    mon_file_table_close_all_for_exit(NULL);
    const int fn2 = mon_file_open_ex("M70PO", "DATA", 0, 0);
    snprintf(text, sizeof text, "SET-PER-OP,%oB'", (unsigned)fn2);
    check(fn2 > 0 && call_70B(&ctx, text) == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
              out_text[0] == '\0',
          "SET-PER-OP,<open file>B (the linker's own text): nothing printed, normal return");
    if (ctx.halt_requested) printf("     %s\n", ctx.halt_reason ? ctx.halt_reason : "-");
    mon_file_table_close_all_but_scratch(NULL);
    e = mon_file_table_get(fn2);
    check(e && e->in_use, "SET-PER-OP: the file is marked");
    mon_file_table_close_all_for_exit(NULL);
    check(call_70B(&ctx, "SET-PERMANENT-OPEN 150B'") == MON_ERROR && ctx.halt_requested,
          "SET-PERMANENT-OPEN of a number that is not open (not measured): stops by name");
    check(call_70B(&ctx, "SET-PERMANENT-OPEN'") == MON_ERROR && ctx.halt_requested,
          "SET-PERMANENT-OPEN with no number (SINTRAN asks; not measured): stops by name");
    mon_set_call_command(NULL);
}
/* M192: 321B function 3 with the word 000004B sets UEFLG bit 2, and SINTRAN's error lister (ERLIS, S3ERRP 060033B)
 * then skips the print (060071B). UE-INSTALL-C01 on lane 2 (lane B run queinst3): with the bit set, "CREATE-FILE
 * UE-INSTALL-C:PROG 0" on a file that was there printed nothing inside the 317B, and function 7 then gave 000076B
 * 000003B; after a clean call it gave 0 0. */
static void test_ueflg_bit2_keeps_error_M192(void) {
    MonContext ctx;
    char path[1024];
    uint16_t w[3] = {0, 0, 0};
    printf("== M192: UEFLG bit 2, the command error is kept and not printed ==\n");
    host_path_of(path, sizeof(path), "M192A.PROG"); unlink(path);
    mon_set_call_command(run_cmd);
    (void)call_70B(&ctx, "CREATE-FILE M192A:PROG,0'");
    mon_session()->ue_flags = 04u;
    check(call_70B(&ctx, "CREATE-FILE M192A:PROG,0'") == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
              out_len == 0,
          "UEFLG bit 2: CREATE-FILE on a file there prints nothing (UE-INSTALL-C01)");
    check(mon_last_error_take(w) == 3u && w[0] == 076u && w[1] == 3u,
          "UEFLG bit 2: function 7 then gives 000076B 000003B (UE-INSTALL-C01)");
    unlink(path);
    check(call_70B(&ctx, "CREATE-FILE M192A:PROG,0'") == MON_SUCCESS && out_len == 0 &&
              mon_last_error_take(w) == 2u && w[0] == 0u && w[1] == 0u,
          "UEFLG bit 2: after a clean CREATE-FILE function 7 gives 0 0 (UE-INSTALL-C01)");
    /* The bit outlives the program's end; the next program started clears bits 6 and 2 (S3CP RECOVER 070430B). Lane 2
     * (nd-lang probe M2UF4, 2026-12-23): after a program set the bit with function 3 and ended with 0B, CREATE-FILE on a
     * file there and DELETE-FILE of a missing file typed at @ printed nothing; after the next program started by name,
     * CREATE-FILE printed FILE ALREADY EXISTS again. */
    /* The other refusals through 317B with the bit set (nd-lang probe M2UF7, lane 2 as SYSTEM, 2026-12-23, the bytes
     * in the session log): SINTRAN's error lister prints CR LF, the text, CR LF, and none of it with the bit; what the
     * command prints around it stays. Bit clear: CR LF AMBIGUOUS COMMAND CR LF; CR LF "QQNOSUCH:DATA" CR LF NO SUCH
     * FILE NAME CR LF; "QQNOSUCH" CR LF NO SUCH FILE NAME CR LF. Bit set: nothing; CR LF "QQNOSUCH:DATA";
     * "QQNOSUCH". Checked in test_command_files (test_ueflg_bit2_refusals) and, for AMBIGUOUS COMMAND, with the
     * ND-100 70B checks of M70 06, 08 and 12. */
    mon_session()->ue_flags = 0105u;
    mon_program_load(MON_CPU_ND100, "M2E0", 0);
    check(mon_session()->ue_flags == 01u, "a program start clears UEFLG bits 6 and 2 and keeps the others (M2UF4)");
    mon_session()->ue_flags = 0u;
    mon_set_call_command(NULL);
    unlink(path);
}
static void test_callcommand_70B_create_file_M10(void) {
    MonContext ctx;
    char path[1024];
    printf("== M10: 70B CallCommand, CREATE-FILE as SINTRAN III ==\n");
    host_path_of(path, sizeof(path), "M41A.DATA"); unlink(path);

    mon_set_call_command(NULL);
    (void)call_70B(&ctx, "CREATE-FILE M41A:DATA,0'");
    check(ctx.halt_requested && access(path, F_OK) != 0, "70B with no runner: stopped by name, no file");

    mon_set_call_command(run_cmd);
    check(call_70B(&ctx, "CREATE-FILE M41A:DATA,0'") == MON_SUCCESS && !ctx.error_flag &&
          !ctx.halt_requested && access(path, F_OK) == 0 && out_len == 0,
          "70B CREATE-FILE M41A:DATA,0: made, nothing printed, no error return");
    check(call_70B(&ctx, "CREATE-FILE M41A:DATA,0'") == MON_SUCCESS && !ctx.error_flag &&
          strcmp(out_text, "\r\nFILE ALREADY EXISTS\r\n") == 0,
          "70B CREATE-FILE again: FILE ALREADY EXISTS, no error return");
    unlink(path);

    host_path_of(path, sizeof(path), "M41C.DATA"); unlink(path);
    check(call_70B(&ctx, "CRE-FI M41C,0'") == MON_SUCCESS && access(path, F_OK) == 0,
          "70B CRE-FI M41C,0: the file M41C:DATA (type DATA by default)");
    unlink(path);
    /* An empty page count and an empty third parameter, as INSTALL-ADA-A00 gives it through 317B:
     * "CREATE-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG,,". Lane 2 at @ (MON lane high 2026-12-23, WSL
     * ~/laneH-keep/m2-cf): "CREATE-FILE (SYSTEM)M2CFA:PROG,," and "CREATE-FILE M2CFB:DATA,," printed nothing and made
     * a contiguous file of 0 pages (ndtool --stat), the same file ",0" makes; the second gave FILE ALREADY EXISTS. */
    host_path_of(path, sizeof(path), "M2CFB.DATA");
    unlink(path);
    out_len = 0;
    out_text[0] = '\0';
    check(call_70B(&ctx, "CREATE-FILE M2CFB:DATA,,'") == MON_SUCCESS && !ctx.error_flag &&
              out_text[0] == '\0' && access(path, F_OK) == 0,
          "70B CREATE-FILE M2CFB:DATA,,: made, nothing printed (lane 2, m2-cf)");
    unlink(path);
    /* Two empty parameters after the page count, as NOTIS RG-C02 text 25 gives it through 317B: "CREATE-FILE
     * RG-DUMMY:DATA,,,". From an ND-100 program on lane 2 (new-planc probe RGT, MON lane low boot 2, WSL
     * ~/mlow-b2/run): back at P+1, nothing printed, RG-DUMMY:DATA made with 0 pages. */
    host_path_of(path, sizeof(path), "QZRG.DATA");
    unlink(path);
    out_len = 0;
    out_text[0] = '\0';
    check(call_70B(&ctx, "CREATE-FILE QZRG:DATA,,,'") == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
              out_text[0] == '\0' && access(path, F_OK) == 0,
          "70B CREATE-FILE QZRG:DATA,,,: made, nothing printed (lane 2, RGT text 25)");
    unlink(path);
    host_path_of(path, sizeof(path), "M41B.DATA"); unlink(path);
    /* the 3 pages are charged to the owner, as 221B does (the same file-layer routine) */
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    check(call_70B(&ctx, "CREATE-FILE M41B:DATA,3'") == MON_SUCCESS && access(path, F_OK) == 0,
          "70B CREATE-FILE M41B:DATA,3: made");
    check(call_70B(&ctx, "CREATE-FILE M41D:DATA,8'") == MON_ERROR && ctx.halt_requested,
          "70B CREATE-FILE over the quota: stopped by name (SINTRAN's text not measured)");
    unlink(path);
    {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
    /* M221: from an ND-100 program, "CREATE-FILE (owner)NAME:TYPE,," into a user whose public access has no D, the
     * caller no friend: lane 2 printed NOT DIRECTORY ACCESS (SYSTEM into a new ADA-COMMON, typed and the Ada
     * installer's text; MON lane low's boot 1, WSL ~/mlow-b1/run/transcript.txt). sintranx made the file from
     * INSTALL-ADA-A00 through 317B (~/app-keep/ada-inst3-m5, call #1796), while typed it was refused. */
    {
        MonContext c70; MonNd100 r70;
        char qdir[1024], qfile[1100];
        write_user_list("{ \"users\": [\n"
                        "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 },\n"
                        "  { \"name\": \"QZADA\", \"directory_index\": 0, \"user_index\": 12,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.default_file_access\": 1023 },\n"
                        "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                        "] }\n");
        char was[sizeof mon_session()->user];
        snprintf(was, sizeof was, "%s", mon_session()->user);
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
        snprintf(qdir, sizeof qdir, "%s/QZADA", root);
        mkdir(qdir, 0700);
        snprintf(qfile, sizeof qfile, "%s/QZI.PROG", qdir);
        unlink(qfile);
        out_len = 0; out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        MonResult rq = nd100_70B_at(&c70, &r70, "CREATE-FILE (QZADA)QZI:PROG,,'", 0);
        mon_file_table_set_console(NULL);
        check(rq == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 &&
                  strcmp(out_text, "\r\nNOT DIRECTORY ACCESS\r\n") == 0 && access(qfile, F_OK) != 0,
              "70B from an ND-100 program, CREATE-FILE (QZADA)QZI:PROG,, as SYSTEM with no D for it: NOT "
              "DIRECTORY ACCESS, no file (M221)");
        /* Then the installer's COPY-FILE onto that file, which is not there: lane 2 printed the name in quotes and NO
         * SUCH FILE NAME, typed and through 317B (probe CFADG, P+1 A 17B; boot 1). */
        {
            char src[1100];
            snprintf(src, sizeof src, "%s/SYSTEM", root);
            mkdir(src, 0700);
            snprintf(src, sizeof src, "%s/SYSTEM/QZSRC.PROG", root);
            FILE* sf = fopen(src, "wb"); if (sf) { fputs("x", sf); fclose(sf); }
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            rq = nd100_70B_at(&c70, &r70, "COPY-FILE (QZADA)QZI:PROG (SYSTEM)QZSRC:PROG'", 0);
            mon_file_table_set_console(NULL);
            check(rq == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 &&
                      strcmp(out_text, "\r\n\"(QZADA)QZI:PROG\"\r\nNO SUCH FILE NAME\r\n") == 0 &&
                      access(qfile, F_OK) != 0,
                  "70B from an ND-100 program, COPY-FILE onto (QZADA)QZI:PROG, not there: the name in quotes, NO SUCH "
                  "FILE NAME (M221)");
            /* The installer's own case: QZADA makes the file and opens it to everyone, then SYSTEM copies onto it.
             * Lane 2: at @ (application lane, ~/app-keep/l2cf) and through 317B (probe CFADG, MON lane low's boot 4,
             * ~/mlow-b4/run): nothing printed, P+1 with A D T X as loaded, the file holds the source's bytes and keeps
             * its owner, name and access. */
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "QZADA");
            rq = nd100_70B_at(&c70, &r70, "CREATE-FILE QZI:PROG,,'", 0);
            check(rq == MON_SUCCESS && !c70.halt_requested && access(qfile, F_OK) == 0,
                  "70B CREATE-FILE QZI:PROG,, as QZADA: made (M221)");
            rq = nd100_70B_at(&c70, &r70, "SET-FILE-ACCESS QZI:PROG RWACD,RWACD,RWACD'", 0);
            check(rq == MON_SUCCESS && !c70.halt_requested, "70B SET-FILE-ACCESS QZI:PROG RWACD x3 as QZADA (M221)");
            snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
            {
                FILE* sf = fopen(src, "wb"); if (sf) { fputs("QZBYTES", sf); fclose(sf); }
            }
            out_len = 0; out_text[0] = '\0';
            mon_file_table_set_console(&capture_console);
            rq = nd100_70B_at(&c70, &r70, "COPY-FILE (QZADA)QZI:PROG (SYSTEM)QZSRC:PROG'", 0);
            mon_file_table_set_console(NULL);
            {
                char got[32] = {0};
                FILE* df = fopen(qfile, "rb");
                if (df) { size_t n = fread(got, 1, sizeof got - 1u, df); got[n] = '\0'; fclose(df); }
                if (c70.halt_requested) printf("     stop: %s\n", c70.halt_reason ? c70.halt_reason : "");
                check(rq == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 && out_text[0] == '\0' &&
                          strcmp(got, "QZBYTES") == 0,
                      "70B COPY-FILE as SYSTEM onto QZADA's QZI:PROG open to all: nothing printed, P+1, the source's "
                      "bytes (M221, CFADG)");
            }
            unlink(src);
        }
        snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was);
        unlink(qfile);
        rmdir(qdir);
        char p2[1024];
        snprintf(p2, sizeof p2, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p2);
    }
    /* M22: a '-' in the name (nd-lang tests/moncall M70 case 01) */
    host_path_of(path, sizeof(path), "M70-A.DATA"); unlink(path);
    check(call_70B(&ctx, "CREATE-FILE M70-A:DATA,0'") == MON_SUCCESS && !ctx.halt_requested &&
              access(path, F_OK) == 0,
          "70B CREATE-FILE M70-A:DATA,0: made (a - in the name, M22)");
    unlink(path);
    /* From an ND-100 program, a text with no apostrophe: SINTRAN reads up to 103 bytes (nd-lang probes MSLY, MSLZ and
     * MSL0 on lane 2, 2026-12-23: COPY-FILE with a quoted new destination and a source not there printed the source it
     * read; at bytes 75-84 whole, at 101-110 as "KLM", from 111 on not at all). MSLY's case 2 and MSL0's case 2. */
    {
        MonContext c70; MonNd100 r70;
        char line[200];
        write_user_list("{ \"users\": [\n"
                        "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                        "] }\n");
        snprintf(line, sizeof line, "COPY-FILE \"MLXD:SYMB\" %52sABCDEFGHIJ", "");
        check(strlen(line) == 84u, "the 84-byte text");
        out_len = 0; out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        MonResult r70b = nd100_70B_at(&c70, &r70, line, 0);
        mon_file_table_set_console(NULL);
        check(r70b == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 &&
                  strcmp(out_text, "\r\n\"ABCDEFGHIJ\"\r\nNO SUCH FILE NAME\r\n") == 0,
              "70B from an ND-100 program, 84 bytes and no apostrophe: the source at bytes 75-84 read (MSLY)");
        snprintf(line, sizeof line, "COPY-FILE \"MLXM:SYMB\" %78sKLMNOPQRST", "");
        out_len = 0; out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        r70b = nd100_70B_at(&c70, &r70, line, 0);
        mon_file_table_set_console(NULL);
        check(r70b == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 &&
                  strcmp(out_text, "\r\n\"KLM\"\r\nNO SUCH FILE NAME\r\n") == 0,
              "70B from an ND-100 program, the source at bytes 101-110: only the 103 bytes, \"KLM\" (MSL0)");
        /* The same through 317B: lane 2, probe UE8 as SYSTEM (new-planc tools/image/nd100-probes/UE8.MAC,
         * 2026-12-23): 110 bytes and no apostrophe printed "KLM" (bytes 101-103); an apostrophe at 104 with the source
         * at 94-103 read it whole; the source at 120-129 was not reached (SOURCE FILE: asked). So 317B also takes 103. */
        snprintf(line, sizeof line, "COPY-FILE \"MLXN:SYMB\" %78sKLMNOPQRST", "");
        memset(m50_mem, 0, sizeof m50_mem);
        m50_text(03200, line);
        memset(&r70, 0, sizeof r70);
        r70.read_word = m50_read;
        r70.write_word = m50_write;
        r70.skip = -1;
        r70.a = 03200;
        r70.d = 1;
        r70.t = 2;
        r70.x = 3;
        memset(&c70, 0, sizeof c70);
        c70.mon_number = 0317;
        c70.instruction_address = 0106;
        out_len = 0;
        out_text[0] = '\0';
        mon_file_table_set_console(&capture_console);
        r70b = mon_nd100_dispatch(&c70, &r70);
        mon_file_table_set_console(NULL);
        check(r70b == MON_SUCCESS && !c70.halt_requested && r70.skip == 0 &&
                  strcmp(out_text, "\r\n\"KLM\"\r\nNO SUCH FILE NAME\r\n") == 0,
              "317B from an ND-100 program, the source at bytes 101-110: the 103 bytes, \"KLM\" "
              "(UE8 case 2)");
        host_path_of(path, sizeof(path), "MLXD.SYMB");
        check(access(path, F_OK) != 0, "MLXD:SYMB not made: the source failed");
        snprintf(path, sizeof path, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(path);
    }

    /* The UE installer's form, a (user) prefix: "CREATE-FILE (SYSTEM)UE-CH-LAMU-C00:PROG,0" (lane B, new-planc
     * docs/measurements/create-file-user-prefix-70b-lane2-2026-12-20.md): as the user named, the file made with
     * 0 pages and nothing printed; again, FILE ALREADY EXISTS; as another user, NOT DIRECTORY ACCESS and no file.
     * 70B came back to P+1 in every case. */
    host_path_of(path, sizeof(path), "UE-CH-LAMU-C00.PROG"); unlink(path);
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 12,\n"
                    "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    check(call_70B(&ctx, "CREATE-FILE (TESTUSER)UE-CH-LAMU-C00:PROG,0'") == MON_SUCCESS && !ctx.error_flag &&
              !ctx.halt_requested && access(path, F_OK) == 0 && out_len == 0,
          "70B CREATE-FILE (own user)UE-CH-LAMU-C00:PROG,0: made, nothing printed (lane B case 1)");
    check(call_70B(&ctx, "CREATE-FILE (TESTUSER)UE-CH-LAMU-C00:PROG,0'") == MON_SUCCESS && !ctx.error_flag &&
              strcmp(out_text, "\r\nFILE ALREADY EXISTS\r\n") == 0,
          "70B CREATE-FILE (own user)... again: FILE ALREADY EXISTS (lane B case 2)");
    unlink(path);
    /* "(:)NAME", NOTIS RG-C02's form ("CREATE-FILE (:)INST-RG-100-C:PROG 0" through 317B, new-planc
     * notis-lane-2026-12-23.md): the logged-in user in its default directory (L07 carve SEPOB, lane B probe DCOL for
     * DELETE-FILE), so the same as the own user named */
    check(call_70B(&ctx, "CREATE-FILE (:)UE-CH-LAMU-C00:PROG 0'") == MON_SUCCESS &&
              !ctx.error_flag && !ctx.halt_requested && access(path, F_OK) == 0 && out_len == 0,
          "70B CREATE-FILE (:)UE-CH-LAMU-C00:PROG 0: the logged-in user's file made, nothing "
          "printed");
    check(call_70B(&ctx, "CREATE-FILE (:)UE-CH-LAMU-C00:PROG 0'") == MON_SUCCESS &&
              !ctx.error_flag && strcmp(out_text, "\r\nFILE ALREADY EXISTS\r\n") == 0,
          "70B CREATE-FILE (:)... again: FILE ALREADY EXISTS");
    unlink(path);
    check(call_70B(&ctx, "CREATE-FILE (OTHER)UE-CH-LAMU-C00:PROG,0'") == MON_SUCCESS && !ctx.error_flag &&
              !ctx.halt_requested && strcmp(out_text, "\r\nNOT DIRECTORY ACCESS\r\n") == 0,
          "70B CREATE-FILE (another user)...: NOT DIRECTORY ACCESS, no file (lane B case 3)");
    /* Another user's directory goes by the caller's tier there: the friend letters on the owner's list, else the
     * public tier of the owner's default file access. Lane 2 (lane B, new-planc
     * create-file-friend-access-lane2-2026-12-20.md): friend RWA, NOT DIRECTORY ACCESS; friend RWACD, made; not a
     * friend with the owner's public tier RWACD, made; the file in the owner's directory with the owner's default
     * access; friend RWAD, made; friend RWAC, NOT DIRECTORY ACCESS: only D counts. */
    {
        char opath[1024], owner_name[32], rwhy[200];
        unsigned word = 0;
        host_path_of(path, sizeof(path), "UE-CH-LAMU-C00.PROG"); unlink(path);
        write_user_list("{ \"users\": [\n"
                        "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0 },\n"
                        "  { \"name\": \"FRA\", \"directory_index\": 0, \"user_index\": 12,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.friends\": \"TESTUSER=RWA\" },\n"
                        "  { \"name\": \"FRD\", \"directory_index\": 0, \"user_index\": 13,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.friends\": \"TESTUSER=RWACD\",\n"
                        "    \"ndfs.default_file_access\": 1023 },\n"
                        "  { \"name\": \"PUB\", \"directory_index\": 0, \"user_index\": 14,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.default_file_access\": 32767 },\n"
                        "  { \"name\": \"FRDNC\", \"directory_index\": 0, \"user_index\": 15,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.friends\": \"TESTUSER=RWAD\" },\n"
                        "  { \"name\": \"FRCND\", \"directory_index\": 0, \"user_index\": 16,\n"
                        "    \"ndfs.pages_reserved\": 10, \"ndfs.pages_used\": 0, \"ndfs.friends\": \"TESTUSER=RWAC\" }\n"
                        "] }\n");
        check(call_70B(&ctx, "CREATE-FILE (FRA)CFX1:DATA,0'") == MON_SUCCESS && !ctx.halt_requested &&
                  strcmp(out_text, "\r\nNOT DIRECTORY ACCESS\r\n") == 0,
              "70B CREATE-FILE (user) as a friend with RWA: NOT DIRECTORY ACCESS (lane B case 1)");
        check(mon_translate_path("(FRD)CFX1", "DATA", opath, sizeof opath) == 0, "the path in FRD's folder");
        unlink(opath);
        check(call_70B(&ctx, "CREATE-FILE (FRD)CFX1:DATA,0'") == MON_SUCCESS && !ctx.halt_requested && out_len == 0 &&
                  access(opath, F_OK) == 0,
              "70B CREATE-FILE (user) as a friend with RWACD: made in the owner's folder (lane B case 2)");
        check(mon_rights_of_file(opath, &word, owner_name, sizeof owner_name, rwhy, sizeof rwhy) == 0 && word == 1023u,
              "the file has the owner's default access, not the caller's (lane B case 2)");
        unlink(opath);
        check(mon_translate_path("(PUB)CFX1", "DATA", opath, sizeof opath) == 0, "the path in PUB's folder");
        unlink(opath);
        check(call_70B(&ctx, "CREATE-FILE (PUB)CFX1:DATA,0'") == MON_SUCCESS && !ctx.halt_requested && out_len == 0 &&
                  access(opath, F_OK) == 0,
              "70B CREATE-FILE (user) not a friend, the owner's public tier RWACD: made (lane B case 3)");
        unlink(opath);
        check(mon_translate_path("(FRDNC)CFX1", "DATA", opath, sizeof opath) == 0, "the path in FRDNC's folder");
        unlink(opath);
        check(call_70B(&ctx, "CREATE-FILE (FRDNC)CFX1:DATA,0'") == MON_SUCCESS && !ctx.halt_requested && out_len == 0 &&
                  access(opath, F_OK) == 0,
              "70B CREATE-FILE (user) as a friend with D and no C: made (lane B case 4)");
        unlink(opath);
        check(call_70B(&ctx, "CREATE-FILE (FRCND)CFX1:DATA,0'") == MON_SUCCESS && !ctx.halt_requested &&
                  strcmp(out_text, "\r\nNOT DIRECTORY ACCESS\r\n") == 0,
              "70B CREATE-FILE (user) as a friend with C and no D: NOT DIRECTORY ACCESS (lane B case 5)");
        check(call_70B(&ctx, "CREATE-FILE (FRD)CFX2:DATA,3'") == MON_ERROR && ctx.halt_requested && out_len == 0,
              "70B CREATE-FILE (user) with pages in another's folder: whose pages, not measured, stops by name");
    }
    {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
    host_path_of(path, sizeof(path), "M42A.DATA"); unlink(path);
    check(call_70B(&ctx, "CREATE-FILE \"M42A:DATA\",0'") == MON_SUCCESS && !ctx.error_flag &&
          strcmp(out_text, "\r\nILLEGAL CHARACTER IN PARAMETER\r\n") == 0 && access(path, F_OK) != 0,
          "70B CREATE-FILE \"M42A:DATA\",0: ILLEGAL CHARACTER IN PARAMETER, no file");
    host_path_of(path, sizeof(path), "M44A.DATA"); unlink(path);
    check(call_70B(&ctx, "CREATE-FILE M44A:DATA,X'") == MON_SUCCESS && !ctx.error_flag &&
          strcmp(out_text, "\r\nNOT DECIMAL NUMBER\r\n") == 0 && access(path, F_OK) != 0,
          "70B CREATE-FILE M44A:DATA,X: NOT DECIMAL NUMBER, no file");

    /* M22: names that are no command an ND-500 program may give, or fit more than one of
     * them: 174B, nothing printed, nothing made (nd-lang tests/moncall M70, lane 2 ND-500) */
    {
        static const char* const e174[] = {
            "XYZZY-QUUX 1'",              /* case 05: no such command */
            "WH'",                        /* case 06: WHO-IS-ON, WHERE-IS-FILE - not ND-500 ones */
            "CREATE-FILES M70-F:DATA,0'", /* case 09: a part longer than CREATE-FILE's */
            "CRE-FI-X M70-G:DATA,0'",     /* case 10: one part more than CREATE-FILE has */
            "XYZZY'",                     /* case 11 */
            "C-F M70-H:DATA,0'",          /* case 12: CLOSE-, CONNECT-, COPY-, CREATE-FILE */
        };
        size_t k;
        for (k = 0; k < sizeof e174 / sizeof e174[0]; k++) {
            char what[120];
            MonResult r = call_70B(&ctx, e174[k]);
            snprintf(what, sizeof what, "70B %s: error return 174B, nothing printed, not stopped", e174[k]);
            check(r == MON_ERROR && ctx.error_flag && ctx.error_code == 0174 && !ctx.halt_requested &&
                  out_len == 0, what);
        }
        host_path_of(path, sizeof(path), "M70-G.DATA");
        check(access(path, F_OK) != 0, "70B CRE-FI-X M70-G: no file");
    }
    /* cases 07 and 08: CR-FIL and CRE are CREATE-FILE for an ND-500 program */
    host_path_of(path, sizeof(path), "M70-D.DATA"); unlink(path);
    check(call_70B(&ctx, "CR-FIL M70-D:DATA,0'") == MON_SUCCESS && !ctx.error_flag && out_len == 0 &&
              access(path, F_OK) == 0,
          "70B CR-FIL M70-D:DATA,0: made (case 07)");
    unlink(path);
    host_path_of(path, sizeof(path), "M70-E.DATA"); unlink(path);
    check(call_70B(&ctx, "CRE M70-E:DATA,0'") == MON_SUCCESS && !ctx.error_flag && out_len == 0 &&
              access(path, F_OK) == 0,
          "70B CRE M70-E:DATA,0: made, CRE fits only CREATE-FILE among the ND-500 commands (case 08)");
    unlink(path);
    /* a known command that ndmonlib does not carry out still stops by name */
    (void)call_70B(&ctx, "RENAME-FILE M41A:DATA,M41B:DATA'");
    check(ctx.halt_requested, "70B RENAME-FILE: not carried out, stopped by name");
    (void)call_70B(&ctx, "CREATE-FILE M41A:DATA'");
    check(ctx.halt_requested, "70B CREATE-FILE without the page count: not measured, stopped");
    (void)call_70B(&ctx, "CREATE-FILE (GUEST)M41A:DATA,0'");
    check(ctx.halt_requested, "70B CREATE-FILE with a user: not measured, stopped");
    mon_set_call_command(NULL);
}


/* 70B record: one line per call naming the text, the command and what was done; refused and
 * stopped lines are printed with logging off; carried out only with the MON-call log on; the
 * summary counts each command and outcome. Every path through 70B: carried out, 174B, stopped
 * for a known command not carried out, stopped with no runner, stopped when a runner answers
 * done for a name that is no command. */
static char log_lines[16][400];
static int log_n;
static void capture_log(MonLogLevel level, const char* msg) {
    (void)level;
    if (log_n < 16) snprintf(log_lines[log_n++], sizeof log_lines[0], "%s", msg);
}
static int lying_runner(void* cpu, void* machine, const char* command, char* why, size_t why_max) {
    (void)cpu; (void)machine; (void)command; (void)why; (void)why_max;
    return 0;
}
static void test_callcommand_70B_record(void) {
    MonContext ctx;
    char path[1024];
    const char *asked, *action;
    unsigned count;
    size_t n;
    printf("== 70B record of every command ==\n");

    mon_log_set_callback(capture_log);
    mon_log_enable(0);
    mon_command_record_reset();
    mon_set_call_command(run_cmd);

    host_path_of(path, sizeof(path), "M70-R.DATA"); unlink(path);
    log_n = 0;
    (void)call_70B(&ctx, "CRE M70-R:DATA,0'");
    check(log_n == 0 && access(path, F_OK) == 0, "carried out, logging off: no line");
    unlink(path);
    mon_log_enable(1); mon_log_set_level(MON_LOG_INFO);
    log_n = 0;
    (void)call_70B(&ctx, "CRE M70-R:DATA,0'");
    {
        /* the dispatcher's own CALL and EXIT lines come around it */
        int k, seen = 0;
        for (k = 0; k < log_n; k++) {
            if (strstr(log_lines[k], "MON 70B COMMND: 'CRE M70-R:DATA,0' -> CREATE-FILE: carried out")) seen++;
        }
        check(seen == 1, "carried out, logging on: one line, naming CREATE-FILE");
    }
    unlink(path);
    mon_log_enable(0);

    log_n = 0;
    (void)call_70B(&ctx, "XYZZY'");
    check(log_n == 1 && strstr(log_lines[0], "'XYZZY' -> XYZZY (no match): refused 174B") != NULL,
          "no match: line printed with logging off, refused 174B");
    log_n = 0;
    (void)call_70B(&ctx, "C-F M70-H:DATA,0'");
    check(ctx.error_code == 0174 && log_n == 1 &&
              strstr(log_lines[0], "-> C-F (ambiguous): refused 174B") != NULL,
          "ambiguous: line names C-F, refused 174B");
    log_n = 0;
    (void)call_70B(&ctx, "RENAME-FILE M41A:DATA,M41B:DATA'");
    check(ctx.halt_requested && log_n == 1 &&
              strstr(log_lines[0], "'RENAME-FILE M41A:DATA,M41B:DATA' -> RENAME-FILE: stopped (") != NULL,
          "known command not carried out: stopped, line names RENAME-FILE");

    mon_set_call_command(NULL);
    log_n = 0;
    (void)call_70B(&ctx, "CREATE-FILE M70-R:DATA,0'");
    check(ctx.halt_requested && access(path, F_OK) != 0 && log_n == 1 &&
              strstr(log_lines[0], "-> CREATE-FILE: stopped (no command runner") != NULL,
          "no runner: stopped, line names CREATE-FILE");

    mon_set_call_command(lying_runner);
    log_n = 0;
    (void)call_70B(&ctx, "XYZZY'");
    check(ctx.halt_requested && !ctx.error_flag && log_n == 1 &&
              strstr(log_lines[0], "-> XYZZY (no match): stopped") != NULL,
          "a runner answering done for a name that is no command: stopped, never success");
    mon_set_call_command(NULL);

    n = mon_command_record_get(0, &asked, &action, &count);
    check(n == 6, "summary: six command and outcome pairs");
    (void)mon_command_record_get(0, &asked, &action, &count);
    check(strcmp(asked, "CREATE-FILE") == 0 && strcmp(action, "carried out") == 0 && count == 2,
          "summary: CREATE-FILE carried out 2");
    (void)mon_command_record_get(1, &asked, &action, &count);
    check(strcmp(asked, "XYZZY (no match)") == 0 && strcmp(action, "refused 174B") == 0 && count == 1,
          "summary: XYZZY (no match) refused 174B 1");
    (void)mon_command_record_get(3, &asked, &action, &count);
    check(strcmp(asked, "RENAME-FILE") == 0 && strcmp(action, "stopped") == 0,
          "summary: RENAME-FILE stopped");

    log_n = 0;
    mon_command_summary();
    check(log_n == 7 && strcmp(log_lines[0], "MON 70B/317B command summary: 7 calls") == 0 &&
              strstr(log_lines[1], "2  CREATE-FILE") != NULL &&
              strstr(log_lines[1], "carried out") != NULL &&
              strstr(log_lines[5], "CREATE-FILE") != NULL && strstr(log_lines[5], "stopped") != NULL,
          "summary printed with logging off: 7 calls, one line a pair");
    mon_command_record_reset();
    log_n = 0;
    mon_command_summary();
    check(log_n == 0, "summary with no 70B call prints nothing");
    mon_log_set_callback(NULL);
}

/* 317B ExecuteCommand, as SINTRAN III VSX/500 L answered an ND-500 program (lane 2, nd-lang
 * docs/measurements/moncall-317b-2026-11-30.md, probes Q31A to Q31O). A form not measured
 * stops by name, never success (BUGS.md M25); every call is recorded. */
static int exec_result;
static char exec_path[1024], exec_args[128];
static int exec_runner(void* cpu, void* machine, const char* dom_path, const char* args) {
    (void)cpu; (void)machine;
    snprintf(exec_path, sizeof exec_path, "%s", dom_path);
    snprintf(exec_args, sizeof exec_args, "%s", args);
    return exec_result;
}
static MonResult call_317B(MonContext* ctx, const char* text) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memcpy(&mock_mem[0x400], text, strlen(text));
    mock_write_word(NULL, 0x310, (uint32_t)strlen(text));
    mock_write_word(NULL, 0x314, 0x400u);
    ctx->arg_count = 1;
    ctx->arg_addresses[0] = 0x310;
    ctx->mon_number = 0317u;
    out_len = 0; out_text[0] = '\0';
    exec_path[0] = exec_args[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_dispatch(ctx);
    mon_file_table_set_console(NULL);
    return r;
}
static void test_executecommand_317B(void) {
    MonContext ctx;
    char sysdir[1024], want[1100];
    char path[sizeof sysdir + 32]; /* sysdir or userdir and a file name */
    MonResult r;
    FILE* f;
    printf("== 317B ExecuteCommand: the answers SINTRAN III gave ==\n");

    snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
    mkdir(sysdir, 0700);
    snprintf(path, sizeof path, "%s/NC-A06.DOM", sysdir);
    f = fopen(path, "wb"); if (f) fclose(f);
    snprintf(path, sizeof path, "%s/ZQRUN.DOM", userdir);
    f = fopen(path, "wb"); if (f) fclose(f);
    snprintf(path, sizeof path, "%s/CAT-CAT5-B06.DOM", sysdir);
    f = fopen(path, "wb"); if (f) fclose(f);

    mon_log_set_callback(capture_log);
    mon_log_enable(0);
    mon_command_record_reset();
    mon_set_execute_command(exec_runner);
    exec_result = 0;

    /* Q31I, Q31O: NC-A shortens (SYSTEM)NC-A06:DOM: started with the rest of the line,
     * the caller ends as at its own end (no stop message). */
    r = call_317B(&ctx, "NC-A EXIT'");
    snprintf(want, sizeof want, "%s/NC-A06.DOM", sysdir);
    check(r == MON_SUCCESS && ctx.halt_requested && ctx.program_ended && !ctx.error_flag &&
              strcmp(exec_path, want) == 0 && strcmp(exec_args, "EXIT") == 0 && out_len == 0,
          "317B NC-A EXIT: NC-A06 started with EXIT, the caller ends");

    /* Q31J, Q31N, Q31A, Q31M, Q31E: the full name, with its type, a :DOM of the user only, a
     * name of no file: "" and AMBIGUOUS FILE NAME, normal return, the caller goes on. */
    const char* refused[] = { "NC-A06'", "NC-A06:DOM'", "ZQRUN'", "ZQRU'", "ZZNOSUCHX'" };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        r = call_317B(&ctx, refused[i]);
        char msg[96];
        snprintf(msg, sizeof msg, "317B %s: \"\" AMBIGUOUS FILE NAME, normal return", refused[i]);
        check(r == MON_SUCCESS && !ctx.halt_requested && !ctx.error_flag && exec_path[0] == '\0' &&
                  strcmp(out_text, "\"\"\r\nAMBIGUOUS FILE NAME\r\n") == 0, msg);
    }

    /* A SINTRAN III command (Q31B WHO-IS-ON: carried out by SINTRAN III): not carried out by
     * ndmonlib, so it stops by name. */
    log_n = 0;
    r = call_317B(&ctx, "WHO-IS-ON'");
    check(r == MON_ERROR && ctx.halt_requested && !ctx.program_ended && log_n == 1 &&
              strstr(log_lines[0], "-> 317B WHO-IS-ON: stopped") != NULL,
          "317B WHO-IS-ON: stopped by name, line printed with logging off");

    /* An empty :PROG of the own user, its full name (BUGS M42; nd-lang probe G31E, lane 2 as LANE2, 2026-12-22,
     * session log; docs/measurements/moncall-m42-empty-program-lane2-2026-12-22.md): EMPTYP made by 70B CREATE-FILE
     * EMPTYP:PROG,0, then 317B 'EMPTYP' printed CR LF, NO SUCH PAGE, CR LF, CR LF and the program ended (@ came, the
     * line after the call never ran). Nothing is started. */
    snprintf(path, sizeof path, "%s/QQEMP.PROG", userdir);
    f = fopen(path, "wb"); if (f) fclose(f);
    mon_set_execute_command(exec_runner);
    r = call_317B(&ctx, "QQEMP'");
    if (strcmp(out_text, "\r\nNO SUCH PAGE\r\n\r\n") != 0) printf("     got %d '%s' path '%s'\n", (int)r, out_text, exec_path);
    check(r == MON_SUCCESS && ctx.program_ended && exec_path[0] == '\0' &&
              strcmp(out_text, "\r\nNO SUCH PAGE\r\n\r\n") == 0,
          "ND-500 317B of an empty own :PROG: CR LF NO SUCH PAGE CR LF CR LF, the program ends, nothing started (G31E)");
    unlink(path);

    /* No program starter in the frontend: stop by name. */
    mon_set_execute_command(NULL);
    r = call_317B(&ctx, "CAT-CAT5-B'");
    check(r == MON_ERROR && ctx.halt_requested && !ctx.program_ended,
          "317B with no program starter: stopped by name");

    mon_command_record_reset();
    mon_log_set_callback(NULL);
    snprintf(path, sizeof path, "%s/NC-A06.DOM", sysdir); remove(path);
    snprintf(path, sizeof path, "%s/ZQRUN.DOM", userdir); remove(path);
    snprintf(path, sizeof path, "%s/CAT-CAT5-B06.DOM", sysdir); remove(path);
}
/* 256B FullFileName with (name, full name, default type), as the ND Linker B01 calls it
 * for SPECIAL-LOAD: name and type are descriptors [count:4][address:4], the full name
 * goes where the second descriptor points, ended by an apostrophe. Returns the call's
 * result; the full name is at mock_mem[0x600]. */
static MonResult call_fullfilename_256B(MonContext* ctx, const char* name, const char* type) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    put_sintran_string(0x200, name);
    mock_write_word(NULL, 0x300, (uint32_t)strlen(name));
    mock_write_word(NULL, 0x304, 0x200u);
    mock_write_word(NULL, 0x308, 64u);           /* descriptor: count */
    mock_write_word(NULL, 0x30C, 0x600u);        /* descriptor: address */
    put_sintran_string(0x280, type);
    mock_write_word(NULL, 0x310, (uint32_t)strlen(type));
    mock_write_word(NULL, 0x314, 0x280u);
    ctx->arg_count = 3;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x308;
    ctx->arg_addresses[2] = 0x310;
    ctx->mon_number = 174u;                      /* 256B */
    return mon_dispatch(ctx);
}

/* 256B gives the complete name of an ABBREVIATED one (Monitor Calls ND-860228.2, 256B).
 * The FORTRAN auto job of the ND Linker says SPECIAL-LOAD (SYSTEM)FORTRAN-LIB LIBRARY;
 * the file is FORTRAN-LIB-K02:NRF. The literal lookup alone gave 056B, the library was
 * never loaded and #CLS, #EXCEPT and #FIO stayed undefined. The matching is the one 50B
 * uses: one match is that file, more than one is 057B, an unqualified name is looked
 * for in the own user first and then in SYSTEM. */
/* An abbreviated name opened for read: the object entry (41B) holds the STORED name.
 * SINTRAN III on lane 2, ADA-COMPILER-A00 `COMPILE ADA-DEMO 0` on ADA-DEMO-A00:ADA: 50B
 * with 'ADA-DEMO', then 41B gave 90 01 'ADA-DEMO-A00'' ... 'ADA'' (nd-lang
 * docs/measurements/moncall-237b-214b-2026-12-01.md section 3). */
static void test_open_abbrev_object_name(void) {
    int fno;
    OpenFileEntry* e;
    printf("== 50B abbreviated name: the object entry holds the stored name ==\n");
    make_file("ADA-DEMO-A00.ADA", 1);
    fno = mon_file_open("ADA-DEMO", "ADA", 3);
    check(fno >= 0100, "ADA-DEMO:ADA opens ADA-DEMO-A00:ADA");
    e = fno >= 0100 ? mon_file_table_get(fno) : NULL;
    check(e != NULL && memcmp(e->object_entry.object_name, "ADA-DEMO-A00'", 13) == 0,
          "object name ADA-DEMO-A00', as SINTRAN III gives it");
    check(e != NULL && memcmp(e->object_entry.type, "ADA'", 4) == 0, "object type ADA'");
    if (fno >= 0100) mon_file_close(fno);
}

/* 50B looks in the own user first, by the whole name or by an abbreviation, and in SYSTEM only when the own
 * user has no file that fits (GFILI @057173B: GOBJI on the own directory, then GSYSI and GOBJI on SYSTEM, carve
 * 006-S3FS). Lane 2 (instruction lane, 2026-12-25, ~/insn-lane/st3/e00): DUMPFL, run as BPUN-FILES, opened MEMTOF
 * and got its own MEMTOF-2326A (load address 066000B), not (SYSTEM)MEMTOF. */
static void test_open_own_abbreviation_before_system(void) {
    int fno;
    OpenFileEntry* e;
    char sysdir[600];
    printf("== 50B an abbreviation in the own user wins over the whole name in SYSTEM ==\n");
    snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
    mkdir(sysdir, 0700);
    make_user_file("SYSTEM", "ZQOWN.DATA");
    make_file("ZQOWN-A00.DATA", 1);
    fno = mon_file_open("ZQOWN", "DATA", 1);
    check(fno >= 0100, "ZQOWN:DATA opens");
    e = fno >= 0100 ? mon_file_table_get(fno) : NULL;
    check(e != NULL && strstr(e->host_path, "ZQOWN-A00") != NULL && strstr(e->host_path, "/SYSTEM/") == NULL,
          "the own user's ZQOWN-A00:DATA is opened, not (SYSTEM)ZQOWN:DATA");
    if (fno >= 0100) mon_file_close(fno);
    fno = mon_file_open("(SYSTEM)ZQOWN", "DATA", 1);
    e = fno >= 0100 ? mon_file_table_get(fno) : NULL;
    check(e != NULL && strstr(e->host_path, "/SYSTEM/ZQOWN.DATA") != NULL, "(SYSTEM)ZQOWN:DATA still opens SYSTEM's");
    if (fno >= 0100) mon_file_close(fno);
    /* Two own files fit the name: GFILI then looks in SYSTEM, and an exact SYSTEM name is taken (057405-057455,
     * NDInsight file-system-s3fs/routines/057173-GFILI/SEARCH-ORDER.md step 4). */
    make_user_file("SYSTEM", "ZQAMB.DATA");
    make_file("ZQAMB-A.DATA", 1);
    make_file("ZQAMB-B.DATA", 1);
    fno = mon_file_open("ZQAMB", "DATA", 1);
    e = fno >= 0100 ? mon_file_table_get(fno) : NULL;
    check(e != NULL && strstr(e->host_path, "/SYSTEM/ZQAMB.DATA") != NULL,
          "two own files fit ZQAMB: the whole name in SYSTEM is opened");
    if (fno >= 0100) mon_file_close(fno);
}

/* "(:USER)NAME", an empty directory part with a user: the main directory's user, as "(USER)NAME". Lane 2 (MON lane
 * low's boot 9c, probe M50E, 2026-12-25, as SYSTEM, 50B with T 3 and an empty type, as INSTALL-UNIQ gives
 * "(:DIALOG-SYS)DUMMY:"): a user that does not exist 047B, a file SYSTEM does not have 056B, a file SYSTEM has
 * opened as without the directory part. */
static void test_open_empty_directory_with_user(void) {
    int fno;
    OpenFileEntry* e;
    printf("== 50B (:USER)NAME: the user in the main directory ==\n");
    char ulist[700];
    FILE* uf;
    make_user_file("SYSTEM", "ZQ50E.MAC");
    /* The user list says which users exist; removed again at the end, so later tests see the root as before. */
    snprintf(ulist, sizeof ulist, "%s/" MON_CONFIG_USER_FILE, root);
    uf = fopen(ulist, "w");
    if (!uf) { check(0, "the user list can be made"); return; }
    fprintf(uf, "{ \"users\": [ { \"name\": \"%s\", \"directory_index\": 0, \"user_index\": 3 }, "
                "{ \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 } ] }",
            mon_config_get_current_user());
    fclose(uf);
    check(mon_file_open("(:ZQNOUSER)DUMMY:", "", 3) == MON_OPEN_NO_SUCH_USER, "(:ZQNOUSER)DUMMY: 047B, no such user (M50E 0)");
    check(mon_file_open("(:SYSTEM)ZQNOFILE:", "", 3) == -46, "(:SYSTEM)ZQNOFILE: 056B (M50E 1)");
    fno = mon_file_open("(:SYSTEM)ZQ50E:MAC", "", 3);
    e = fno >= 0100 ? mon_file_table_get(fno) : NULL;
    check(e != NULL && strstr(e->host_path, "/SYSTEM/ZQ50E.MAC") != NULL, "(:SYSTEM)ZQ50E:MAC opens SYSTEM's file (M50E 2)");
    if (fno >= 0100) mon_file_close(fno);
    remove(ulist);
}

/* 41B of a file 221B made with 62B pages, open for access 2 (probe M221P on lane 2, MON lane low's boot 9c,
 * 2026-12-25, as SYSTEM, ZQCF:DATA): header 150001B (used, open for write, written, 1), file type 000020B, open
 * now 1, opened 1, pages 0 62B, the last byte pointer 177777B 177777B (nothing written), file pointer high 0.
 * Words named from ObjectEntry (mon_file_table.h); the dates, the rights and the indexes are not compared. */
static void test_41B_object_entry_221B_file(void) {
    MonContext ctx;
    MonNd100 c;
    uint16_t fno;
    printf("== 41B of a file made by 221B with 62B pages, open for access 2 ==\n");
    char ulist[700];
    FILE* uf;
    /* 221B with a page count takes the pages from the user's quota in the user list; removed again at the end */
    snprintf(ulist, sizeof ulist, "%s/" MON_CONFIG_USER_FILE, root);
    uf = fopen(ulist, "w");
    if (!uf) { check(0, "the user list can be made"); return; }
    fprintf(uf, "{ \"users\": [ { \"name\": \"%s\", \"directory_index\": 0, \"user_index\": 3, "
                "\"ndfs.pages_reserved\": 1000, \"ndfs.pages_used\": 0 } ] }",
            mon_config_get_current_user());
    fclose(uf);
    m50_text(03200, "ZQCF41:DATA'");
    m50_mem[03300] = 0; m50_mem[03301] = 062;
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.x = 03200; c.t = 03300; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0221;
    {
        const MonResult r221 = mon_nd100_dispatch(&ctx, &c);
        printf("   221B: r %d skip %d A %06o halt %s\n", (int)r221, c.skip, c.a,
               ctx.halt_requested && ctx.halt_reason ? ctx.halt_reason : "-");
        check(r221 == MON_SUCCESS && c.skip == 1, "221B ZQCF41:DATA with 62B pages: made (M221P 01)");
    }
    check(nd100_open(&ctx, &c, "ZQCF41'", "DATA'", 2) == MON_SUCCESS && c.skip == 1, "50B access 2: open (M221P 02)");
    fno = (uint16_t)c.a;
    for (int i = 0; i < 040; i++) m50_mem[04000 + i] = 052525;
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = fno; c.a = 04000; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 041;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1, "41B: the skip (M221P 03)");
    check(m50_mem[04000] == 0150001, "word 0, the header: 150001B (M221P 03)");
    check(m50_mem[04016] == 000020, "word 14, the file type: 000020B (M221P 03)");
    check(m50_mem[04022] == 1 && m50_mem[04023] == 1, "words 18-19, open now and opened: 1 1 (M221P 03)");
    check(m50_mem[04032] == 0 && m50_mem[04033] == 062, "words 26-27, pages: 0 62B (M221P 03)");
    check(m50_mem[04034] == 0177777 && m50_mem[04035] == 0177777,
          "words 28-29, the last byte pointer of a file not written: 177777B 177777B (M221P 03)");
    check(m50_mem[04036] == 0, "word 30, the file pointer's high word: 0 (M221P 03)");
    printf("   41B words:"); for (int i = 0; i < 040; i++) printf(" %06o", m50_mem[04000 + i]); printf("\n");
    mon_file_close((int)fno);
    remove(ulist);
}

static void test_fullfilename_256B_abbreviation(void) {
    MonContext ctx;
    char sysdir[600], path[1024];
    const char* files[] = { "FORTRAN-LIB-K02.NRF", "EXCEPT-LIB-D02.NRF", "EXCEPT-TPS-D02.NRF", NULL };
    printf("== 256B FullFileName: an abbreviated name gives the stored one ==\n");
    snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
    mkdir(sysdir, 0700);
    for (int i = 0; files[i]; i++) {
        FILE* f;
        snprintf(path, sizeof path, "%s/%s", sysdir, files[i]);
        f = fopen(path, "wb");
        if (!f) { check(0, "the SYSTEM test files can be made"); return; }
        fputs("X", f);
        fclose(f);
    }
    make_file("MYLIB-A01.NRF", 1);

    const char* want1 = "(PACK-ONE:SYSTEM)FORTRAN-LIB-K02:NRF;1'";
    check(call_fullfilename_256B(&ctx, "(SYSTEM)FORTRAN-LIB", "NRF") == MON_SUCCESS,
          "(SYSTEM)FORTRAN-LIB:NRF is found");
    check(memcmp(&mock_mem[0x600], want1, strlen(want1)) == 0,
          "its full name is the stored one, FORTRAN-LIB-K02");

    const char* want2 = "(PACK-ONE:SYSTEM)EXCEPT-LIB-D02:NRF;1'";
    check(call_fullfilename_256B(&ctx, "EXCEPT-LIB", "NRF") == MON_SUCCESS,
          "an unqualified EXCEPT-LIB:NRF is found in SYSTEM");
    check(memcmp(&mock_mem[0x600], want2, strlen(want2)) == 0,
          "its full name names SYSTEM and EXCEPT-LIB-D02");

    const char* want3 = "(PACK-ONE:TESTUSER)MYLIB-A01:NRF;1'";
    check(call_fullfilename_256B(&ctx, "MYLIB", "NRF") == MON_SUCCESS,
          "MYLIB:NRF is found in the own user");
    check(memcmp(&mock_mem[0x600], want3, strlen(want3)) == 0,
          "its full name is MYLIB-A01 of the own user");

    check(call_fullfilename_256B(&ctx, "(SYSTEM)EXCEPT", "NRF") == MON_ERROR &&
              ctx.error_code == MON_ERR_AMBIGUOUS_FILE_NAME,
          "EXCEPT matches two files: 057B ambiguous");
    check(call_fullfilename_256B(&ctx, "(SYSTEM)NOSUCH", "NRF") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "no match: 056B");
    check(call_fullfilename_256B(&ctx, "(SYSTEM)FORTRAN-LIB-K02", "NRF") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], want1, strlen(want1)) == 0,
          "the whole name still gives the same full name");

    /* The type the caller gives in lower case comes back as stored, in upper case: COBOL-85-K01
     * asks 256B for CIO1 with default type "cob", and its listing on SINTRAN III (lane 2,
     * nd-lang BUGS.md P15) names "(PACK-ONE:LANE2)CIO1:COB;1"; ndmonlib gave CIO1:cob;1. */
    const char* want4 = "(PACK-ONE:TESTUSER)MYLIB-A01:NRF;1'";
    check(call_fullfilename_256B(&ctx, "MYLIB-A01", "nrf") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], want4, strlen(want4)) == 0,
          "MYLIB-A01 with type nrf: the stored type NRF (COBOL-85-K01's CIO1 with cob)");

    /* TERMINAL, as SINTRAN III answered it (nd-lang probe G256T, lane 2): the same full name,
     * with an empty type, for TERMINAL, TERMINAL:SYMB, TERMINAL with type DATA, and TERM. */
    const char* wantt = "(PACK-ONE:SYSTEM)TERMINAL:;1'";
    check(call_fullfilename_256B(&ctx, "TERMINAL", "SYMB") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], wantt, strlen(wantt)) == 0,
          "TERMINAL type SYMB: (PACK-ONE:SYSTEM)TERMINAL:;1 (G256T case 1)");
    check(call_fullfilename_256B(&ctx, "TERMINAL:SYMB", "SYMB") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], wantt, strlen(wantt)) == 0,
          "TERMINAL:SYMB: the same (G256T case 2)");
    check(call_fullfilename_256B(&ctx, "TERMINAL", "DATA") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], wantt, strlen(wantt)) == 0,
          "TERMINAL type DATA: the same (G256T case 3)");
    check(call_fullfilename_256B(&ctx, "TERM", "SYMB") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], wantt, strlen(wantt)) == 0,
          "TERM: the same (G256T case 4)");
}

/* 45B GTYPR (unit, typing, status, file number), as SINTRAN III VSX/500 L answered it
 * (lane 2, nd-lang probe G45, 2026-11-30): unit 1 N, status 3, file number 1; a file
 * number that is not open (110B) R with 002B and the outputs left as they were. */
static MonResult call_gtypr_45B(MonContext* ctx, uint32_t unit) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, unit);
    mock_write_word(NULL, 0x304, 07777u);
    mock_write_word(NULL, 0x308, 07777u);
    mock_write_word(NULL, 0x30C, 07777u);
    ctx->arg_count = 4;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x308;
    ctx->arg_addresses[3] = 0x30C;
    ctx->mon_number = 37u;                       /* 45B */
    return mon_dispatch(ctx);
}

static void test_gtypr_45B_as_sintran(void) {
    MonContext ctx;
    printf("== 45B GTYPR: the own terminal and a file that is not open ==\n");
    /* A file opened with access 3 (random read): TypeRing 40000B, status 0 (not open for
     * write), file number as given (nd-lang probe G41C case 4, lane 2). COBOL-85-K01 asks it
     * when it opens a file for input (CIO1); ndmonlib gave status 1. */
    {
        char path[1024];
        FILE* f;
        host_path_of(path, sizeof(path), "G41CD.DATA");
        f = fopen(path, "wb");
        if (f) { fputs("AB", f); fclose(f); }
        if (call_open(&ctx, 0, ACCESS_RAND_READ, "G41CD", "DATA") == MON_SUCCESS) {
            uint32_t fno = mock_read_word(NULL, 0x100);
            check(call_gtypr_45B(&ctx, fno) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 040000u
                  && mock_read_word(NULL, 0x308) == 0u && mock_read_word(NULL, 0x30C) == fno,
                  "45B on a file opened with access 3: 40000B, status 0, the file number (G41C)");
            mon_file_close((int)fno);
        } else {
            check(0, "the G41C test file opens with access 3");
        }
        unlink(path);
    }
    /* Unit 0, the call ADA's run-time makes in TEXT_IO's start-up: SINTRAN III answered as for
     * unit 1, before and after 336B function 0 (nd-lang probe G45Z cases 1 and 3, lane 2). */
    check(call_gtypr_45B(&ctx, 0u) == MON_SUCCESS && !ctx.error_flag &&
              mock_read_word(NULL, 0x304) == 0114054u && mock_read_word(NULL, 0x308) == 3u &&
              mock_read_word(NULL, 0x30C) == 1u,
          "unit 0: 114054B, status 3, file number 1, as unit 1 (G45Z)");
    check(call_gtypr_45B(&ctx, 1u) == MON_SUCCESS, "unit 1: normal return");
    check(mock_read_word(NULL, 0x308) == 3u, "unit 1: status 3 (open for write, terminal)");
    check(mock_read_word(NULL, 0x30C) == 1u, "unit 1: file number 1");
    check(mock_read_word(NULL, 0x304) == 0114054u,
          "unit 1: TYPRING 114054B, as SINTRAN III gave it (bit 15 5IOBT set)");
    check(call_gtypr_45B(&ctx, 0110u) == MON_ERROR && ctx.error_code == MON_ERR_BAD_FILE_NUMBER,
          "unit 110B, not open: 002B");
    check(mock_read_word(NULL, 0x304) == 07777u && mock_read_word(NULL, 0x308) == 07777u &&
              mock_read_word(NULL, 0x30C) == 07777u,
          "unit 110B: the outputs are left as they were");
    /* an open mass-storage file: TYPRING 40000B (bit 14 5RFILE), as SINTRAN III gave it
     * for the scratch file */
    make_file("GTYPR.DATA", 10);
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "GTYPR", "DATA") != MON_SUCCESS) {
        check(0, "the file for 45B opens");
        return;
    }
    {
        uint32_t fno = mock_read_word(NULL, 0x100);
        /* an entry whose device number is a terminal's (read from a pack) is still a file */
        mon_file_table_get((int)fno)->object_entry.device_number = 1u;
        check(call_gtypr_45B(&ctx, fno) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 040000u &&
              (mock_read_word(NULL, 0x308) & 2u) == 0u, "open file with device number 1: a file");
        mon_file_table_get((int)fno)->object_entry.device_number = 0u;
        check(call_gtypr_45B(&ctx, fno) == MON_SUCCESS, "open file: normal return");
        check(mock_read_word(NULL, 0x304) == 040000u, "open file: TYPRING 40000B");
        check(mock_read_word(NULL, 0x30C) == fno, "open file: its own file number");
        mon_file_close((int)fno);
    }
}

/* DELETE-FILE through 70B and 54B DeleteFile: one delete routine (mon_file_delete), as
 * SINTRAN III VSX/500 L did it (nd-lang tests/moncall M70 cases 13 to 28, lane 2, the same
 * from the ND-500 and the ND-100): deleted with nothing printed; each refusal printed after
 * an empty line, no error return, the program goes on. 54B gives the same numbers as its
 * error return. What was not measured stops by name. */
static void write_user_list(const char* text) {
    char path[1024];
    FILE* f;
    snprintf(path, sizeof path, "%s/%s", root, MON_CONFIG_USER_FILE);
    f = fopen(path, "w");
    if (!f) { check(0, "the user list can be made"); return; }
    fputs(text, f);
    fclose(f);
}
static void make_user_file(const char* user, const char* name) {
    char path[1024];
    FILE* f;
    snprintf(path, sizeof path, "%s/%s", root, user);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/%s/%s", root, user, name);
    f = fopen(path, "wb");
    if (f) fclose(f);
}
static int user_file_there(const char* user, const char* name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s/%s", root, user, name);
    return access(path, F_OK) == 0;
}
static int file_there(const char* name) {
    char path[1024];
    host_path_of(path, sizeof path, name);
    return access(path, F_OK) == 0;
}
/* 217B GetAllFileIndexes in the five-argument monitor form the MON-CALL-LIB-A00 library
 * gives for the measured probes' six-argument MONITOR_CALL (nd-lang G2K, traced in nd500x):
 * FileNo at 0x300, DirIndex, UserIndex, ObjectIndex at 0x304..0x30C, SysId at 0x310 (16
 * bytes), every output word set to 123456B first. NARGS 4 is the manual's local form. */
static MonResult call_217B_n(MonContext* ctx, uint32_t file_no, uint32_t nargs) {
    uint32_t i;
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, file_no);
    for (i = 1; i < 8; i++) mock_write_word(NULL, 0x300u + 4u * i, 0123456u);
    ctx->arg_count = nargs;
    for (i = 0; i < 5; i++) ctx->arg_addresses[i] = 0x300u + 4u * i;
    ctx->mon_number = 0217;
    return mon_dispatch(ctx);
}
static MonResult call_217B(MonContext* ctx, uint32_t file_no) {
    return call_217B_n(ctx, file_no, 5);
}
/* Open NAME:DATA (a new file when quoted) and give its number; 0 when it failed. */
static uint32_t open_217(const char* name, uint32_t access) {
    MonContext ctx;
    if (call_open(&ctx, 0, access, name, "DATA") != MON_SUCCESS) return 0;
    return mock_read_word(NULL, 0x100);
}
/* 217B on an open file: normal return, and dir (bit 7 clear: local), user, object as given;
 * SysId not written for a local file (manual page 221: SysId is the 5th argument "if bit 7
 * is set"; what SINTRAN III puts there for a local file was not measured, BUGS.md M29). */
static void expect_217B(uint32_t fn, unsigned dir, unsigned usr, unsigned obj, const char* what) {
    MonContext ctx;
    MonResult r = call_217B(&ctx, fn);
    check(r == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
          mock_read_word(NULL, 0x304) == dir && mock_read_word(NULL, 0x308) == usr &&
          mock_read_word(NULL, 0x30C) == obj && mock_read_word(NULL, 0x310) == 0123456u &&
          mock_read_word(NULL, 0x314) == 0123456u, what);
}
static int users_json_has(const char* text) {
    char path[1024];
    char buf[4096];
    size_t n;
    FILE* f;
    snprintf(path, sizeof path, "%s/%s", root, MON_CONFIG_USER_FILE);
    f = fopen(path, "rb");
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, text) != NULL;
}
/* USERS.JSON gives the user ndfs.pages_used n, as written by hand (": n") or by cJSON (":\tn",
 * the form after ndmonlib writes the file, e.g. for a new file's object index). */
static int users_json_pages_used(long n) {
    char a[64], b[64];
    snprintf(a, sizeof a, "\"ndfs.pages_used\": %ld", n);
    snprintf(b, sizeof b, "\"ndfs.pages_used\":\t%ld", n);
    return users_json_has(a) || users_json_has(b);
}

/* 217B GetAllFileIndexes: the error numbers SINTRAN III gave (nd-lang probe G217, lane 2),
 * and the object indexes ndmonlib hands out and keeps in USERS.JSON: first sight, the same
 * number again and after the file is closed and opened (as SINTRAN gave), across a new run
 * (the file table reset, the numbers read back from USERS.JSON), two users, a deleted file
 * whose number is free again, and a broken USERS.JSON (stop by name, file not rewritten). */
static void test_guioi_217B(void) {
    MonContext ctx;
    uint32_t a, b, s;
    printf("== 217B GetAllFileIndexes ==\n");
    write_user_list("{ \"comment\": \"kept\",\n  \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"G217U\", \"directory_index\": 0, \"user_index\": 9 }\n"
                    "] }\n");
    /* A user of its own with an empty folder: a new file gets the lowest free number of all
     * the files in its user's folder (object_index_at_create), so the other tests' files in
     * TESTUSER's folder would take the low numbers. */
    {
        char dir[1024];
        snprintf(dir, sizeof dir, "%s/G217U", root);
        mkdir(dir, 0700);
    }
    mon_config_set_current_user("G217U");

    /* not an open file: -1 127B; 0 132B; 1, 77B, 200B 133B; outputs not written */
    check(call_217B(&ctx, 0xFFFFFFFFu) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NUMBER_RANGE &&
          mock_read_word(NULL, 0x304) == 0123456u, "217B -1: 127B, nothing written");
    check(call_217B(&ctx, 0) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN, "217B 0: 132B");
    check(call_217B(&ctx, 1) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE, "217B 1: 133B");
    check(call_217B(&ctx, 077) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE, "217B 77B: 133B");
    check(call_217B(&ctx, 0200) == MON_ERROR && ctx.error_code == MON_ERR_NOT_MASS_STORAGE, "217B 200B: 133B");

    /* first sight: 0, then 1, stored under the user; the same again */
    a = open_217("\"G217-A\"", ACCESS_SEQ_WRITE);
    b = open_217("\"G217-B\"", ACCESS_SEQ_WRITE);
    check(a != 0 && b != 0, "two new files open");
    expect_217B(a, 0, 9, 0, "217B first sight of G217-A: 0 9 0");
    expect_217B(b, 0, 9, 1, "217B first sight of G217-B: 0 9 1");
    expect_217B(a, 0, 9, 0, "217B G217-A again: the same 0");
    check(call_217B_n(&ctx, b, 4) == MON_SUCCESS && mock_read_word(NULL, 0x304) == 0u &&
              mock_read_word(NULL, 0x308) == 9u && mock_read_word(NULL, 0x30C) == 1u &&
              mock_read_word(NULL, 0x310) == 0123456u,
          "217B in the manual's four-argument form: the three indexes, nothing after them");
    check(users_json_has("\"G217-A:DATA\":\t0") && users_json_has("\"G217-B:DATA\":\t1") &&
          users_json_has("\"comment\":\t\"kept\""), "USERS.JSON holds both numbers and the comment");

    /* closed: 132B; opened again: the same number */
    mon_file_close((int)a);
    check(call_217B(&ctx, a) == MON_ERROR && ctx.error_code == MON_ERR_FILE_NOT_OPEN,
          "217B on a closed number: 132B");
    a = open_217("G217-A", ACCESS_SEQ_READ);
    expect_217B(a, 0, 9, 0, "217B G217-A closed and opened again: the same 0");

    /* a new run: the file table starts empty, the numbers come back from USERS.JSON */
    mon_file_table_reset();
    b = open_217("G217-B", ACCESS_SEQ_READ);
    expect_217B(b, 0, 9, 1, "217B G217-B in a new run: the same 1");

    /* two users: SYSTEM's file gets SYSTEM's indexes and its own numbers from 0 */
    make_user_file("SYSTEM", "LIB.DATA");
    s = open_217("(SYSTEM)LIB", ACCESS_SEQ_READ);
    check(s != 0, "SYSTEM's file opens");
    expect_217B(s, 0, 0, 0, "217B (SYSTEM)LIB:DATA: 0 0 0, numbers per user");
    mon_file_table_reset();

    /* a deleted file: its number is free again for the next new file */
    {
        char why[200];
        check(mon_file_delete("G217-A:DATA", why, sizeof why) == 0, "G217-A deleted");
        check(!users_json_has("G217-A:DATA"), "the deleted file's number is out of USERS.JSON");
        a = open_217("\"G217-C\"", ACCESS_SEQ_WRITE);
        expect_217B(a, 0, 9, 0, "217B new G217-C after the delete: the free number 0");
        mon_file_table_reset();
    }

    /* a broken USERS.JSON: stopped by name, the file not rewritten */
    write_user_list("{ \"users\": [ { \"name\": \"G217U\", ");
    b = open_217("G217-B", ACCESS_SEQ_READ);
    check(call_217B(&ctx, b) == MON_ERROR && ctx.halt_requested && ctx.halt_reason &&
          strstr(ctx.halt_reason, "217B") != NULL, "217B with a broken USERS.JSON: stopped by name");
    check(users_json_has("{ \"users\": [ { \"name\": \"G217U\", ") && !users_json_has("G217-"),
          "the broken USERS.JSON is left as it was");
    /* a bad object_indexes list: no number is guessed */
    write_user_list("{ \"users\": [ { \"name\": \"G217U\", \"directory_index\": 0, \"user_index\": 9,"
                    " \"object_indexes\": { \"X:DATA\": -1 } } ] }");
    check(call_217B(&ctx, b) == MON_ERROR && ctx.halt_requested, "217B with a bad object index: stopped");
    mon_file_table_reset();
    mon_config_set_current_user("TESTUSER");
}


/* 217B on the terminal's scratch file, ND-100 form: nd-lang probe MPAJ on lane 2 (SYSTEM, terminal 1,
 * docs/measurements/round23-lane2-2026-12-13.md) gave the skip, T 4 (directory 0, user 4: SCRATCH on
 * that pack), X 0 for (SCRATCH)SCRATCH01:DATA on 100B. SCRATCH is a user like any other, so its user
 * index comes from USERS.JSON and the object index is handed out as for any file. */
static void test_guioi_217B_terminal_scratch(void) {
    MonContext ctx;
    MonArgs_217B a;
    printf("== 217B on the terminal's scratch file ==\n");
    int keep = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"SCRATCH\", \"directory_index\": 0, \"user_index\": 4 }\n"
                    "] }\n");
    mon_file_table_reset();
    check(mon_ensure_scratch_file() == 0100, "the terminal scratch file is 100B");
    init_ctx(&ctx);
    memset(&a, 0, sizeof a);
    a.FileNo = 0100;
    a.DirUserIndex = 0123456u;
    a.ObjectIndex = 0123456u;
    check(mon_work_217B_GetAllFileIndexes(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested &&
              !ctx.error_flag && a.DirUserIndex == 4u && a.ObjectIndex == 0u,
          "217B 100B (SCRATCH)SCRATCH01: T 4, X 0 (MPAJ)");
    /* no SCRATCH user in USERS.JSON: stopped by name, no index guessed */
    write_user_list("{ \"users\": [ { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 } ] }\n");
    init_ctx(&ctx);
    a.FileNo = 0100;
    check(mon_work_217B_GetAllFileIndexes(&ctx, &a) == MON_ERROR && ctx.halt_requested,
          "217B 100B with no SCRATCH user: stopped by name");
    mon_file_table_reset();
    mon_config_set_auto_scratch_64(keep);
}

/* 214B GetUserName, three arguments: UserName at 0x300 (16 bytes, set to 43B first),
 * DirectoryIndex at 0x340, UserIndex at 0x344. */
static MonResult call_214B(MonContext* ctx, uint32_t dir, uint32_t usr, uint32_t nargs) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memset(&mock_mem[0x300], 043, 16);
    mock_write_word(NULL, 0x340, dir);
    mock_write_word(NULL, 0x344, usr);
    ctx->arg_count = nargs;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x340;
    ctx->arg_addresses[2] = 0x344;
    ctx->arg_addresses[3] = 0x348;
    ctx->arg_addresses[4] = 0x380;
    ctx->mon_number = 140u;                      /* 214B */
    return mon_dispatch(ctx);
}
/* A new program run: the front end sets the running domain. */
static void new_run_214B(void) {
    MonDomainInfo d;
    memset(&d, 0, sizeof d);
    strcpy(d.owner, "TESTUSER");
    strcpy(d.name, "G214");
    d.segment_mask = 2u;
    d.known = 1;
    mon_config_set_domain(&d);
}
static int name_is_214B(const char* want) {
    char buf[16];
    size_t n = strlen(want);
    memset(buf, 0, sizeof buf);
    memcpy(buf, want, n);
    buf[n] = '\'';
    return memcmp(&mock_mem[0x300], buf, 16) == 0;
}
static int untouched_214B(void) {
    int i;
    for (i = 0; i < 16; i++) if (mock_mem[0x300 + i] != 043) return 0;
    return 1;
}

/* 336B TerminalFunction: a function ndmonlib does not carry out stops the program by name.
 * Function 0 (set own terminal), array size 1, is what ADA's run-time calls in TEXT_IO's
 * start-up; ndmonlib answered it 174B, which nothing measured, and ADA raised PROGRAM_ERROR
 * (nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md section 4). */
static int32_t last_w1_336B;
static void mock_set_error_code_336B(void* cpu, int32_t code) { (void)cpu; last_w1_336B = code; }
static MonResult call_336B(MonContext* ctx, uint32_t func, uint32_t size, uint32_t dev) {
    init_ctx(ctx);
    ctx->set_error_code = mock_set_error_code_336B;
    last_w1_336B = -1;
    memset(mock_mem, 0, sizeof(mock_mem));
    mock_write_word(NULL, 0x300, func);
    mock_write_word(NULL, 0x304, size);
    mock_write_word(NULL, 0x310, dev);           /* array word 0 */
    mock_write_word(NULL, 0x320, 0123456u);      /* Status2, as the probe set it */
    ctx->arg_count = 4;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x310;
    ctx->arg_addresses[3] = 0x320;
    ctx->mon_number = 0336u;
    return mon_dispatch(ctx);
}
/* 336B functions 0 and 1 as SINTRAN III answered (nd-lang probe G336, lane 2,
 * docs/measurements/moncall-237b-214b-2026-12-01.md section 4): function 0 with device 1 or 0
 * and function 1, array size 1: normal, array unchanged; size 0: 354B; device 777B: 240B.
 * Every other function, and any case not measured, stops by name. */
static void test_iomty_336B_unknown_function_stops(void) {
    MonContext ctx;
    printf("== 336B functions 0 and 1; others stop by name ==\n");
    check(call_336B(&ctx, 0, 1, 1) == MON_SUCCESS && !ctx.error_flag &&
          mock_read_word(NULL, 0x310) == 1u && last_w1_336B == 0,
          "336B function 0, device 1: normal, W1 0 (G336 case 1: function value 0)");
    check(mock_read_word(NULL, 0x320) == 0123456u, "336B function 0: Status2 not written (G336 case 1)");
    check(call_336B(&ctx, 0, 0, 1) == MON_ERROR && mock_read_word(NULL, 0x320) == 0123456u,
          "336B function 0, size 0: Status2 not written (G336 case 5)");
    check(call_336B(&ctx, 1, 1, 0) == MON_SUCCESS && !ctx.error_flag, "336B function 1: normal (G336 case 2)");
    check(call_336B(&ctx, 0, 1, 0) == MON_SUCCESS && !ctx.error_flag, "336B function 0, device 0: normal (G336 case 3)");
    check(call_336B(&ctx, 0, 0, 1) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0354,
          "336B function 0, size 0: 354B (G336 case 5)");
    check(call_336B(&ctx, 0, 1, 0777) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0240,
          "336B function 0, device 777B: 240B (G336 case 6)");
    check(call_336B(&ctx, 0, 1, 5) == MON_ERROR && ctx.halt_requested,
          "336B function 0, device 5 (not measured): stopped by name");
    check(call_336B(&ctx, 4, 1, 1) == MON_ERROR && ctx.halt_requested,
          "336B function 4: stopped by name, no made-up error code");

    /* Function 12B with the array [1, 0] (set 8-bit unmodified I/O) on the console, whose line
     * has 7-bit characters (TINFO 58BIT clear): 356B NOT 8 BITS CHARACTER LENGTH, the mode not
     * changed, and a byte with bit 7 still reaches the terminal without it (nd-lang probe G336P,
     * lane 2: 301B written with 2B came as 101B before and after the call). The ND Linker B01
     * calls it at start; before, ndmonlib set 8-bit mode and the next program's bytes went out
     * with their top bit (COBOL-85-K01 CIO1 after the linker). */
    mon_set_eight_bit_io(1u, false);
    check(call_336B(&ctx, 012, 2, 1) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0356,
          "336B function 12B [1, 0] on a 7-bit console: 356B (G336P)");
    check(!mon_get_eight_bit_io(1u), "336B function 12B refused: 8-bit mode not set (G336P)");
    /* The device word and the status word choose nothing on a 7-bit line: [47B, 0], [47B, 1], [1, 0], [0, 0],
     * [44B, 0] and [1, 1] all gave 356B, on terminal 1 and on terminal 39 (47B), from an ND-100 program (nd-lang
     * probe MONIG, commands MNG2, docs/measurements/terminal-8bit-other-terminal-2026-12-12.md). LINKER-B01 in a
     * sintranx desktop window passes its own terminal, [44B, 0] (BUGS M127). */
    check(call_336B(&ctx, 012, 2, 044) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0356,
          "336B function 12B [44B, 0]: 356B, not a stop (MONIG E)");
    check(call_336B(&ctx, 012, 2, 047) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0356,
          "336B function 12B [47B, 0]: 356B (MONIG A)");
    check(call_336B(&ctx, 012, 2, 0) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0356,
          "336B function 12B [0, 0]: 356B (MONIG D)");
    (void)call_336B(&ctx, 012, 2, 047);
    mock_write_word(NULL, 0x314, 1u);
    ctx.halt_requested = false;
    ctx.error_code = 0;
    check(mon_dispatch(&ctx) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0356,
          "336B function 12B [47B, 1]: 356B (MONIG B)");
}

/* 214B GetUserName as SINTRAN III answered (nd-lang probes G2A to G2J, lane 2): the name,
 * an apostrophe and zero bytes to 16; 250B for a slot no user holds, 26B for a directory
 * index no user has; five arguments (21B) and a name of 16 characters stop by name. A
 * second call in the same program answers as the first (ADA-COMPILER-A00 on lane 2,
 * 2026-12-01); the 260B G2A/G2B saw came through MON-CALL-LIB-A00. */
/* 241B from an ND-500 program as a direct call (nd-lang probe M2NY on lane 2): the name and the project password are
 * descriptors [count:4][address:4], the password word and the user type plain 32-bit words. The descriptors at
 * 0x600/0x608, the texts at 0x640/0x680, the password word at 0x610, the type at 0x614 (12345670123B before). */
static MonResult call_241B_nd500(MonContext *ctx, const char *name, uint32_t word)
{
    init_ctx(ctx);
    memset(&mock_mem[0x600], 0, 0x100);
    const size_t n = strlen(name);
    memcpy(&mock_mem[0x640], name, n);
    mock_mem[0x640 + n] = 047;
    memcpy(&mock_mem[0x680], "XYZ'", 4);
    mock_write_word(NULL, 0x600, (uint32_t)(n + 1u));
    mock_write_word(NULL, 0x604, 0x640);
    mock_write_word(NULL, 0x608, 4u);
    mock_write_word(NULL, 0x60C, 0x680);
    mock_write_word(NULL, 0x610, word);
    mock_write_word(NULL, 0x614, 012345670123u);
    ctx->arg_count = 4;
    ctx->arg_addresses[0] = 0x600;
    ctx->arg_addresses[1] = 0x610;
    ctx->arg_addresses[2] = 0x608;
    ctx->arg_addresses[3] = 0x614;
    ctx->mon_number = 0241;
    return mon_dispatch(ctx);
}

static void test_241B_nd500(void)
{
    MonContext ctx;
    MonResult r;
    printf("== 241B NewUser from an ND-500 program ==\n");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 }\n"
                    "] }\n");
    MonSession *s = mon_session();
    char was[sizeof s->user], old[sizeof s->old_user];
    snprintf(was, sizeof was, "%s", s->user);
    snprintf(old, sizeof old, "%s", s->old_user);
    snprintf(s->user, sizeof s->user, "%s", "SYSTEM");
    s->old_user[0] = '\0';
    r = call_241B_nd500(&ctx, "NOSUCH", 0);
    check(!ctx.halt_requested && r == MON_ERROR && ctx.error_code == 047 &&
              mock_read_word(NULL, 0x614) == 012345670123u,
          "ND-500 241B NOSUCH: W1 047B, the type not written (M2NY 1)");
    r = call_241B_nd500(&ctx, "RONNY", 1);
    check(!ctx.halt_requested && r == MON_ERROR && ctx.error_code == 060 &&
              mock_read_word(NULL, 0x614) == 012345670123u,
          "ND-500 241B RONNY, word 1: W1 060B (M2NY 2)");
    r = call_241B_nd500(&ctx, "SYS", 0);
    check(!ctx.halt_requested && r == MON_SUCCESS && mock_read_word(NULL, 0x614) == 2u &&
              strcmp(s->user, "SYSTEM") == 0,
          "ND-500 241B SYS: W1 0, the type 2 in all 32 bits (M2NY 3)");
    r = call_241B_nd500(&ctx, "RONNY", 0);
    check(!ctx.halt_requested && r == MON_SUCCESS && mock_read_word(NULL, 0x614) == 0u &&
              strcmp(s->user, "RONNY") == 0,
          "ND-500 241B RONNY, word 0: W1 0, the type 0, the user RONNY (M2NY 4)");
    r = call_241B_nd500(&ctx, "SYSTEM", 0);
    check(!ctx.halt_requested && r == MON_ERROR && ctx.error_code == 025 &&
              mock_read_word(NULL, 0x614) == 012345670123u,
          "ND-500 241B by RONNY after the NewUser: W1 025B (M2NY 5)");
    snprintf(s->user, sizeof s->user, "%s", was);
    snprintf(s->old_user, sizeof s->old_user, "%s", old);
    mon_config_set_domain(NULL);
}
/* 256B after 241B NewUser (nd-lang probe M2NF on lane 2, run as SYSTEM, 2026-12-23): the own directory is the user
 * the program has become, then SYSTEM. BACKUP-SERV is only UTILITY's, FMAC-1408D only SYSTEM's, LINKAGE-LOAD only
 * UTILITY's. As SYSTEM: BACKUP-SERV 056B, FMAC-1408D found in SYSTEM, LINKAGE-LOAD 056B. After 241B UTILITY:
 * BACKUP-SERV and LINKAGE-LOAD found in UTILITY, FMAC-1408D in SYSTEM. After 242B OldUser: BACKUP-SERV 056B. */
static MonResult m2_regs(MonContext *ctx, MonNd100 *c, uint16_t mon, uint16_t a, uint16_t d,
                         uint16_t t, uint16_t x);
static void test_fullfilename_256B_after_241B(void)
{
    MonContext ctx;
    MonNd100 c100;
    char dir[600], path[1024];
    const char *made[][2] = {{"SYSTEM", "FMAC-1408D.PROG"},
                             {"UTILITY", "BACKUP-SERV-I05.PROG"},
                             {"UTILITY", "LINKAGE-LOAD-H02.UTIL"},
                             {"SYSTEM", "QQAB-ONE.DATA"},
                             {"UTILITY", "QQAB-TWO.DATA"},
                             {"SYSTEM", "QQXY.DATA"},
                             {"UTILITY", "QQXY.DATA"},
                             {NULL, NULL}};
    printf("== 256B FullFileName after 241B NewUser (M2NF) ==\n");
    for (int i = 0; made[i][0]; i++)
    {
        FILE *f;
        snprintf(dir, sizeof dir, "%s/%s", root, made[i][0]);
        mkdir(dir, 0700);
        snprintf(path, sizeof path, "%s/%s", dir, made[i][1]);
        f = fopen(path, "wb");
        if (!f)
        {
            check(0, "the M2NF test files can be made");
            return;
        }
        fputs("X", f);
        fclose(f);
    }
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"UTILITY\", \"directory_index\": 0, \"user_index\": 2 }\n"
                    "] }\n");
    MonSession *s = mon_session();
    char was[sizeof s->user], old[sizeof s->old_user];
    snprintf(was, sizeof was, "%s", s->user);
    snprintf(old, sizeof old, "%s", s->old_user);
    snprintf(s->user, sizeof s->user, "%s", "SYSTEM");
    s->old_user[0] = '\0';
    const char *fmac = "(PACK-ONE:SYSTEM)FMAC-1408D:PROG;1'";
    const char *bsrv = "(PACK-ONE:UTILITY)BACKUP-SERV-I05:PROG;1'";
    const char *link = "(PACK-ONE:UTILITY)LINKAGE-LOAD-H02:UTIL;1'";
    check(call_fullfilename_256B(&ctx, "BACKUP-SERV", "") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "as SYSTEM: BACKUP-SERV 056B (M2NF 1)");
    check(call_fullfilename_256B(&ctx, "FMAC-1408D", "") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], fmac, strlen(fmac)) == 0,
          "as SYSTEM: FMAC-1408D in SYSTEM (M2NF 2)");
    check(call_fullfilename_256B(&ctx, "LINKAGE-LOAD", "") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "as SYSTEM: LINKAGE-LOAD 056B (M2NF 3)");
    check(call_241B_nd500(&ctx, "UTILITY", 0) == MON_SUCCESS && strcmp(s->user, "UTILITY") == 0,
          "241B UTILITY: skip (M2NF 4)");
    check(call_fullfilename_256B(&ctx, "BACKUP-SERV", "") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], bsrv, strlen(bsrv)) == 0,
          "after 241B: BACKUP-SERV in UTILITY (M2NF 5)");
    if (memcmp(&mock_mem[0x600], bsrv, strlen(bsrv)) != 0)
        printf("     got error %d '%.48s'\n", ctx.error_code, (const char *)&mock_mem[0x600]);
    check(call_fullfilename_256B(&ctx, "FMAC-1408D", "") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], fmac, strlen(fmac)) == 0,
          "after 241B: FMAC-1408D in SYSTEM (M2NF 6)");
    check(call_fullfilename_256B(&ctx, "LINKAGE-LOAD", "") == MON_SUCCESS &&
              memcmp(&mock_mem[0x600], link, strlen(link)) == 0,
          "after 241B: LINKAGE-LOAD in UTILITY (M2NF 7)");
    /* A name that fits a file of the own user and one of SYSTEM (nd-lang probe M2NG, lane 2 as SYSTEM after 241B
     * UTILITY, 2026-12-23; the QQ files put on the pack with ndtool): QQAB (UTILITY's QQAB-TWO, SYSTEM's QQAB-ONE) gave
     * UTILITY's, not 057B; QQXY (the whole name in both) UTILITY's; QQAB-O SYSTEM's; QQAB-T UTILITY's. After 242B
     * QQAB and QQXY gave SYSTEM's. So SYSTEM is looked in only when the own user has no match. */
    {
        static const char *const ng[4][2] = {{"QQAB", "(PACK-ONE:UTILITY)QQAB-TWO:DATA;1'"},
                                             {"QQXY", "(PACK-ONE:UTILITY)QQXY:DATA;1'"},
                                             {"QQAB-O", "(PACK-ONE:SYSTEM)QQAB-ONE:DATA;1'"},
                                             {"QQAB-T", "(PACK-ONE:UTILITY)QQAB-TWO:DATA;1'"}};
        for (int k = 0; k < 4; k++)
        {
            char what[96];
            const MonResult r = call_fullfilename_256B(&ctx, ng[k][0], "");
            snprintf(what, sizeof what, "after 241B: %s gives %s (M2NG %d)", ng[k][0], ng[k][1],
                     k + 2);
            if (r != MON_SUCCESS || memcmp(&mock_mem[0x600], ng[k][1], strlen(ng[k][1])) != 0)
                printf("     got %d error %d '%.48s'\n", (int)r, ctx.error_code,
                       (const char *)&mock_mem[0x600]);
            check(r == MON_SUCCESS && memcmp(&mock_mem[0x600], ng[k][1], strlen(ng[k][1])) == 0,
                  what);
        }
    }
    check(m2_regs(&ctx, &c100, 0242, 047, 021, 0224, 0254) == MON_SUCCESS && c100.skip == 1 &&
              c100.a == 047 && strcmp(s->user, "SYSTEM") == 0,
          "242B OldUser from the ND-100: skip, A as loaded, back to SYSTEM (M2NF 10; A: boot 33)");
    check(call_fullfilename_256B(&ctx, "BACKUP-SERV", "") == MON_ERROR &&
              ctx.error_code == MON_ERR_NO_SUCH_FILE_NAME,
          "after 242B: BACKUP-SERV 056B again (M2NF 11)");
    {
        const char *qa = "(PACK-ONE:SYSTEM)QQAB-ONE:DATA;1'";
        const char *qx = "(PACK-ONE:SYSTEM)QQXY:DATA;1'";
        check(call_fullfilename_256B(&ctx, "QQAB", "") == MON_SUCCESS &&
                  memcmp(&mock_mem[0x600], qa, strlen(qa)) == 0,
              "after 242B: QQAB gives SYSTEM's QQAB-ONE (M2NG 7)");
        check(call_fullfilename_256B(&ctx, "QQXY", "") == MON_SUCCESS &&
                  memcmp(&mock_mem[0x600], qx, strlen(qx)) == 0,
              "after 242B: QQXY gives SYSTEM's (M2NG 10)");
    }
    snprintf(s->user, sizeof s->user, "%s", was);
    snprintf(s->old_user, sizeof s->old_user, "%s", old);
    for (int i = 0; made[i][0]; i++)
    {
        snprintf(path, sizeof path, "%s/%s/%s", root, made[i][0], made[i][1]);
        unlink(path);
    }
    snprintf(path, sizeof path, "%s/UTILITY", root);
    rmdir(path);
    snprintf(path, sizeof path, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(path);
}

static void test_gusna_214B(void) {
    MonContext ctx;
    printf("== 214B GetUserName ==\n");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"FLOPPY-USER\", \"directory_index\": 0, \"user_index\": 1 },\n"
                    "  { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 9 },\n"
                    "  { \"name\": \"ABCDEFGHIJKLMNOP\", \"directory_index\": 0, \"user_index\": 12 }\n"
                    "] }\n");
    new_run_214B();
    check(call_214B(&ctx, 0, 0, 3) == MON_SUCCESS && !ctx.error_flag && name_is_214B("SYSTEM"),
          "214B (0,0): SYSTEM' and zero bytes");
    /* ADA-COMPILER-A00 on lane 2 (nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md
     * section 3): five 214B calls in one compile, each a normal return with the name. */
    check(call_214B(&ctx, 0, 9, 3) == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
          name_is_214B("LANE2"), "214B second call in one program: LANE2' as the first");
    check(call_214B(&ctx, 0, 0, 3) == MON_SUCCESS && !ctx.error_flag && name_is_214B("SYSTEM"),
          "214B third call in one program: SYSTEM'");
    /* ADA-COMPILER-A00 passes UserName as a descriptor (16, address); SINTRAN III wrote the
     * 16 bytes at the address in it (lane 2: argument word 20B, bytes at 08002ECCH). */
    {
        int ok = 1, i;
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        memset(&mock_mem[0x400], 043, 16);
        mock_write_word(NULL, 0x300, 16u);
        mock_write_word(NULL, 0x304, 0x400u);
        mock_write_word(NULL, 0x340, 0u);
        mock_write_word(NULL, 0x344, 9u);
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x300;
        ctx.arg_addresses[1] = 0x340;
        ctx.arg_addresses[2] = 0x344;
        ctx.mon_number = 140u;
        check(mon_dispatch(&ctx) == MON_SUCCESS && !ctx.error_flag, "214B with a descriptor: normal");
        if (memcmp(&mock_mem[0x400], "LANE2'", 6) != 0) ok = 0;
        for (i = 6; i < 16; i++) if (mock_mem[0x400 + i] != 0) ok = 0;
        check(ok, "214B with a descriptor: LANE2' at the descriptor's address");
        check(mock_read_word(NULL, 0x300) == 16u && mock_read_word(NULL, 0x304) == 0x400u,
              "214B with a descriptor: the descriptor itself unchanged");
    }
    new_run_214B();
    check(call_214B(&ctx, 0, 1, 3) == MON_SUCCESS && name_is_214B("FLOPPY-USER"), "214B (0,1): FLOPPY-USER'");
    new_run_214B();
    check(call_214B(&ctx, 0, 9, 3) == MON_SUCCESS && name_is_214B("LANE2"), "214B (0,11B): LANE2'");
    new_run_214B();
    check(call_214B(&ctx, 0, 0377, 3) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 0250 &&
          untouched_214B(), "214B (0,377B): 250B, nothing written");
    new_run_214B();
    check(call_214B(&ctx, 1, 0, 3) == MON_ERROR && !ctx.halt_requested && ctx.error_code == 026 &&
          untouched_214B(), "214B (1,0): 26B, nothing written");
    new_run_214B();
    check(call_214B(&ctx, 0, 0, 5) == MON_ERROR && ctx.halt_requested && untouched_214B(),
          "214B with five arguments, the name not a descriptor: stopped by name");
    /* Five arguments as a direct call, the name a descriptor [16][address], remote flag 0 (nd-lang probe M2U5 on
     * lane 2, (0,0) and (0,11B)): the normal return with W1 1015B, nothing written. */
    for (uint32_t u = 0; u < 2u; u++)
    {
        new_run_214B();
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        memset(&mock_mem[0x300], 043, 16);
        memset(&mock_mem[0x500], 043, 64);
        mock_write_word(NULL, 0x400, 16u);
        mock_write_word(NULL, 0x404, 0x300u);
        mock_write_word(NULL, 0x408, 64u);
        mock_write_word(NULL, 0x40C, 0x500u);
        mock_write_word(NULL, 0x340, 0u);
        mock_write_word(NULL, 0x344, u ? 9u : 0u);
        mock_write_word(NULL, 0x348, 0u);
        ctx.arg_count = 5;
        ctx.arg_addresses[0] = 0x400;
        ctx.arg_addresses[1] = 0x340;
        ctx.arg_addresses[2] = 0x344;
        ctx.arg_addresses[3] = 0x348;
        ctx.arg_addresses[4] = 0x408;
        ctx.mon_number = 140u;
        ctx.set_i1 = mock_set_i1;
        last_i1 = 0u;
        const int ok = mon_dispatch(&ctx) == MON_SUCCESS && !ctx.halt_requested &&
                       last_i1 == 01015u && untouched_214B() && mock_mem[0x500] == 043 &&
                       mock_mem[0x53F] == 043;
        check(ok, u ? "214B five arguments, direct, (0,11B), remote flag 0: W1 1015B, nothing "
                      "written (M2U5)"
                    : "214B five arguments, direct, (0,0), remote flag 0: W1 1015B, nothing "
                      "written (M2U5)");
    }
    /* nd-lang probe M2U7 on lane 2 (2026-12-23), direct calls, the name a descriptor [16][address]: four arguments
     * with remote flag 0 or 1 gave what three give (LANE2', routine value 0); five with remote flag 1 or -1 gave
     * W1 1015B and nothing written, as five with flag 0 (M2U5). */
    for (uint32_t k = 0; k < 4u; k++)
    {
        const uint32_t nargs = k < 2u ? 4u : 5u;
        const uint32_t flag = k == 0u ? 0u : (k == 3u ? 0xFFFFFFFFu : 1u);
        new_run_214B();
        init_ctx(&ctx);
        memset(mock_mem, 0, sizeof(mock_mem));
        memset(&mock_mem[0x300], 043, 16);
        memset(&mock_mem[0x500], 043, 64);
        mock_write_word(NULL, 0x400, 16u);
        mock_write_word(NULL, 0x404, 0x300u);
        mock_write_word(NULL, 0x408, 64u);
        mock_write_word(NULL, 0x40C, 0x500u);
        mock_write_word(NULL, 0x340, 0u);
        mock_write_word(NULL, 0x344, 9u);
        mock_write_word(NULL, 0x348, flag);
        ctx.arg_count = nargs;
        ctx.arg_addresses[0] = 0x400;
        ctx.arg_addresses[1] = 0x340;
        ctx.arg_addresses[2] = 0x344;
        ctx.arg_addresses[3] = 0x348;
        ctx.arg_addresses[4] = 0x408;
        ctx.mon_number = 140u;
        ctx.set_i1 = mock_set_i1;
        last_i1 = 0u;
        const MonResult rr = mon_dispatch(&ctx);
        int ok;
        if (nargs == 4u)
            ok = rr == MON_SUCCESS && !ctx.halt_requested && !ctx.error_flag &&
                 memcmp(&mock_mem[0x300], "LANE2'", 6) == 0 && mock_mem[0x500] == 043 &&
                 mock_read_word(NULL, 0x348) == flag;
        else
            ok = rr == MON_SUCCESS && !ctx.halt_requested && last_i1 == 01015u &&
                 mock_mem[0x300] == 043 && mock_mem[0x500] == 043;
        check(ok,
              k == 0u   ? "214B four arguments, direct, remote flag 0: LANE2' as three (M2U7 2)"
              : k == 1u ? "214B four arguments, direct, remote flag 1: LANE2' as three (M2U7 3)"
              : k == 2u
                  ? "214B five arguments, direct, remote flag 1: W1 1015B, nothing written (M2U7 4)"
                  : "214B five arguments, direct, remote flag -1: W1 1015B, nothing written (M2U7 "
                    "5)");
    }
    /* nd-lang probe M2U6 on lane 2 (2026-12-22), a direct three-argument call after CREATE-USER of a 16-character
     * name: the normal return, the 16 bytes ABCDEFGHIJKLMNOP and no apostrophe, the words after the area kept. */
    new_run_214B();
    {
        /* call_214B clears the memory: the byte after the area stays 0 */
        const int ok = call_214B(&ctx, 0, 12, 3) == MON_SUCCESS && !ctx.halt_requested &&
                       memcmp(&mock_mem[0x300], "ABCDEFGHIJKLMNOP", 16) == 0 &&
                       mock_mem[0x310] == 0;
        check(ok, "214B a 16-character name from the ND-500: the 16 bytes, no apostrophe (M2U6 2)");
    }
    new_run_214B();
    write_user_list("{ \"users\": [ ");
    check(call_214B(&ctx, 0, 0, 3) == MON_ERROR && ctx.halt_requested && untouched_214B(),
          "214B with a broken USERS.JSON: stopped by name");
    mon_config_set_domain(NULL);

    /* ND-100, measured on lane 2 with nd-lang probe MONUX (docs/measurements/moncall-214b-nd100-2026-12-11.md):
     * A the address of 16 bytes, X the directory index in its left byte and the user index in its right byte,
     * D 12345B and T 54321B loaded, the buffer filled with 177777B. A known user: the skip, A D T X as loaded,
     * the name and an apostrophe, the byte after it and the words after that kept. No such user in
     * directory 0: P+1, 250B in A, D T X kept, the buffer untouched. Directory 1 or 7: P+1, 026B. */
    write_user_list(
        "{ \"users\": [\n"
        "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
        "  { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 },\n"
        "  { \"name\": \"ABCDEFGHIJKLMNO\", \"directory_index\": 0, \"user_index\": 9 },\n"
        "  { \"name\": \"ABCDEFGHIJKLMNOP\", \"directory_index\": 0, \"user_index\": 10 },\n"
        "  { \"name\": \"ABCDEFGHIJKLMNOPQ\", \"directory_index\": 0, \"user_index\": 12 }\n"
        "] }\n");
    {
        /* nd-lang probe M2UL on lane 2 (2026-12-22): CREATE-USER made ABCDEFGHIJKLMNO (user 9) and
         * ABCDEFGHIJKLMNOP (user 10) and refused a 17-character name with TOO LONG PARAMETER. 214B: 15
         * characters, the name and an apostrophe; 16 characters, the 16 bytes and no apostrophe, the word
         * after them kept (the probe's 12-word buffer showed 177777B from word 8 on). */
        static const uint16_t n15_words[8] = {0040502u, 0041504u, 0042506u, 0043510u,
                                              0044512u, 0045514u, 0046516u, 0047447u};
        static const uint16_t n16_words[8] = {0040502u, 0041504u, 0042506u, 0043510u,
                                              0044512u, 0045514u, 0046516u, 0047520u};
        static const uint16_t sys_words[8] = { 0051531u, 0051524u, 0042515u, 0023777u,
                                               0177777u, 0177777u, 0177777u, 0177777u };
        static const uint16_t ronny_words[8] = { 0051117u, 0047116u, 0054447u, 0177777u,
                                                 0177777u, 0177777u, 0177777u, 0177777u };
        static const struct { uint16_t x; int skip; uint16_t a; const uint16_t* words; const char* what;
        } rows[] = {
            {0000000u, 1, 0004402u, sys_words,
             "ND-100 214B X 0: the skip, SYSTEM' and the byte after it kept (MONUX 01)"},
            {0000007u, 1, 0004402u, ronny_words,
             "ND-100 214B X 7: the skip, RONNY' and the words after it kept (MONUX 03)"},
            {0000011u, 1, 0004402u, n15_words,
             "ND-100 214B, a 15-character name: the name and an apostrophe (M2UL 02)"},
            {0000012u, 1, 0004402u, n16_words,
             "ND-100 214B, a 16-character name: 16 bytes, no apostrophe (M2UL 03)"},
            {0000013u, 0, 0000250u, NULL,
             "ND-100 214B X 13B, no such user: P+1, 250B, the buffer untouched (M2UL 04)"},
            {0000377u, 0, 0000250u, NULL,
             "ND-100 214B X 377B: P+1, 250B, the buffer untouched (MONUX 07)"},
            {0000400u, 0, 0000026u, NULL,
             "ND-100 214B X 400B, directory 1: P+1, 026B, the buffer untouched (MONUX 08)"},
            {0003400u, 0, 0000026u, NULL, "ND-100 214B X 3400B, directory 7: P+1, 026B (MONUX 09)"},
        };
        for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
            MonNd100 c;
            int same = 1;
            memset(m50_mem, 0, sizeof m50_mem);
            for (int i = 0; i < 12; i++)
                m50_mem[04402 + i] = 0177777u;
            memset(&c, 0, sizeof c);
            c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 04402; c.x = rows[r].x; c.d = 012345; c.t = 054321;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0214;
            MonResult res = mon_nd100_dispatch(&ctx, &c);
            for (int i = 0; i < 12; i++)
                if (m50_mem[04402 + i] != (rows[r].words && i < 8 ? rows[r].words[i] : 0177777u))
                    same = 0;
            check(res == (rows[r].skip ? MON_SUCCESS : MON_ERROR) && c.skip == rows[r].skip && c.a == rows[r].a &&
                      c.d == 012345 && c.t == 054321 && c.x == rows[r].x && same && !ctx.halt_requested,
                  rows[r].what);
        }
        MonNd100 c;
        memset(&c, 0, sizeof c);
        c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 04402;
        c.x = 014;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0214;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
              "ND-100 214B, a 17-character name in USERS.JSON (SINTRAN III refuses it): stopped by "
              "name");
        memset(&c, 0, sizeof c);
        c.read_word = m50_read;
        c.write_word = m50_write;
        c.skip = -1;
        c.a = 04402; c.x = 0100000;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0214;
        check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested && ctx.halt_reason &&
                  strstr(ctx.halt_reason, "remote") != NULL,
              "ND-100 214B with bit 15 of X (a remote user): stopped by name");
    }
}

/* 70B with the text: carried out, nothing stopped, no error return, and printed `printed`
 * (a refusal is "\r\nTEXT\r\n", a deletion nothing) */
static void expect_70B_delete(const char* text, const char* printed, const char* what) {
    MonContext ctx;
    MonResult r = call_70B(&ctx, text);
    check(r == MON_SUCCESS && !ctx.error_flag && !ctx.halt_requested &&
              strcmp(out_text, printed) == 0, what);
}
static void expect_70B_stopped(const char* text, const char* what) {
    MonContext ctx;
    (void)call_70B(&ctx, text);
    check(ctx.halt_requested && out_len == 0, what);
}
static MonResult call_54B(MonContext* ctx, const char* text) {
    init_ctx(ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    memcpy(&mock_mem[0x400], text, strlen(text));
    mock_write_word(NULL, 0x310, (uint32_t)strlen(text));
    mock_write_word(NULL, 0x314, 0x400u);
    ctx->arg_count = 1;
    ctx->arg_addresses[0] = 0x310;
    ctx->mon_number = 44u;                       /* 54B */
    return mon_dispatch(ctx);
}
static void test_delete_file_70B_54B_as_sintran(void) {
    MonContext ctx;
    char outside[1024];
    FILE* f;
    printf("== DELETE-FILE (70B) and 54B DeleteFile as SINTRAN III ==\n");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 7 }\n"
                    "] }\n");
    mon_config_set_current_user("TESTUSER");
    mon_set_call_command(run_cmd);

    /* cases 13 to 15: a file that is there, then gone; no (USER) part = the logged-in user */
    make_file("M70-K.DATA", 0);
    expect_70B_delete("DELETE-FILE M70-K:DATA'", "", "70B DELETE-FILE M70-K:DATA: deleted, nothing printed");
    check(!file_there("M70-K.DATA"), "M70-K:DATA is gone");
    expect_70B_delete("DELETE-FILE M70-K:DATA'", "\r\nNO SUCH FILE NAME\r\n",
                      "70B DELETE-FILE of a file not there: NO SUCH FILE NAME");
    /* the own user named */
    make_file("M70-N.DATA", 0);
    expect_70B_delete("DELETE-FILE (TESTUSER)M70-N:DATA'", "", "70B DELETE-FILE (TESTUSER)M70-N:DATA: deleted");
    check(!file_there("M70-N.DATA"), "M70-N:DATA is gone");
    /* "(:)NAME": the logged-in user's own directory, SYSTEM not searched (lane B 2026-12-23, logged in as LANE2,
     * WSL ~/laneB-keep/qdcol-t typed and qdcol-p through 317B, probe DCOL; L07 carve SEPOB 056645B: an empty
     * directory and user part take CUSER and USDI) */
    make_file("M70-C.DATA", 0);
    make_user_file("SYSTEM", "M70-C.DATA");
    expect_70B_delete("DELETE-FILE (:)M70-C:DATA'", "", "70B DELETE-FILE (:)M70-C:DATA: the own file deleted");
    check(!file_there("M70-C.DATA") && user_file_there("SYSTEM", "M70-C.DATA"),
          "(:)M70-C:DATA: the own file is gone, SYSTEM's stays");
    make_user_file("SYSTEM", "M70-S.DATA");
    expect_70B_delete("DELETE-FILE (:)M70-S:DATA'", "\r\nNO SUCH FILE NAME\r\n",
                      "70B DELETE-FILE (:)M70-S:DATA, only SYSTEM has it: NO SUCH FILE NAME");
    check(user_file_there("SYSTEM", "M70-S.DATA"), "(:)M70-S:DATA: SYSTEM's file stays");
    /* "()NAME": the empty user part with no ':' is the own user too (lane 2, wp1w as SYSTEM, MON lane low boot 16,
     * 2026-12-25: DELETE-FILE ()ZQD54:DATA deleted the file and printed nothing, then NO SUCH FILE NAME; probe M54E
     * through 54B gave the skip and 056B). L07 SEPOB 056750B-056765B takes CUSER, USDI and USNO when both parts are
     * empty, the same path as "(:)". */
    make_file("M70-E.DATA", 0);
    expect_70B_delete("DELETE-FILE ()M70-E:DATA'", "", "70B DELETE-FILE ()M70-E:DATA: the own file deleted");
    check(!file_there("M70-E.DATA"), "()M70-E:DATA is gone");
    expect_70B_delete("DELETE-FILE ()M70-E:DATA'", "\r\nNO SUCH FILE NAME\r\n",
                      "70B DELETE-FILE ()M70-E:DATA again: NO SUCH FILE NAME");

    /* cases 16 to 21: ambiguous, short command, no type, short type */
    make_file("M70-LA.DATA", 0);
    make_file("M70-LB.DATA", 0);
    expect_70B_delete("DELETE-FILE M70-L:DATA'", "\r\nAMBIGUOUS FILE NAME\r\n",
                      "70B DELETE-FILE M70-L:DATA: AMBIGUOUS FILE NAME");
    check(file_there("M70-LA.DATA") && file_there("M70-LB.DATA"), "ambiguous: both files stay");
    expect_70B_delete("DEL-FI M70-LA:DATA'", "", "70B DEL-FI M70-LA:DATA: deleted");
    check(!file_there("M70-LA.DATA"), "M70-LA:DATA is gone");
    expect_70B_delete("DELETE-FILE M70-LB'", "\r\nNO SUCH FILE NAME\r\n",
                      "70B DELETE-FILE M70-LB (no type): NO SUCH FILE NAME");
    check(file_there("M70-LB.DATA"), "no type: M70-LB:DATA stays");
    expect_70B_delete("DELETE-FILE M70-LB:D'", "", "70B DELETE-FILE M70-LB:D: deleted (type shortened)");
    check(!file_there("M70-LB.DATA"), "M70-LB:DATA is gone");

    /* cases 22 and 23: another user's file, a user that does not exist */
    make_user_file("OTHER", "TEST.SYMB");
    expect_70B_delete("DELETE-FILE (OTHER)TEST:SYMB'", "\r\nNOT DIRECTORY ACCESS\r\n",
                      "70B DELETE-FILE (OTHER)TEST:SYMB: NOT DIRECTORY ACCESS");
    check(user_file_there("OTHER", "TEST.SYMB"), "another user's file stays");
    mon_config_set_current_user("SYSTEM");
    expect_70B_delete("DELETE-FILE (OTHER)TEST:SYMB'", "\r\nNOT DIRECTORY ACCESS\r\n",
                      "70B DELETE-FILE (OTHER)TEST:SYMB as SYSTEM: NOT DIRECTORY ACCESS too");
    mon_config_set_current_user("TESTUSER");
    expect_70B_delete("DELETE-FILE (NOUSR)M70-K:DATA'", "\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n",
                      "70B DELETE-FILE (NOUSR)M70-K:DATA: NO SUCH USER NAME IN MAIN DIRECTORY");
    snprintf(outside, sizeof outside, "%s/NOUSR", root);
    check(access(outside, F_OK) != 0, "an unknown user gets no folder");

    /* cases 24 to 26: versions */
    make_file("M70-M.DATA", 0);
    expect_70B_delete("DELETE-FILE M70-M:DATA;2'", "\r\nNO SUCH FILE VERSION\r\n",
                      "70B DELETE-FILE M70-M:DATA;2: NO SUCH FILE VERSION");
    check(file_there("M70-M.DATA"), "version 2: the file stays");
    expect_70B_delete("DELETE-FILE M70-M:DATA;1'", "", "70B DELETE-FILE M70-M:DATA;1: deleted");
    check(!file_there("M70-M.DATA"), "M70-M:DATA is gone");

    /* cases 27 and 28, and more ways out of the root: ILLEGAL CHARACTER IN PARAMETER, and
     * a file beside the root with the same name is not touched */
    snprintf(outside, sizeof outside, "%s/../M70-K.DATA", root);
    f = fopen(outside, "wb");
    if (f) fclose(f);
    make_file("M70-K.DATA", 0);
    {
        static const char* const bad[] = {
            "DELETE-FILE ../M70-K:DATA'",          /* case 27 */
            "DELETE-FILE M70\\K:DATA'",             /* case 28 */
            "DELETE-FILE M70/K:DATA'",
            "DELETE-FILE /tmp/M70-K:DATA'",
            "DELETE-FILE (..)M70-K:DATA'",
            "DELETE-FILE (TESTUSER/..)M70-K:DATA'",
            "DELETE-FILE M70-K:../DATA'",
            "DELETE-FILE M70-K.DATA'",
        };
        size_t k;
        for (k = 0; k < sizeof bad / sizeof bad[0]; k++) {
            char what[120];
            snprintf(what, sizeof what, "70B %s: ILLEGAL CHARACTER IN PARAMETER", bad[k]);
            expect_70B_delete(bad[k], "\r\nILLEGAL CHARACTER IN PARAMETER\r\n", what);
        }
    }
    check(access(outside, F_OK) == 0 && file_there("M70-K.DATA"),
          "no escape: the file beside the root and the user's file both stay");
    unlink(outside);

    /* not measured: stopped by name, nothing deleted */
    expect_70B_stopped("DELETE-FILE M70-*:DATA'", "70B DELETE-FILE with '*': stopped");
    /* (DIR:USER) names, looked up as every command looks a name up (mon_name_owner): lane 2, SYSTEM, nd-lang
     * docs/measurements/short-names-lane2-2026-12-19.md section 2 ((PACK-T:SYSTEM)X:DATA, (PACK-ONE:NOSUCH)X:DATA) */
    expect_70B_delete("DELETE-FILE (PACK-T:TESTUSER)M70-K:DATA'", "\r\nDIRECTORY NOT ENTERED\r\n",
                      "70B DELETE-FILE (PACK-T:USER): DIRECTORY NOT ENTERED");
    expect_70B_delete("DELETE-FILE (PACK-ONE:NOSUCH)M70-K:DATA'", "\r\nNO SUCH USER NAME\r\n",
                      "70B DELETE-FILE (PACK-ONE:NOSUCH): NO SUCH USER NAME");
    expect_70B_stopped("DELETE-FILE M70-K:DATA;X'", "70B DELETE-FILE with a version not a number: stopped");
    expect_70B_stopped("DELETE-FILE M70-K-NAME-TOO-LONG1:DATA'", "70B DELETE-FILE name of 17 characters: stopped");
    expect_70B_stopped("DELETE-FILE'", "70B DELETE-FILE without a name: stopped");
    expect_70B_stopped("DELETE-FILE M70-K:DATA,X'", "70B DELETE-FILE with a second parameter: stopped");
    check(file_there("M70-K.DATA"), "after the stops M70-K:DATA is still there");
    /* an open file: FILE ALREADY OPEN, the file stays (lane 2: DELETE-FILE of a file connected
     * as 102; nd-lang docs/measurements/moncall-54b-nd100-2026-12-09.md) */
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "M70-K", "DATA") == MON_SUCCESS) {
        int fno = (int)mock_read_word(NULL, 0x100);
        expect_70B_delete("DELETE-FILE M70-K:DATA'", "\r\nFILE ALREADY OPEN\r\n",
                          "70B DELETE-FILE of an open file: FILE ALREADY OPEN");
        check(file_there("M70-K.DATA"), "the open file stays");
        mon_file_close(fno);
    } else {
        check(0, "50B opens M70-K:DATA for the open-file case");
    }
    /* a logged-in user not in the user list: stopped */
    mon_config_set_current_user("NOBODY");
    expect_70B_stopped("DELETE-FILE M70-K:DATA'", "70B DELETE-FILE by a user not in the list: stopped");
    mon_config_set_current_user("TESTUSER");
    check(file_there("M70-K.DATA"), "M70-K:DATA is still there");

    /* 54B: the same routine; error numbers as the error return */
    check(call_54B(&ctx, "M70-K:DATA'") == MON_SUCCESS && !ctx.error_flag && !file_there("M70-K.DATA"),
          "54B M70-K:DATA: deleted");
    check(call_54B(&ctx, "M70-K:DATA'") == MON_ERROR && ctx.error_flag && ctx.error_code == 056,
          "54B M70-K:DATA again: 056B");
    check(call_54B(&ctx, "(OTHER)TEST:SYMB'") == MON_ERROR && ctx.error_code == 070 &&
              user_file_there("OTHER", "TEST.SYMB"),
          "54B (OTHER)TEST:SYMB: 070B, the file stays");
    check(call_54B(&ctx, "(NOUSR)X:DATA'") == MON_ERROR && ctx.error_code == 047, "54B (NOUSR)X:DATA: 047B");
    check(call_54B(&ctx, "../M70-K:DATA'") == MON_ERROR && ctx.error_code == 021, "54B ../M70-K:DATA: 021B");
    (void)call_54B(&ctx, "M70-*:DATA'");
    check(ctx.halt_requested, "54B with '*': stopped by name");

    mon_set_call_command(NULL);
    snprintf(outside, sizeof outside, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(outside);
}

/* 54B DeleteFile from an ND-100 program: X the name; the skip return with A D T X as loaded, or
 * P+1 with the error in A and D T X as loaded (nd-lang probe MOND5 on lane 2, as SYSTEM and as
 * LANE2; docs/measurements/moncall-54b-nd100-2026-12-09.md). Also DELETE-FILE of an own file
 * without D access (lane 2 commands D54C). */
/* 56B and 57B across a log-out (nd-lang probes MONUP and MONUQ on lane 2, as LANE2, 2026-12-11;
 * docs/measurements/moncall-56b-57b-logout-2026-12-11.md): 56B set 1 2 3 4 5, 57B in the
 * next program of the same log-in gave them back; after LOGOUT and a new log-in 57B gave five zeros. */
static void test_user_param_logout(void) {
    MonContext ctx;
    MonArgs_56B set = { { 1u, 2u, 3u, 4u, 5u } };
    MonArgs_57B get;
    printf("== 56B/57B user parameters across a log-out (MONUP, MONUQ) ==\n");
    memset(&ctx, 0, sizeof ctx);
    check(mon_work_56B_SetUserParam(&ctx, &set) == MON_SUCCESS, "56B sets 1 2 3 4 5");
    memset(&get, 0, sizeof get);
    check(mon_work_57B_GetUserParam(&ctx, &get) == MON_SUCCESS && get.Buff[0] == 1u && get.Buff[4] == 5u,
          "57B in the same log-in: 1 2 3 4 5 (MONUQ before LOGOUT)");
    mon_session_logout();
    memset(&get, 0377, sizeof get);
    check(mon_work_57B_GetUserParam(&ctx, &get) == MON_SUCCESS && get.Buff[0] == 0u && get.Buff[1] == 0u &&
              get.Buff[2] == 0u && get.Buff[3] == 0u && get.Buff[4] == 0u,
          "57B after LOGOUT and a new log-in: five zeros (MONUQ after LOGOUT)");
}

/* The ND-100 answers of M15 (43B, 16B, 71B, 72B), measured under SINTRAN III VSX/500 L on nd100x, the
 * number in T, twice on two boots (nd-lang tests/moncall M43, M16, M71, M72; nd-lang
 * docs/measurements/moncall-t2-2026-11-30.md batch 1). */
static MonResult nd100_t(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t t) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 0123456; c->d = 0123456; c->t = t; c->x = 0123456;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

static void test_nd100_m15(void) {
    MonContext ctx; MonNd100 c;
    static const uint16_t close_skip[] = { 0101, 0777, 0, 1, 0177777, 0100, 0177776, 0100 };
    static const uint16_t esc_dev[] = { 1, 0, 0777, 0100, 0177777 };
    printf("== M15: 43B, 16B, 71B, 72B from an ND-100 program (moncall T2 batch 1) ==\n");
    mon_file_table_init();
    for (size_t k = 0; k < sizeof close_skip / sizeof close_skip[0]; k++) {
        (void)nd100_t(&ctx, &c, 043, close_skip[k]);
        check(!ctx.halt_requested && c.skip == 1, "ND-100 43B 101B, 777B, 0, 1, -1, 100B, -2, 100B again: skip (M43 01-04, 06-09)");
    }
    (void)nd100_t(&ctx, &c, 043, 0177775);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0127, "ND-100 43B -3: P+1, A 127B (M43 05)");
    (void)nd100_t(&ctx, &c, 016, 1);
    check(!ctx.halt_requested && c.skip == 1, "ND-100 16B device 1: skip (M16 01)");
    (void)nd100_t(&ctx, &c, 016, 0);
    check(!ctx.halt_requested && c.skip == 1, "ND-100 16B device 0: skip (M16 02)");
    (void)nd100_t(&ctx, &c, 016, 0777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 16B 777B: P+1, A 33B (M16 03)");
    (void)nd100_t(&ctx, &c, 016, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 2, "ND-100 16B 100B: P+1, A 2 (M16 04)");
    (void)nd100_t(&ctx, &c, 016, 0101);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 2, "ND-100 16B 101B: P+1, A 2 (M16 05)");
    (void)nd100_t(&ctx, &c, 016, 0177777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 16B -1: P+1, A 33B (M16 06)");
    for (size_t k = 0; k < sizeof esc_dev / sizeof esc_dev[0]; k++) {
        (void)nd100_t(&ctx, &c, 071, esc_dev[k]);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0123456, "ND-100 71B devices 1, 0, 777B, 100B, -1: P+1, A as it was (M71)");
        (void)nd100_t(&ctx, &c, 072, esc_dev[k]);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0123456, "ND-100 72B devices 1, 0, 777B, 100B, -1: P+1, A as it was (M72)");
    }
    mon_file_table_init();
}

/* The ND-100 answers of M17 (36B, 307B), M18 (66B, 1B, 62B, 76B) and M21 (3B), measured under SINTRAN III
 * VSX/500 L on nd100x, twice on two boots (nd-lang tests/moncall; nd-lang
 * docs/measurements/moncall-t2-2026-11-30.md batches 2 to 4). */
static MonResult nd100_list3(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t w0, uint16_t w1, uint16_t w2) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    m50_mem[0300] = 0310; m50_mem[0301] = 0311; m50_mem[0302] = 0312;
    m50_mem[0310] = w0; m50_mem[0311] = w1; m50_mem[0312] = w2;
    c->a = 0300; c->d = 0123456; c->t = 0123456; c->x = 0123456;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* M17, No Wait on output, measured on lane 2 (nd-lang probes M2NW, M2NV, M2NX, user SYSTEM on terminal 1,
 * 2026-12-22): 307B (and 36B) on the own terminal with IOFlag 1 and flag 1 gave P+1, A 0; 2000 bytes by 2B then
 * all came out, none took the error return; the call with flag 0 gave A 0. With IOFlag 2 the same, and a 1B with
 * nothing typed after it still waited: IOFlag 1 and 2 do not put input in No Wait. So nothing is kept for output,
 * and input No Wait is set only by IOFlag 0. */
static void test_nd100_m17_36B_307B_output(void)
{
    MonContext ctx;
    MonNd100 c;
    static const uint32_t nowait[] = {036, 0307};
    printf(
        "== M17: 36B and 307B with IOFlag 1 and 2 from an ND-100 program (M2NW, M2NV, M2NX) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    for (size_t n = 0; n < 2; n++)
    {
        for (uint16_t io = 1; io <= 2; io++)
        {
            mon_set_input_no_wait(1u, false);
            (void)nd100_list3(&ctx, &c, nowait[n], 1, io, 1);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0 && !mon_is_input_no_wait(1u),
                  "M2NW/M2NV/M2NX: ND-100 36B/307B IOFlag 1 or 2, flag 1: P+1, A 0, input not in "
                  "No Wait");
            (void)nd100_list3(&ctx, &c, nowait[n], 1, io, 0);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0,
                  "M2NW: ND-100 36B/307B IOFlag 1 or 2, flag 0: P+1, A 0");
        }
    }
    (void)nd100_list3(&ctx, &c, 0307, 1, 0, 1);
    check(!ctx.halt_requested && c.a == 0 && mon_is_input_no_wait(1u),
          "ND-100 307B IOFlag 0, flag 1: input in No Wait");
    (void)nd100_list3(&ctx, &c, 0307, 1, 0, 0);
    check(!mon_is_input_no_wait(1u), "ND-100 307B IOFlag 0, flag 0: input No Wait off");
}

static void test_nd100_m17_m18_m21(void) {
    MonContext ctx; MonNd100 c;
    static const uint32_t nowait[] = { 036, 0307 };
    static const uint16_t bad_dev[] = { 0, 0777, 0177777 };
    static const uint16_t dev66[] = { 1, 0, 0777, 0100, 0101, 0177777 };
    printf("== M17, M18, M21: 36B, 307B, 66B, 1B, 62B, 76B, 3B from an ND-100 program (moncall T2) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    for (size_t n = 0; n < 2; n++) {
        (void)nd100_list3(&ctx, &c, nowait[n], 1, 0, 0);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 36B/307B device 1, IOFlag 0: P+1, A 0 (M36/M307)");
        for (size_t k = 0; k < sizeof bad_dev / sizeof bad_dev[0]; k++) {
            (void)nd100_list3(&ctx, &c, nowait[n], bad_dev[k], 0, 0);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777, "ND-100 36B/307B devices 0, 777B, -1: P+1, A 177777B (M36/M307)");
        }
        (void)nd100_list3(&ctx, &c, nowait[n], 1, 0, 0);
    }
    /* 66B: the device in T (probe MONP6): 0, 777B, 100B, 101B and -1 come back at P+1 with 240B. Device 1
     * (skip, A 0 with nothing typed) needs a console that can count waiting bytes, which this test has
     * not; the test console here stops it by name (no peek_waiting). */
    for (size_t k = 1u; k < sizeof dev66 / sizeof dev66[0]; k++) {
        (void)nd100_t(&ctx, &c, 066, dev66[k]);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0240, "ND-100 66B devices 0, 777B, 100B, 101B, -1: P+1, A 240B (M66 golden)");
    }
    mon_file_table_init();
    (void)nd100_t(&ctx, &c, 01, 0777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0124, "ND-100 1B 777B: P+1, A 124B (M1)");
    (void)nd100_t(&ctx, &c, 01, 0177777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0124, "ND-100 1B -1: P+1, A 124B (M1)");
    (void)nd100_t(&ctx, &c, 062, 0777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0132, "ND-100 62B 777B: P+1, A 132B (M62)");
    (void)nd100_t(&ctx, &c, 062, 1);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0133, "ND-100 62B 1: P+1, A 133B (M62)");
    (void)nd100_t(&ctx, &c, 062, 0177777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0132, "ND-100 62B -1: P+1, A 132B (M62)");
    (void)nd100_t(&ctx, &c, 076, 0777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0132, "ND-100 76B 777B: P+1, A 132B (M76)");
    (void)nd100_t(&ctx, &c, 076, 0177777);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0132, "ND-100 76B -1: P+1, A 132B (M76)");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 010; c.d = 0123456; c.t = 1; c.x = 0400;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 03;
    (void)mon_nd100_dispatch(&ctx, &c);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 010 && c.t == 1 && c.x == 0400,
          "ND-100 3B strategy 8: P+1, A 10B as loaded (M3 06)");
    mon_file_table_init();
}

static void test_nd100_54B(void) {
    MonContext ctx; MonNd100 c;
    char why[300], hp[1024];
    printf("== 54B DeleteFile, ND-100 form (nd-lang MOND5) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 7 }\n"
                    "] }\n");
    mon_config_set_current_user("TESTUSER");
    mon_set_call_command(run_cmd);
    memset(m50_mem, 0, sizeof m50_mem);

    make_file("D54A.DATA", 0);
    m50_text(0100, "D54A:DATA'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              c.a == 011 && c.d == 022 && c.t == 033 && c.x == 0100 && !file_there("D54A.DATA"),
          "ND-100 54B D54A:DATA: deleted, skip, A D T X as loaded (MOND5 c)");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 056 && c.d == 022 &&
              c.t == 033 && c.x == 0100, "ND-100 54B D54A:DATA again: 056B at P+1, D T X as loaded (MOND5 d)");

    make_file("D54B.DATA", 0);
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "D54B", "DATA") == MON_SUCCESS) {
        int fno = (int)mock_read_word(NULL, 0x100);
        m50_text(0100, "D54B:DATA'");
        check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                  c.a == 0105 && file_there("D54B.DATA"), "ND-100 54B an open file: 105B, the file stays (MOND5 f)");
        mon_file_close(fno);
    } else {
        check(0, "50B opens D54B:DATA for the open-file case");
    }
    m50_text(0100, "D54B'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 056 && file_there("D54B.DATA"),
          "ND-100 54B D54B (no type): 056B (MOND5 h)");
    m50_text(0100, "D5#4:DATA'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 021,
          "ND-100 54B D5#4:DATA: 021B (MOND5 j)");
    make_user_file("OTHER", "TEST.SYMB");
    m50_text(0100, "(OTHER)TEST:SYMB'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 070 &&
              user_file_there("OTHER", "TEST.SYMB"), "ND-100 54B another user's file: 070B, it stays (MOND5 k)");
    m50_text(0100, "(NOUSR)X:DATA'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 047,
          "ND-100 54B (NOUSR)X:DATA: 047B (MOND5 l)");
    make_file("D54C.DATA", 0);
    make_file("D54D.DATA", 0);
    m50_text(0100, "D54'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && c.skip == 0 && c.a == 056 &&
              file_there("D54C.DATA") && file_there("D54D.DATA"), "ND-100 54B D54 (no type): 056B (MOND5 q)");
    m50_text(0100, "D54C:DATA;1'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_SUCCESS && c.skip == 1 && !file_there("D54C.DATA"),
          "ND-100 54B D54C:DATA;1: deleted, skip (MOND5 s)");

    /* an own file without D access: 070B, the file stays (MOND5 c as LANE2; DELETE-FILE the same) */
    make_file("D54E.DATA", 0);
    host_path_of(hp, sizeof hp, "D54E.DATA");
    check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_R, MON_RIGHT_R, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A),
                         why, sizeof why) == 0, "D54E:DATA own access RWA");
    m50_text(0100, "D54E:DATA'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 070 && file_there("D54E.DATA"), "ND-100 54B an own file without D: 070B, it stays (MOND5 c, LANE2)");
    expect_70B_delete("DELETE-FILE D54E:DATA'", "\r\nNOT DIRECTORY ACCESS\r\n",
                      "70B DELETE-FILE of an own file without D: NOT DIRECTORY ACCESS (D54C)");
    check(file_there("D54E.DATA"), "D54E:DATA stays");

    /* an empty name: the logged-in user decides (MOND5 i, MONE6 on lane 2): 056B for a user other
     * than SYSTEM (LANE2 with 0 to 3 files, SCRATCH with 41), 057B for SYSTEM; D T X as loaded */
    m50_text(0100, "'");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 54B an empty name as a user with files: 056B (MOND5 i as LANE2, MONE6)");
    mon_config_set_current_user("SYSTEM");
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 057 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 54B an empty name as SYSTEM: 057B (MOND5 i, MONE6)");
    mon_config_set_current_user("OTHER");
    snprintf(hp, sizeof hp, "%s/OTHER/TEST.SYMB", root);
    unlink(hp);
    check(nd100_regs(&ctx, &c, 054, 011, 0100) == MON_ERROR && !ctx.halt_requested && c.a == 056,
          "ND-100 54B an empty name by a user with no files: 056B (MONE6, LANE2 with no files)");
    mon_config_set_current_user("TESTUSER");

    mon_set_call_command(NULL);
    console->logged_in = console_in;
    snprintf(hp, sizeof hp, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(hp);
}

/* 232B RenameFile from an ND-100 program: X the old name, A the new one (nd-lang probe MONRN on lane 2, as
 * SYSTEM; docs/measurements/moncall-232b-nd100-2026-12-14.md). */
static void test_nd100_232B(void) {
    MonContext ctx; MonNd100 c;
    char hp[1024];
    printf("== 232B RenameFile, ND-100 form (nd-lang MONRN) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 7 },\n"
                    "  { \"name\": \"NOPAGES\", \"directory_index\": 0, \"user_index\": 9,\n"
                    "    \"ndfs.pages_reserved\": 0, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    mon_config_set_current_user("TESTUSER");
    memset(m50_mem, 0, sizeof m50_mem);

    make_file("R2A.DATA", 0);
    m50_text(0100, "R2A:DATA'");
    m50_text(0140, "R2B:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              c.a == 0140 && c.d == 022 && c.t == 033 && c.x == 0100 && !file_there("R2A.DATA") &&
              file_there("R2B.DATA"), "ND-100 232B R2A:DATA to R2B:DATA: renamed, skip, A D T X as loaded (MONRN c)");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 232B the same again: 056B at P+1, D T X as loaded (MONRN d)");
    /* A quote in either name (nd-lang probe M2RNQ on lane 2, SYSTEM, 2026-12-22): "QR1:DATA" to QRQ1:DATA, QR2:DATA to
     * "QRQ2:DATA", QR3:DATA to "QRB:DATA" (QRB there), "QRX:DATA" (no such file) to QRQ4:DATA and QR5:DATA to
     * "QRQ5":DATA all gave 021B at P+1, D T X as loaded, and nothing was renamed (ndtool listing after the run). */
    {
        static const char *const q[4][2] = {{"\"R2Q:DATA\"'", "R2R:DATA'"},
                                            {"R2Q:DATA'", "\"R2R:DATA\"'"},
                                            {"R2Q:DATA'", "\"R2R\":DATA'"},
                                            {"\"R2X:DATA\"'", "R2R:DATA'"}};
        make_file("R2Q.DATA", 0);
        for (unsigned i = 0; i < 4u; i++)
        {
            char what[120];
            m50_text(0100, q[i][0]);
            m50_text(0140, q[i][1]);
            snprintf(what, sizeof what,
                     "ND-100 232B %s to %s: 021B at P+1, nothing renamed (M2RNQ)", q[i][0],
                     q[i][1]);
            check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested &&
                      c.skip == 0 && c.a == 021 && c.d == 022 && c.t == 033 && c.x == 0100 &&
                      file_there("R2Q.DATA") && !file_there("R2R.DATA"),
                  what);
        }
    }

    make_file("R2C.DATA", 0);
    m50_text(0100, "R2D:DATA'");
    m50_text(0140, "R2C:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && file_there("R2C.DATA") && !file_there("R2D.DATA"),
          "ND-100 232B the old name in A, the new in X: 056B, R2C:DATA stays (MONRN i)");

    make_file("R2E.DATA", 0);
    m50_text(0100, "R2E:DATA'");
    m50_text(0140, "R2E:SYMB'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              !file_there("R2E.DATA") && file_there("R2E.SYMB"), "ND-100 232B R2E:DATA to R2E:SYMB: skip (MONRN n)");

    m50_text(0100, "NOFILE:DATA'");
    m50_text(0140, "R2B:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 056,
          "ND-100 232B NOFILE:DATA: 056B (MONRN q)");

    make_file("R2F.DATA", 0);
    if (call_open(&ctx, 0, ACCESS_SEQ_READ, "R2F", "DATA") == MON_SUCCESS) {
        int fno = (int)mock_read_word(NULL, 0x100);
        m50_text(0100, "R2F:DATA'");
        m50_text(0140, "R2G:DATA'");
        check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
                  c.a == 0105 && file_there("R2F.DATA") && !file_there("R2G.DATA"),
              "ND-100 232B an open file: 105B, it keeps its name (MONRN s)");
        mon_file_close(fno);
    } else {
        check(0, "50B opens R2F:DATA for the open-file case");
    }

    /* nd-lang probe MB7C on lane 2 (docs/measurements/monb7-2026-12-14.md section 3): SYSTEM renaming
     * (UTILITY)R7A:DATA to R7B:DATA, as SSY-SERVER-A05 renames a file of ND-OPERATIONS: 070B (NOT DIRECTORY ACCESS)
     * at P+1, nothing printed, D T X as loaded, the file kept its name */
    make_user_file("OTHER", "R7A.DATA");
    mon_config_set_current_user("SYSTEM");
    m50_text(0100, "(OTHER)R7A:DATA'");
    m50_text(0140, "R7B:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 070 && c.d == 022 && c.t == 033 && c.x == 0100 && user_file_there("OTHER", "R7A.DATA"),
          "ND-100 232B SYSTEM renaming another user's file: 070B at P+1, D T X as loaded, the file kept (MB7C)");
    /* the same with no such file there: 056B (MB7C's build run on lane 2, monb7-2026-12-14.md section 3; SSY-SERVER-A05
     * renaming (ND-OPERATIONS)SSY-SYSF-A04:DATA on lane 2, monb11-2026-12-14.md section 2) */
    m50_text(0100, "(OTHER)R7Q:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && c.d == 022 && c.t == 033 && c.x == 0100 && !user_file_there("OTHER", "R7B.DATA"),
          "ND-100 232B SYSTEM renaming another user's file that is not there: 056B at P+1, D T X as loaded (MB7C)");
    mon_config_set_current_user("TESTUSER");
    /* nd-lang probe MBC1 on lane 2 (docs/measurements/monb12-2026-12-14.md section 1): run by LANE2 the answers
     * are those of SYSTEM - 056B for another user's file that is not there, 070B for one that is there. The user
     * does not decide, and neither does the way in: RENAME-FILE at the @ prompt gave the same two answers. */
    m50_text(0100, "(OTHER)R7Q:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 232B a user not SYSTEM renaming another user's file that is not there: 056B at P+1 (MBC1)");
    m50_text(0100, "(OTHER)R7A:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 070 && c.d == 022 && c.t == 033 && c.x == 0100 && user_file_there("OTHER", "R7A.DATA") &&
              !user_file_there("OTHER", "R7B.DATA"),
          "ND-100 232B a user not SYSTEM renaming another user's file: 070B at P+1, the file kept (MBC1)");
    m50_text(0100, "(SYSTEM)R7Q:DATA'");
    check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 232B a user not SYSTEM renaming SYSTEM's file that is not there: 056B at P+1 (MBC1)");

    /* nd-lang probe MB73 on lane 2 at 48 bits (docs/measurements/test-system-layout-2026-12-13.md round 40): SYSTEM,
     * after CREATE-USER ND-OPERATIONS (0 pages used out of 0), 232B of (ND-OPERATIONS)SSY-SYSF-A04:DATA, not there:
     * N 000073 000022 000033 and X as loaded; RENAME-FILE of it at the @ prompt gave NO SPACE IN DEFAULT
     * DIRECTORIES (R232.cmds). A user with no pages and no such file: 073B at P+1. */
    mon_config_set_current_user("SYSTEM");
    m50_text(0100, "(NOPAGES)SSY-SYSF-A04:DATA'");
    m50_text(0140, "R7B:DATA'");
    check(
        nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
            c.a == 073 && c.d == 022 && c.t == 033 && c.x == 0100,
        "ND-100 232B SYSTEM renaming a file not there of a user with no pages: 073B at P+1 (R232)");
    /* SSY-SERVER-A05 on lane 2 in the same state (nd-lang R232.cmds with nd100x's guest MON trace): 220B DirectOpen of
     * (ND-OPERATIONS)SSY-SYSF-A05:DATA, D 6 T 2, gave 073B at P+1; sintranx gave 056B and the program went on to 232B,
     * which lane 2 never reached. The same lookup (GFILI, SEPOB, GDEFD in 006-S3FS) as 232B. */
    m50_text(0100, "(NOPAGES)SSY-SYSF-A05:DATA'");
    m50_text(0200, "DATA'");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 0200;
    c.d = 6;
    c.t = 2;
    c.x = 0100;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0220;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 073 && c.d == 6 && c.t == 2 && c.x == 0100,
          "ND-100 220B a file not there of a user with no pages: 073B at P+1 (R232)");
    mon_config_set_current_user("TESTUSER");

    /* nd-lang probe MRN32 on lane 2, as SYSTEM (lane B, 2026-12-22; BUGS.md M137): each case on its own old file,
     * LIST-FILES QR the same before and after, so no case renamed or made a file. P+1 with the number in A, D T X as
     * loaded, unless said. */
    mon_config_set_current_user("SYSTEM");
    {
        static const struct
        {
            const char *old_name;
            const char *new_name;
            unsigned a;
            const char *what;
        } refused[] = {
            {"QR1:DATA'", "QRB:DATA'", 076, "a new name that a file has: 076B (MRN32 1)"},
            {"QR2:DATA'", "(SYSTEM)QRC:DATA'", 021, "a new name with a user part: 021B (MRN32 2)"},
            {"QR3:DATA'", "QR_C:DATA'", 021, "a new name with '_': 021B (MRN32 3)"},
            {"QR4:DATA'", "QRC:DATA;2'", 021, "a new name with a version: 021B (MRN32 4)"},
            {"QR5:DATA'", "QRABCDEFGHIJKLMNOP:DATA'", 044,
             "a new name of 18 characters: 044B (MRN32 5)"},
            {"'", "QRD:DATA'", 057, "an empty old name: 057B (MRN32 6)"},
        };
        make_user_file("SYSTEM", "QR1.DATA");
        make_user_file("SYSTEM", "QR2.DATA");
        make_user_file("SYSTEM", "QR3.DATA");
        make_user_file("SYSTEM", "QR4.DATA");
        make_user_file("SYSTEM", "QR5.DATA");
        make_user_file("SYSTEM", "QRB.DATA");
        for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
        {
            char what[160];
            m50_text(0100, refused[i].old_name);
            m50_text(0140, refused[i].new_name);
            snprintf(what, sizeof what, "ND-100 232B %s, D T X as loaded, no file renamed",
                     refused[i].what);
            check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_ERROR && !ctx.halt_requested &&
                      c.skip == 0 && c.a == refused[i].a && c.d == 022 && c.t == 033 &&
                      c.x == 0100 && user_file_there("SYSTEM", "QR1.DATA") &&
                      user_file_there("SYSTEM", "QR2.DATA") &&
                      user_file_there("SYSTEM", "QR3.DATA") &&
                      user_file_there("SYSTEM", "QR4.DATA") &&
                      user_file_there("SYSTEM", "QR5.DATA") &&
                      user_file_there("SYSTEM", "QRB.DATA") &&
                      !user_file_there("SYSTEM", "QRC.DATA") &&
                      !user_file_there("SYSTEM", "QRD.DATA"),
                  what);
        }
        /* an empty new name: the skip return, A D T X as loaded, and the file keeps its name (MRN32 7) */
        make_user_file("SYSTEM", "QR7.DATA");
        m50_text(0100, "QR7:DATA'");
        m50_text(0140, "'");
        check(nd100_regs(&ctx, &c, 0232, 0140, 0100) == MON_SUCCESS && !ctx.halt_requested &&
                  c.skip == 1 && c.a == 0140 && c.d == 022 && c.t == 033 && c.x == 0100 &&
                  user_file_there("SYSTEM", "QR7.DATA"),
              "ND-100 232B an empty new name: skip, A D T X as loaded, nothing renamed (MRN32 7)");
    }

    mon_config_set_current_user("TESTUSER");
    console->logged_in = console_in;
    snprintf(hp, sizeof hp, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(hp);
}

/* 256B FullFileName from an ND-100 program: X the name, A the buffer, T the default type; the skip
 * return with A D T X as loaded and the full name and an apostrophe written byte by byte, or P+1
 * with the error in A and nothing written (nd-lang probe MONFF on lane 2, as SYSTEM and as LANE2;
 * docs/measurements/moncall-256b-nd100-2026-12-09.md). */
static MonResult nd100_256B(MonContext* ctx, MonNd100* c, uint16_t x, uint16_t t) {
    for (unsigned i = 0; i < 040u; i++) m50_mem[01000 + i] = 0177777u;
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 01000; c->d = 022; c->t = t; c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = 0256;
    return mon_nd100_dispatch(ctx, c);
}

/* The text at word address at, up to and with the apostrophe; the byte after it in out[n+1]. */
static bool m50_has(uint16_t at, const char* want, uint8_t after) {
    size_t n = strlen(want);
    for (size_t i = 0; i <= n; i++) {
        uint16_t w = m50_mem[at + i / 2];
        uint8_t b = (uint8_t)((i & 1u) ? w : (w >> 8));
        if (i < n ? b != (uint8_t)want[i] : b != after) return false;
    }
    return true;
}

static void test_nd100_256B(void) {
    MonContext ctx; MonNd100 c;
    char why[300], hp[1024];
    printf("== 256B FullFileName, ND-100 form (nd-lang MONFF) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 7 }\n"
                    "] }\n");
    mon_config_set_current_user("TESTUSER");
    mon_set_call_command(run_cmd);
    memset(m50_mem, 0, sizeof m50_mem);
    m50_text(0200, "DATA'");
    m50_text(0210, "SYMB'");
    m50_text(0220, "'");
    m50_text(0230, "PROG'");

    make_file("F56A.DATA", 0);
    m50_text(0100, "F56A'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              c.a == 01000 && c.d == 022 && c.t == 0200 && c.x == 0100 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377),
          "ND-100 256B F56A type DATA: skip, the full name and an apostrophe, the byte after kept, A D T X as loaded (MONFF c)");
    m50_text(0100, "F56A:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0210) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B F56A:DATA type SYMB: found (MONFF d)");
    m50_text(0100, "F56'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B F56 type DATA: the one fit (MONFF e)");
    m50_text(0100, "F56A'");
    check(nd100_256B(&ctx, &c, 0100, 0210) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 056 &&
              c.d == 022 && c.t == 0210 && c.x == 0100 && m50_mem[01000] == 0177777u,
          "ND-100 256B F56A type SYMB: 056B at P+1, D T X as loaded, nothing written (MONFF f)");
    check(nd100_256B(&ctx, &c, 0100, 0220) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B F56A, empty type: found (MONFF g)");
    m50_text(0100, "NOSUCHF:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && c.skip == 0 && c.a == 056, "ND-100 256B NOSUCHF:DATA: 056B (MONFF h)");
    m50_text(0100, "'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 057,
          "ND-100 256B an empty name: 057B (MONFF i, SYSTEM and LANE2)");
    m50_text(0100, "(TESTUSER)F56A:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B (own user)F56A:DATA: found (MONFF j)");
    m50_text(0100, "F56A:DATA;1'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B F56A:DATA;1: found (MONFF k)");
    m50_text(0100, "(PACK-ONE:TESTUSER)F56A:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0377), "ND-100 256B (PACK-ONE:own user)F56A:DATA: found (MONFF v)");
    make_user_file("OTHER", "TEST.SYMB");
    snprintf(hp, sizeof hp, "%s/OTHER/TEST.SYMB", root);
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 037, 037), why, sizeof why) == 0, "OTHER's TEST:SYMB access 001777B");
    m50_text(0100, "(OTHER)TEST:SYMB'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0113,
          "ND-100 256B another user's file, public access none: 113B (MONFF l)");
    check(mon_rights_set(hp, MON_RIGHTS_WORD(MON_RIGHT_R, 037, 037), why, sizeof why) == 0, "OTHER's TEST:SYMB public R");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:OTHER)TEST:SYMB;1'", 0377), "ND-100 256B another user's file with public R: found (MONFF C, LANE2)");
    m50_text(0100, "(NOUSER)X:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && c.skip == 0 && c.a == 047, "ND-100 256B (NOUSER)X:DATA: 047B (MONFF m)");
    m50_text(0100, "TERMINAL'");
    check(nd100_256B(&ctx, &c, 0100, 0210) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:SYSTEM)TERMINAL:;1'", 0377), "ND-100 256B TERMINAL type SYMB (MONFF n)");
    m50_text(0100, "F5#6'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && c.skip == 0 && c.a == 021, "ND-100 256B F5#6: 021B (MONFF o)");
    make_file("F56B.DATA", 0);
    m50_text(0100, "F56'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && c.skip == 0 && c.a == 057, "ND-100 256B F56 with F56A and F56B: 057B (MONFF r)");
    /* A and X the same address (MONFF s) */
    m50_text(0100, "F56A'");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 0100; c.d = 022; c.t = 0200; c.x = 0100;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0256;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && c.a == 0100 && c.x == 0100 &&
              m50_has(0100, "(PACK-ONE:TESTUSER)F56A:DATA;1'", 0), "ND-100 256B A = X: the full name over the given one (MONFF s)");
    /* a directory part (probe MONFG): another directory than PACK-ONE 026B; after PACK-ONE a user
     * not in the user list 046B; a user with 0 pages reserved and no such file: 073B on lane 2,
     * not understood, stops by name */
    m50_text(0100, "(NODIR:SYSTEM)F56A:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 026,
          "ND-100 256B (NODIR:SYSTEM)F56A:DATA: 026B (MONFG b)");
    m50_text(0100, "(PACK-ONE:NOUSER)X:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 046,
          "ND-100 256B (PACK-ONE:NOUSER)X:DATA: 046B (MONFG c)");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 },\n"
                    "  { \"name\": \"NOPAGES\", \"directory_index\": 0, \"user_index\": 1, \"ndfs.pages_reserved\": 0 },\n"
                    "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 7 }\n"
                    "] }\n");
    m50_text(0100, "(NOPAGES)UNIQUE--'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 073,
          "ND-100 256B no such file of a user with 0 pages reserved: 073B at P+1 (MONFG d, MUE9)");
    /* own access READ only and WRITE only: found (MONFF A, B as LANE2) */
    make_file("G56R.DATA", 0);
    host_path_of(hp, sizeof hp, "G56R.DATA");
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, MON_RIGHT_R), why, sizeof why) == 0, "G56R own R");
    m50_text(0100, "G56R:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1, "ND-100 256B own file with own R only: found (MONFF A)");
    check(mon_rights_set(hp, MON_RIGHTS_WORD(0, 0, MON_RIGHT_W), why, sizeof why) == 0, "G56R own W");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_SUCCESS && c.skip == 1, "ND-100 256B own file with own W only: found (MONFF B)");

    mon_set_call_command(NULL);
    console->logged_in = console_in;
    snprintf(hp, sizeof hp, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(hp);
}

/* 256B with entered floppy directories (nd-lang probe MONFN on lane 2 as SYSTEM, the NOTIS lane, 2026-12-24, run
 * prbfn1): FLOPPY-DISC-1 unit 0 210691C02-EN-01D holding (FLOPPY-USER)DS-INSTALL-C:XCOM, unit 1 211093A00-EN-01D
 * holding (FLOPPY-USER)IN-DS-ID-EN-A00:INIT. The directory and the user are matched whole or short, and the answer
 * carries the directory's whole name: (PACK:SYSTEM) is written back as (PACK-ONE:SYSTEM). */
static char fn_floppy[2][240];
static int fn_dir_count(void *ctx)
{
    (void)ctx;
    return 3;
}
static int fn_dir_entry(void *ctx, int i, MonDirectoryInfo *out)
{
    (void)ctx;
    if (i < 0 || i > 2)
        return -1;
    memset(out, 0, sizeof *out);
    if (i == 0)
    {
        snprintf(out->name, sizeof out->name, "%s", "PACK-ONE");
        snprintf(out->device, sizeof out->device, "%s", "DISC-75MB-1");
        out->is_main = out->is_default = true;
        return 0;
    }
    snprintf(out->name, sizeof out->name, "%s", i == 1 ? "210691C02-EN-01D" : "211093A00-EN-01D");
    snprintf(out->device, sizeof out->device, "%s", "FLOPPY-DISC-1");
    snprintf(out->host_root, sizeof out->host_root, "%s", fn_floppy[i - 1]);
    out->index = 39 + i;
    out->unit = i - 1;
    return 0;
}
static void fn_put(const char *folder, const char *file)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/FLOPPY-USER", folder);
    mkdir(folder, 0755);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/FLOPPY-USER/%s", folder, file);
    FILE *f = fopen(path, "wb");
    if (f)
        fclose(f);
}
static void fn_remove(const char *folder, const char *file)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/FLOPPY-USER/%s", folder, file);
    unlink(path);
}
static void test_nd100_256B_entered_floppy(void)
{
    MonContext ctx;
    MonNd100 c;
    char hp[1024];
    static MonDirectoryHost fake;
    printf("== 256B FullFileName with entered floppies (nd-lang MONFN) ==\n");
    MonSession *console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 }\n"
                    "] }\n");
    mon_config_set_current_user("SYSTEM");
    snprintf(fn_floppy[0], sizeof fn_floppy[0], "%.200s/fn-floppy-0", root);
    snprintf(fn_floppy[1], sizeof fn_floppy[1], "%.200s/fn-floppy-1", root);
    fn_put(fn_floppy[0], "DS-INSTALL-C.XCOM");
    fn_put(fn_floppy[0], "DS-X1.PROG");
    fn_put(fn_floppy[0], "DS-X2.PROG");
    fn_put(fn_floppy[1], "IN-DS-ID-EN-A00.INIT");
    fn_put(fn_floppy[1], "UE-RENAME-A01.PROG");
    fn_put(fn_floppy[0], "UE-RENAME-A01.PROG");
    snprintf(hp, sizeof hp, "%s/SYSTEM", root);
    mkdir(hp, 0755);
    snprintf(hp, sizeof hp, "%s/SYSTEM/SINTRAN.DATA", root);
    FILE *f = fopen(hp, "wb");
    if (f)
        fclose(f);
    const MonHostServices old = *mon_host_services();
    MonHostServices h = old;
    fake = *mon_host_files_builtin();
    fake.dir_count = fn_dir_count;
    fake.dir_entry = fn_dir_entry;
    h.directories = &fake;
    mon_host_services_set(&h);
    memset(m50_mem, 0, sizeof m50_mem);
    m50_text(0200, "XCOM'");
    m50_text(0210, "DATA'");
    m50_text(0220, "init'");
    m50_text(0230, "PROG'");
    static const char *const ds[] = {"(210691:FLOPPY-USER)DS-INSTALL'",
                                     "(210691C02-EN-01D:FLOPPY-USER)DS-INSTALL-C:XCOM'",
                                     "(210691:F)DS-INSTALL'"};
    for (unsigned i = 0; i < 3u; i++)
    {
        m50_text(0100, ds[i]);
        const MonResult r = nd100_256B(&ctx, &c, 0100, 0200);
        if (c.skip != 1)
            printf("  %s: skip %d A %o%s%s\n", ds[i], c.skip, (unsigned)c.a,
                   ctx.halt_requested ? ", stopped: " : "",
                   ctx.halt_requested ? ctx.halt_reason : "");
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 01000 &&
                  c.d == 022 && c.t == 0200 && c.x == 0100 &&
                  m50_has(01000, "(210691C02-EN-01D:FLOPPY-USER)DS-INSTALL-C:XCOM;1'", 0377),
              "ND-100 256B a floppy's file, directory, user and name whole or short: the whole "
              "name (MONFN a b c)");
    }
    m50_text(0100, "(210691:FLOPPY-USER)NOSUCH'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 056 && m50_mem[01000] == 0177777u,
          "ND-100 256B no such file on the floppy: 056B, the buffer untouched (MONFN d)");
    m50_text(0100, "(210691:NOUSER)DS-INSTALL'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 046 && m50_mem[01000] == 0177777u,
          "ND-100 256B no such user on the floppy: 046B (MONFN e)");
    m50_text(0100, "(PACK:SYSTEM)SINTRAN:DATA'");
    check(nd100_256B(&ctx, &c, 0100, 0210) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(PACK-ONE:SYSTEM)SINTRAN:DATA;1'", 0377),
          "ND-100 256B (PACK:SYSTEM): written back as PACK-ONE (MONFN f)");
    m50_text(0100, "(211093:f)in-'");
    check(nd100_256B(&ctx, &c, 0100, 0220) == MON_SUCCESS && c.skip == 1 &&
              m50_has(01000, "(211093A00-EN-01D:FLOPPY-USER)IN-DS-ID-EN-A00:INIT;1'", 0377),
          "ND-100 256B (211093:f)in- type init: the whole name, the type in capitals (MONFN g)");
    m50_text(0100, "(21:FLOPPY-USER)UE-RENAME-A01:PROG'");
    check(nd100_256B(&ctx, &c, 0100, 0230) == MON_ERROR && !ctx.halt_requested && c.a == 027,
          "ND-100 256B a directory name that fits two floppies: 027B (MONFN h)");
    m50_text(0100, "(999:FLOPPY-USER)DS-INSTALL'");
    check(nd100_256B(&ctx, &c, 0100, 0200) == MON_ERROR && !ctx.halt_requested && c.a == 026,
          "ND-100 256B no such directory: 026B (MONFN i)");
    m50_text(0100, "(210691:FLOPPY-USER)DS-'");
    check(nd100_256B(&ctx, &c, 0100, 0230) == MON_ERROR && !ctx.halt_requested && c.a == 057,
          "ND-100 256B a name that fits several files on the floppy: 057B (MONFN j)");
    /* 50B OpenFile on the same names, the IN-DS-ID-EN-A00 installer's form (nd-lang probe MONFN, the NOTIS lane, lane 2
     * as SYSTEM, run prbfn1): X the name, A the default type, D 4, T 3. Each name that fits one file opened it (the
     * skip return, A the file number: 101B for each, as each was closed with 43B T 177777B before the next; why lane 2
     * gave 101B and not 100B, the first number, was not followed, so only "a file number" is checked here); a
     * directory part that fits both floppies gave 027B, one that fits no directory 026B, P+1. sintranx answered
     * (211093:F)IN- with 073B (round of 2026-12-24, MON log #80). */
    {
        static const struct { const char* name; uint16_t type_at; uint16_t want_a; int skip; const char* what; } o50[] = {
            {"(210691:FLOPPY-USER)DS-INSTALL'", 0240, 0101, 1, "the directory short"},
            {"(210691:F)DS-INSTALL'", 0240, 0101, 1, "the directory and the user short"},
            {"(211093:f)in-'", 0220, 0101, 1, "the installer's name (sintranx gave 073B)"},
            {"(21:FLOPPY-USER)UE-RENAME-A01:PROG'", 0230, 027, 0, "a directory part that fits two floppies: 027B"},
            {"(999:FLOPPY-USER)DS-INSTALL'", 0240, 026, 0, "no such directory: 026B"},
        };
        m50_text(0240, "XCOM'");
        for (unsigned i = 0; i < sizeof o50 / sizeof o50[0]; i++) {
            char what[200];
            m50_text(0100, o50[i].name);
            memset(&c, 0, sizeof c);
            c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.x = 0100; c.a = o50[i].type_at; c.d = 4; c.t = 3;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 050;
            const MonResult r = mon_nd100_dispatch(&ctx, &c);
            const bool a_ok = o50[i].skip ? (c.a >= 0100u && c.a < 0200u) : c.a == o50[i].want_a;
            if (c.skip != o50[i].skip || !a_ok)
                printf("  50B %s: skip %d A %o%s%s\n", o50[i].name, c.skip, (unsigned)c.a,
                       ctx.halt_requested ? ", stopped: " : "", ctx.halt_requested ? ctx.halt_reason : "");
            snprintf(what, sizeof what, "ND-100 50B on an entered floppy, %s (MONFN)", o50[i].what);
            check((o50[i].skip ? r == MON_SUCCESS : r == MON_ERROR) && !ctx.halt_requested &&
                      c.skip == o50[i].skip && a_ok && c.d == 4 && c.t == 3 && c.x == 0100,
                  what);
            if (c.skip == 1)
                (void)mon_file_close(c.a);
        }
    }
    mon_host_services_set(&old);
    fn_remove(fn_floppy[0], "DS-INSTALL-C.XCOM");
    fn_remove(fn_floppy[0], "DS-X1.PROG");
    fn_remove(fn_floppy[0], "DS-X2.PROG");
    fn_remove(fn_floppy[0], "UE-RENAME-A01.PROG");
    fn_remove(fn_floppy[1], "IN-DS-ID-EN-A00.INIT");
    fn_remove(fn_floppy[1], "UE-RENAME-A01.PROG");
    for (unsigned i = 0; i < 2u; i++)
    {
        snprintf(hp, sizeof hp, "%s/FLOPPY-USER", fn_floppy[i]);
        rmdir(hp);
        rmdir(fn_floppy[i]);
    }
    snprintf(hp, sizeof hp, "%s/SYSTEM/SINTRAN.DATA", root);
    unlink(hp);
    console->logged_in = console_in;
    snprintf(hp, sizeof hp, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(hp);
}

/* 243B GetDirNameIndex and 213B GetDirUserIndexes from an ND-100 program: X the name; the skip
 * return with the results in A and T (243B) or T (213B), or P+1 with the error in A and D T X as
 * loaded (nd-lang probe MONFH on lane 2, as SYSTEM;
 * docs/measurements/moncall-256b-nd100-2026-12-09.md section 5). */
static MonResult nd100_x(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t x) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = 011; c->d = 022; c->t = 033; c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* 243B with the floppy 210518C03-SW-01D entered (nd-lang probe MONFJ, lane 2 as SYSTEM, 2026-12-23, after
 * ENTER-DIRECTORY 210518C03-SW-01D,FLOPPY-DISC-1,0; LIST-DIRECTORIES-ENTERED printed DIR INDEX 0 : DISC-75MB-1 UNIT 0 :
 * PACK-ONE and DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D): 210518C03-SW-01D, the short 210518C03-SW (the
 * name UE-INSTALL-C gives) and 210518C took the skip with A 1, T 050B; PACK-ONE skip A 0 T 0; QQNONE P+1 026B, D T X
 * as loaded. */
static int fj_dev2; /* 1: the floppy is on FLOPPY-DISC-2, a device not measured */
/* 1: the list of nd-lang probe MONFK (lane 2 as SYSTEM, 2026-12-24): floppy unit 1, floppy unit 0, SCSI ID 1 (refused),
 * SCSI ID 0 entered in that order; LIST-DIRECTORIES-ENTERED gave 0 PACK-ONE, 2 SCSI-PACK, 40 210881K05-XX-01D (unit 1),
 * 41 210518C03-SW-01D (unit 0). */
static int fk_list;
static int fj_dir_count(void *ctx)
{
    (void)ctx;
    return fk_list == 2 ? 3 : fk_list ? 4 : 2;
}
static int fj_dir_entry(void *ctx, int i, MonDirectoryInfo *out)
{
    (void)ctx;
    if (i < 0 || i >= fj_dir_count(ctx))
        return -1;
    memset(out, 0, sizeof *out);
    if (fk_list == 1 && i >= 1)
    {
        /* MONFK: floppies entered first (A 1 for both units), then DISC-SCSI-1 (A 2) */
        static const char *const nm[] = {"SCSI-PACK", "210881K05-XX-01D", "210518C03-SW-01D"};
        static const char *const dv[] = {"DISC-SCSI-1", "FLOPPY-DISC-1", "FLOPPY-DISC-1"};
        static const int ix[] = {2, 40, 41};
        static const int un[] = {0, 1, 0};
        static const int ni[] = {2, 1, 1};
        snprintf(out->name, sizeof out->name, "%s", nm[i - 1]);
        snprintf(out->device, sizeof out->device, "%s", dv[i - 1]);
        out->index = ix[i - 1];
        out->unit = un[i - 1];
        out->has_name_index = true;
        out->name_index = ni[i - 1];
        return 0;
    }
    if (fk_list == 2 && i >= 1)
    {
        /* MONFK2 (LIST-DIRECTORIES-ENTERED 0 PACK-ONE, 1 SCSI-PACK, 40 210518C03-SW-01D): DISC-SCSI-1 entered first
         * (A 1), then the floppy (A 2) */
        snprintf(out->name, sizeof out->name, "%s", i == 1 ? "SCSI-PACK" : "210518C03-SW-01D");
        snprintf(out->device, sizeof out->device, "%s", i == 1 ? "DISC-SCSI-1" : "FLOPPY-DISC-1");
        out->index = i == 1 ? 1 : 40;
        out->unit = 0;
        out->has_name_index = true;
        out->name_index = i == 1 ? 1 : 2;
        return 0;
    }
    if (i == 0)
    {
        snprintf(out->name, sizeof out->name, "%s", "PACK-ONE");
        snprintf(out->device, sizeof out->device, "%s", "DISC-75MB-1");
        out->index = 0;
        out->is_main = out->is_default = true;
    }
    else
    {
        snprintf(out->name, sizeof out->name, "%s", "210518C03-SW-01D");
        snprintf(out->device, sizeof out->device, "%s",
                 fj_dev2 ? "FLOPPY-DISC-2" : "FLOPPY-DISC-1");
        out->index = 40;
        /* MONFJ: the floppy the only device entered, A 1; fj_dev2: a host that gives no name index */
        out->has_name_index = !fj_dev2;
        out->name_index = 1;
    }
    return 0;
}
/* RG text 72 through 317B from an ND-100 program, with the RG floppy 210193C02-EN-01D entered (index 40, FLOPPY-DISC-1
 * unit 0): "RELEASE-DIRECTORY 210193C-EN-01D" (a short name) printed nothing, came back at P+1 with A D T X as loaded,
 * and LIST-DIRECTORIES-ENTERED then showed only PACK-ONE; the full name after that printed CR LF DIRECTORY NOT ENTERED
 * CR LF, P+1 (nd-lang probes RLDA and RLDB, MON lane low boot 3, lane 2 as SYSTEM, WSL ~/mlow-b3/run). */
static int rd_entered; /* 1: the floppy is entered */
static int rd_released;
static int rd_dir_count(void *ctx) { (void)ctx; return rd_entered ? 2 : 1; }
static int rd_dir_entry(void *ctx, int i, MonDirectoryInfo *out)
{
    (void)ctx;
    if (i < 0 || i >= rd_dir_count(ctx)) return -1;
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, "%s", i == 0 ? "PACK-ONE" : "210193C02-EN-01D");
    snprintf(out->device, sizeof out->device, "%s", i == 0 ? "DISC-75MB-1" : "FLOPPY-DISC-1");
    out->index = i == 0 ? 0 : 40;
    out->is_main = out->is_default = i == 0;
    return 0;
}
static int rd_release_dir(void *ctx, int index)
{
    (void)ctx;
    if (index != 40 || !rd_entered) return -1;
    rd_entered = 0;
    rd_released++;
    return 0;
}
static void test_nd100_70B_release_directory_short(void)
{
    MonContext ctx;
    MonNd100 c;
    static MonDirectoryHost fake;
    printf("== 70B RELEASE-DIRECTORY of an entered floppy by its short name (RG text 72, RLDA, RLDB) ==\n");
    const MonHostServices old = *mon_host_services();
    MonHostServices h = old;
    fake = *mon_host_files_builtin();
    fake.dir_count = rd_dir_count;
    fake.dir_entry = rd_dir_entry;
    fake.release_dir = rd_release_dir;
    fake.ctx = NULL;
    h.directories = &fake;
    mon_host_services_set(&h);
    rd_entered = 1;
    rd_released = 0;
    mon_file_table_set_console(&in503_console);
    in503_text = ""; in503_pos = 0;
    mon_terminal_state_reset();
    out_len = 0; out_text[0] = '\0';
    MonResult r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY 210193C-EN-01D'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && out_len == 0 && rd_released == 1 && !rd_entered &&
              c.skip == 0 && c.a == 03200 && c.d == 1 && c.t == 2 && c.x == 3,
          "RLDA: 70B RELEASE-DIRECTORY 210193C-EN-01D released 210193C02-EN-01D, nothing printed, P+1");
    out_len = 0; out_text[0] = '\0';
    r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY 210193C02-EN-01D'", 0);
    check(r == MON_SUCCESS && !ctx.halt_requested && strcmp(out_text, "\r\nDIRECTORY NOT ENTERED\r\n") == 0 &&
              rd_released == 1,
          "RLDB: 70B RELEASE-DIRECTORY of the name no longer entered: CR LF DIRECTORY NOT ENTERED CR LF, P+1");
    /* the main directory from a program was not measured: it stops by name and is not released */
    out_len = 0; out_text[0] = '\0';
    r = nd100_70B_at(&ctx, &c, "RELEASE-DIRECTORY PACK-ONE'", 0);
    check(ctx.halt_requested && out_len == 0, "70B RELEASE-DIRECTORY of the main directory: not measured, stops");
    mon_host_services_set(&old);
}

static void test_nd100_243B_entered_floppy(void)
{
    MonContext ctx;
    MonNd100 c;
    static MonDirectoryHost fake;
    printf("== 243B GetDirNameIndex with an entered floppy (nd-lang MONFJ) ==\n");
    const MonHostServices old = *mon_host_services();
    MonHostServices h = old;
    fake = *mon_host_files_builtin();
    fake.dir_count = fj_dir_count;
    fake.dir_entry = fj_dir_entry;
    h.directories = &fake;
    mon_host_services_set(&h);
    fj_dev2 = 0;
    memset(m50_mem, 0, sizeof m50_mem);
    static const char *const fl[] = {"210518C03-SW-01D'", "210518C03-SW'", "210518C'"};
    for (unsigned i = 0; i < 3u; i++)
    {
        m50_text(0100, fl[i]);
        const MonResult r = nd100_x(&ctx, &c, 0243, 0100);
        if (c.skip != 1)
            printf("  %s: skip %d A %o%s%s\n", fl[i], c.skip, (unsigned)c.a,
                   ctx.halt_requested ? ", stopped: " : "",
                   ctx.halt_requested ? ctx.halt_reason : "");
        check(
            r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 1 && c.t == 050 &&
                c.d == 022 && c.x == 0100,
            "ND-100 243B 210518C03-SW-01D, 210518C03-SW, 210518C: skip, A 1, T 050B (MONFJ a b e)");
    }
    m50_text(0100, "PACK-ONE'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.t == 0,
          "ND-100 243B PACK-ONE with a floppy entered: skip, A 0, T 0 (MONFJ c)");
    m50_text(0100, "QQNONE'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 &&
              c.a == 026 && c.d == 022 && c.t == 033 && c.x == 0100,
          "ND-100 243B QQNONE: 026B, D T X as loaded (MONFJ d)");
    /* 213B with the entered floppy before the colon (nd-lang probe M2DUI, MON lane low's boot 23, 2026-12-25):
     * lane 2 gave 210518C03-SW-01D:FLOPPY-USER the skip with T 024000B (directory 050B, user 0) and the floppy's
     * SYSTEM 046B. The host gives no user indexes for another directory (Q99), so it stops by name rather than
     * answering 026B; a directory that is not entered keeps 026B (M2DUI 07). */
    m50_text(0100, "210518C03-SW-01D:FLOPPY-USER'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && ctx.halt_requested,
          "ND-100 213B an entered floppy before the colon: stops by name, not 026B (M2DUI 01)");
    ctx.halt_requested = false;
    m50_text(0100, "QQNODIR:SYSTEM'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && !ctx.halt_requested && c.a == 026,
          "ND-100 213B a directory not entered with a floppy entered: 026B (M2DUI 07)");
    fj_dev2 = 1;
    m50_text(0100, "210518C03-SW'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_ERROR && ctx.halt_requested,
          "ND-100 243B for a directory whose name index the host does not give: stops by name");
    fj_dev2 = 0;
    fk_list = 1;
    m50_text(0100, "210518C03-SW-01D'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 1 && c.t == 051,
          "ND-100 243B floppy unit 0 at DIR INDEX 41: skip, A 1, T 051B (MONFK d)");
    m50_text(0100, "210881K05-XX-01D'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              c.a == 1 && c.t == 050 && c.d == 022 && c.x == 0100,
          "ND-100 243B floppy unit 1 at DIR INDEX 40: skip, A 1, T 050B (MONFK e)");
    m50_text(0100, "SCSI-PACK'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 2 && c.t == 2,
          "ND-100 243B SCSI-PACK, entered after the floppies: skip, A 2, T 2 (MONFK b)");
    fk_list = 2;
    m50_text(0100, "SCSI-PACK'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 1 && c.t == 1,
          "ND-100 243B SCSI-PACK, entered first: skip, A 1, T 1 (MONFK2 b)");
    m50_text(0100, "210518C03-SW-01D'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 2 && c.t == 050,
          "ND-100 243B the floppy, entered after DISC-SCSI-1: skip, A 2, T 050B (MONFK2 d)");
    fk_list = 0;
    /* 244B for an entered directory other than the main one (BUGS M207): lane 2 (probe APPGB, ~/app-keep/gdir) gave
     * A 3 and the floppy's own directory record, which the host does not give; so it stops by name, never the
     * "nothing entered" answer of A 1 and zeros it gave before. T 051B, with only the floppy at DIR INDEX 40 entered,
     * keeps A 1 and zeros (APPGB with one floppy). */
    memset(m50_mem, 0, sizeof m50_mem);
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = 050; c.x = 0400;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0244;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
          "ND-100 244B T 050B, the entered floppy: stops by name, the host gives no directory record (M207)");
    memset(m50_mem, 0377, sizeof m50_mem);
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = 051; c.x = 0400;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0244;
    {
        int zeros = 1;
        const MonResult r244 = mon_nd100_dispatch(&ctx, &c);
        for (int w = 0; w < 025; w++) if (m50_mem[0400 + w] != 0) zeros = 0;
        check(r244 == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 1 && zeros,
              "ND-100 244B T 051B, nothing entered there: skip, A 1, zeros (APPGB)");
    }
    /* 245B for the name index of an entered device (BUGS M209): 243B gives FLOPPY-DISC-1 name index 1 here
     * (MONFJ), and lane 2's 1 to 23B zeros (MB9B to MB9E, M2NE) were measured with nothing but the main pack
     * entered. FLOPPY-DISC-1's entry was not measured: it stops by name, never the zeros of an unused index. Name
     * index 2, given to no device here, keeps the zeros. */
    {
        static const uint16_t nidx[2] = {1, 2};
        for (int k = 0; k < 2; k++) {
            int zeros = 1;
            for (int w = 0; w < 14; w++) m50_mem[0200 + w] = 052525;
            memset(&c, 0, sizeof c);
            c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 011; c.d = 022; c.t = nidx[k]; c.x = 0200;
            memset(&ctx, 0, sizeof ctx);
            ctx.mon_number = 0245;
            const MonResult r245 = mon_nd100_dispatch(&ctx, &c);
            for (int w = 0; w < 14; w++) if (m50_mem[0200 + w] != 0) zeros = 0;
            if (k == 0)
                check(r245 == MON_ERROR && ctx.halt_requested && m50_mem[0200] == 052525,
                      "ND-100 245B name index 1, FLOPPY-DISC-1 entered: stops by name, buffer not written (M209)");
            else
                check(r245 == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && zeros,
                      "ND-100 245B name index 2, no device given it: skip, 14 words of 0 (MB9B)");
        }
    }
    mon_host_services_set(&old);
}

static void test_nd100_243B_213B(void) {
    MonContext ctx; MonNd100 c;
    char hp[1024];
    printf("== 243B GetDirNameIndex, 213B GetDirUserIndexes, ND-100 forms (nd-lang MONFH) ==\n");
    MonSession* console = mon_session();
    const bool console_in = console->logged_in;
    console->logged_in = true;
    write_user_list("{ \"users\": ["
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },"
                    "  { \"name\": \"UTILITY\", \"directory_index\": 0, \"user_index\": 2 },"
                    "  { \"name\": \"RT\", \"directory_index\": 0, \"user_index\": 5 },"
                    "  { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 }"
                    "] }");
    mon_config_set_current_user("SYSTEM");
    memset(m50_mem, 0, sizeof m50_mem);
    static const char* const dirs_ok[] = { "PACK-ONE'", "PACK'", "'", "pack-one'" };
    for (unsigned i = 0; i < 4u; i++) {
        m50_text(0100, dirs_ok[i]);
        check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0 &&
                  c.t == 0 && c.d == 022 && c.x == 0100, "ND-100 243B PACK-ONE, PACK, empty, pack-one: skip, A 0, T 0 (MONFH a b c e)");
    }
    m50_text(0100, "NODIR'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 026 &&
              c.d == 022 && c.t == 033 && c.x == 0100, "ND-100 243B NODIR: 026B, D T X as loaded (MONFH d)");
    m50_text(0100, "PACK-ONE:'");
    check(nd100_x(&ctx, &c, 0243, 0100) == MON_ERROR && c.skip == 0 && c.a == 026, "ND-100 243B PACK-ONE: 026B (MONFH f)");

    static const char* const dirs_abbrev[] = { "P-O'", "PACK-'", "P-ONE'" };
    for (unsigned i = 0; i < 3u; i++) {
        m50_text(0100, dirs_abbrev[i]);
        check(nd100_x(&ctx, &c, 0243, 0100) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.t == 0,
              "ND-100 243B P-O, PACK-, P-ONE: skip, A 0, T 0 (MONFI b c e)");
    }
    static const char* const dirs_no[] = { "PACK-ONE-X'", "ND-10624A'" };
    for (unsigned i = 0; i < 2u; i++) {
        m50_text(0100, dirs_no[i]);
        check(nd100_x(&ctx, &c, 0243, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 026,
              "ND-100 243B PACK-ONE-X, ND-10624A: 026B (MONFI d a)");
    }

    m50_text(0100, "SYSTEM'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.t == 0 &&
              c.a == 011 && c.d == 022 && c.x == 0100, "ND-100 213B SYSTEM: skip, T 0, A D X as loaded (MONFH g)");
    static const char* const ronny[] = { "RONNY'", "PACK-ONE:RONNY'", "RON'" };
    for (unsigned i = 0; i < 3u; i++) {
        m50_text(0100, ronny[i]);
        check(nd100_x(&ctx, &c, 0213, 0100) == MON_SUCCESS && c.skip == 1 && c.t == 07 && c.a == 011,
              "ND-100 213B RONNY, PACK-ONE:RONNY, RON: T 000007B (MONFH h i l)");
    }
    m50_text(0100, "UTIL'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_SUCCESS && c.skip == 1 && c.t == 02, "ND-100 213B UTIL: T 000002B (MONFH n)");
    m50_text(0100, "NOUSER'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && c.skip == 0 && c.a == 047 && c.t == 033, "ND-100 213B NOUSER: 047B (MONFH j)");
    m50_text(0100, "'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && c.skip == 0 && c.a == 045, "ND-100 213B empty: 045B (MONFH k)");
    m50_text(0100, "R'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && c.skip == 0 && c.a == 045, "ND-100 213B R (RONNY, RT): 045B (MONFH o)");
    m50_text(0100, "NODIR:RONNY'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && c.skip == 0 && c.a == 026, "ND-100 213B NODIR:RONNY: 026B (MONFH m)");
    m50_text(0100, "(RONNY)'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 021,
          "ND-100 213B (RONNY): 021B (MONFH p)");
    /* ":SYSTEM'" (nd-lang probe MONFQ case q, MON lane low's boot 22, 2026-12-25, as SYSTEM): skip, A 11 D 22 T 0,
     * as "SYSTEM'" (case g). IN-FORT-XX-K02's _files_left asks 213B this name. */
    m50_text(0100, ":SYSTEM'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.t == 0 &&
              c.a == 011 && c.d == 022, "ND-100 213B :SYSTEM: skip, T 0, as SYSTEM (MONFQ q)");
    /* MON lane high's probe M213A on lane 2 (row MHR39, boot 460, base8, SYSTEM; WSL ~/mlow-keep/b460-transcript.txt and
     * b460-emulator.err). SET-PAR:@DA' is the text DS-SERVICE-D04 built on sintranx m30. system' took the skip with
     * T 0, as SYSTEM' (below). */
    /* FLPAR with kind U (the user part): every byte outside letters, digits, "-", "'" and ":" gives 021B at P+1 (L07
     * 006-S3FS 046466B-046471B -> 046616B -> 047031B). Measured: @ ; * (boot 460) and ( (MONFH p); '"' and ")" follow
     * from the same carved test. */
    static const char* const kind_u_021[] = {"SET-PAR:@DA'", "@DA'", "SY@STEM'", "SY;STEM'", "SY*STEM'", "SY\"STEM'",
                                             "SY)STEM'"};
    for (size_t i = 0; i < sizeof kind_u_021 / sizeof kind_u_021[0]; i++) {
        char what[96];
        m50_text(0100, kind_u_021[i]);
        snprintf(what, sizeof what, "ND-100 213B %s: 021B at P+1 (FLPAR kind U)", kind_u_021[i]);
        check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 021, what);
    }
    /* "." is found by REMCH (061451B-061474B) before FLPAR and sends the name down the remote-system path (MUIDI
     * 105040B). Lane 2, MON lane high's row MHR40 (boot 475, base8, SYSTEM; WSL ~/mlow-keep/b475-transcript.txt and
     * b475-emulator.err): all seven names below gave P+1 with A 260B and D T X as loaded. The debugger read of boot
     * 499 (WSL ~/mh-keep/b499-dbg.txt) shows why: FILUS (020274B) switches to page table 3 (020360B), reads the
     * word at 026001B (LDX 112, LDA ,X 0) and gets 146142B; SKP IF DA GRE 0 (020365B) fails, so 020572B loads
     * 260B (LDA 34) and the call returns at P+1. The name after the "." is not looked at. S@Y.STEM': REMCH reads
     * the whole name before FLPAR, so the "." sends it the same way (carve, not measured). That word at 026001B is
     * the remote-access state of a machine with no remote system: BUGS M247 keeps that as an open note. */
    static const char* const remote[] = {".SYSTEM'", "SY.STEM'", "A.SYSTEM'", "NODEX.SYSTEM'", "SYSTEM.SYSTEM'",
                                         ".'", "SY.STEM.X'", "S@Y.STEM'"};
    for (size_t i = 0; i < sizeof remote / sizeof remote[0]; i++) {
        char what[96];
        m50_text(0100, remote[i]);
        snprintf(what, sizeof what, "ND-100 213B %s: P+1, A 260B, D T X as loaded (MHR40, boot 475)", remote[i]);
        check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0260 &&
                  c.d == 022 && c.t == 033 && c.x == 0100, what);
        ctx.halt_requested = false;
    }
    m50_text(0100, "system'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.t == 0,
          "ND-100 213B system (lower case): skip, T 0, as SYSTEM (M213A, boot 460)");
    m50_text(0100, "::SYSTEM'");
    check(nd100_x(&ctx, &c, 0213, 0100) == MON_ERROR && ctx.halt_requested, "ND-100 213B ::SYSTEM: not measured, stops");
    ctx.halt_requested = false;

    console->logged_in = console_in;
    snprintf(hp, sizeof hp, "%s/%s", root, MON_CONFIG_USER_FILE);
    unlink(hp);
}

/* 221B CreateFile with a page count, as SINTRAN III VSX/500 L gave it on lane 2 (nd-lang probes
 * ALC1 and ALC2, docs/measurements/moncall-221b-pages-2026-12-02.md; tests/moncall M221 cases
 * 05 and 06) and as the carved MCRFI and CUSED code orders it: 021B and 076B before the count,
 * a negative count 067B, used + count over the quota 075B (equal is taken), no room 067B with
 * the charge given back; a refused create leaves no file. The pages are charged to the owner
 * in USERS.JSON and given back when the file is deleted with 54B. */
static void test_221B_pages_as_sintran(void) {
    MonContext ctx;
    printf("== 221B CreateFile: page counts, quota and room ==\n");
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 200, \"ndfs.pages_used\": 100 }\n"
                    "] }\n");
    mon_config_set_current_user("TESTUSER");

    check(call_m23_221(&ctx, "P221-A", 0u, 0xFFFFFFFFu) == MON_ERROR &&
              ctx.error_code == 067 && size_of("P221-A.DATA") == -1 &&
              users_json_pages_used(100),
          "221B -1 pages: 067B, no file, nothing charged (ALC1 01, M221 05)");
    check(call_m23_221(&ctx, "P221-A", 0u, 0u) == MON_SUCCESS && size_of("P221-A.DATA") == 0 &&
              users_json_pages_used(100),
          "221B the same name, 0 pages: made, nothing charged (ALC1 02)");
    check(call_m23_221(&ctx, "P221-A", 0u, 0xFFFFFFFFu) == MON_ERROR &&
              ctx.error_code == MON_ERR_FILE_ALREADY_EXISTS,
          "221B a file that is there, -1 pages: 076B before the count (ALC1 03)");
    check(call_m23_221(&ctx, "\"P221-Q\"", 0u, 0xFFFFFFFFu) == MON_ERROR &&
              ctx.error_code == MON_ERR_ILLEGAL_CHARACTER,
          "221B a name in quotes, -1 pages: 021B before the count (ALC1 04)");
    check(call_m23_221(&ctx, "P221-F", 0u, 0x80000000u) == MON_ERROR &&
              ctx.error_code == 067 && size_of("P221-F.DATA") == -1,
          "221B 20000000000B pages (high bit set): 067B (ALC1 10)");
    check(call_m23_221(&ctx, "P221-B", 0u, 07777777u) == MON_ERROR &&
              ctx.error_code == 075 && size_of("P221-B.DATA") == -1 &&
              users_json_pages_used(100),
          "221B 7777777B pages over the quota: 075B, no file, nothing charged (ALC1 05, M221 06)");
    check(call_m23_221(&ctx, "P221-C", 0u, 10u) == MON_SUCCESS && size_of("P221-C.DATA") == 0 &&
              users_json_has("\"ndfs.pages_used\":\t110"),
          "221B 10 pages: made with 0 bytes, 10 pages charged (ALC1 11)");
    check(call_m23_221(&ctx, "P221-D", 0u, 90u) == MON_SUCCESS &&
              users_json_has("\"ndfs.pages_used\":\t200"),
          "221B 90 pages to exactly the quota: made (CUSED: reserved - used not negative)");
    check(call_m23_221(&ctx, "P221-E", 0u, 1u) == MON_ERROR && ctx.error_code == 075 &&
              size_of("P221-E.DATA") == -1,
          "221B one page more: 075B (ALC1 08 and 09 after 07 used the quota)");
    check(call_54B(&ctx, "P221-C:DATA'") == MON_SUCCESS && size_of("P221-C.DATA") == -1 &&
              users_json_has("\"ndfs.pages_used\":\t190"),
          "54B the 10-page file: deleted, its pages given back");

    /* No room: a quota bigger than any host disk this runs on (2000000000 pages, 4 TB). */
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11,\n"
                    "    \"ndfs.pages_reserved\": 2147483647, \"ndfs.pages_used\": 0 }\n"
                    "] }\n");
    check(call_m23_221(&ctx, "P221-G", 0u, 2000000000u) == MON_ERROR &&
              ctx.error_code == 067 && size_of("P221-G.DATA") == -1 &&
              users_json_has("\"ndfs.pages_used\":\t0"),
          "221B inside the quota but more than the room: 067B, the charge given back (ALC2 01, 03)");

    /* The owner's page counts not known: stopped by name, no file. */
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 11 }\n"
                    "] }\n");
    check(call_m23_221(&ctx, "P221-H", 0u, 4u) == MON_ERROR && ctx.halt_requested &&
              size_of("P221-H.DATA") == -1,
          "221B 4 pages with no ndfs.pages_reserved: stopped by name, no file");
    check(call_m23_221(&ctx, "P221-I", 0u, 0u) == MON_SUCCESS,
          "221B 0 pages needs no page counts");

    {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", root, MON_CONFIG_USER_FILE);
        unlink(p);
    }
}

/* 310B In8AndFlag from an ND-100 program (nd-lang probe MONQX, lane 2): own terminal T 1,
 * the strategies after the log-in (break on every character), A D X loaded 1 2 3. Typed ABC and
 * RETURN: one character a call, echoed, skip return, A the character (even parity) in bits 15
 * to 8, D and X as loaded, T 100001B. */
static void test_in8andflag_310B_nd100(void) {
    static ConsoleIO script_console = { script_read, script_write, script_available,
                                        NULL, NULL, NULL, NULL, NULL };
    static const uint16_t want_a[4] = { 0040400u, 0041000u, 0141400u, 0106400u };
    ConsoleIO* before = mon_file_table_get_console();
    MonContext ctx; MonNd100 c;
    printf("== 310B In8AndFlag from an ND-100 program (MONQX) ==\n");
    mon_terminal_state_reset();
    script_text = "ABC\r";
    script_pos = 0;
    mon_file_table_set_console(&script_console);
    for (int k = 0; k < 4; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 1; c.d = 2; c.t = 1; c.x = 3;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
                  c.a == want_a[k] && c.d == 2 && c.x == 3 && c.t == 0100001u,
              "ND-100 310B: one character, skip return, A as SINTRAN gave, D X kept, T 100001B (MONQX)");
    }
    /* MONQZ: after 4B break strategy 1, ABC RETURN, ABCDEFGHIJK RETURN, a bare RETURN */
    {
        static const struct { uint16_t a, d, l, x, t; } want[4] = {
            { 0040502u, 0141615u, 0000016u, 0000003u, 0100004u },
            { 0040502u, 0141504u, 0142706u, 0043510u, 0000010u },
            { 0144712u, 0045615u, 0000016u, 0000003u, 0100004u },
            { 0106400u, 0000002u, 0000016u, 0000003u, 0100001u },
        };
        mon_terminal_state_reset();
        mon_set_break_strategy(1u, 1, NULL, 0u);   /* letters do not break, RETURN does */
        script_text = "ABC\rABCDEFGHIJK\r\r";
        script_pos = 0;
        for (int k = 0; k < 4; k++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 1; c.d = 2; c.t = 1; c.x = 3; c.l = 016;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
                      c.a == want[k].a && c.d == want[k].d && c.l == want[k].l && c.x == want[k].x &&
                      c.t == want[k].t,
                  "ND-100 310B after 4B strategy 1: bytes in A D L X, the rest kept, T as SINTRAN gave (MONQZ)");
        }
        /* MONQZ rerun (nd-lang measurement section 16): odd counts 3, 5 and 7 - the low half of
         * the last register written is 0, as for a count of 1; L and X past the bytes kept. */
        static const struct { uint16_t a, d, l, x, t; } odd[3] = {
            { 0040502u, 0106400u, 0000016u, 0000003u, 0100003u },
            { 0040502u, 0141504u, 0106400u, 0000003u, 0100005u },
            { 0040502u, 0141504u, 0142706u, 0106400u, 0100007u },
        };
        script_text = "AB\rABCD\rABCDEF\r";
        script_pos = 0;
        for (int k = 0; k < 3; k++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
            c.a = 1; c.d = 2; c.t = 1; c.x = 3; c.l = 016;
            memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
            check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
                      c.a == odd[k].a && c.d == odd[k].d && c.l == odd[k].l && c.x == odd[k].x &&
                      c.t == odd[k].t,
                  "ND-100 310B: odd count 3, 5, 7 - low half of the last register 0 (MONQZ rerun)");
        }
    }
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.t = 3; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && ctx.halt_requested,
          "ND-100 310B on device 3 stops by name (not measured)");
    c.skip = -1; c.t = 5; memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && !ctx.halt_requested && c.a == 0240u,
          "ND-100 310B on a number with no device (5): 240B (MONTN, 11B)");
    mon_terminal_state_reset();
    mon_file_table_set_console(before);
}

/* One 0B end of an ND-100 program, then a new program. */
static void m2bk_end_0b_next(void)
{
    MonContext e;
    memset(&e, 0, sizeof e);
    MonNd100 z;
    memset(&z, 0, sizeof z);
    z.skip = -1;
    e.mon_number = 0;
    mon_nd100_dispatch(&e, &z);
    mon_program_load(MON_CPU_ND100, "F7", 0);
}
/* 321B function 7 from an ND-100 program into m50_mem 03400: the result, and the three words. */
static int m2bk_fn7(uint16_t w[3])
{
    MonContext ctx;
    MonNd100 c;
    for (uint16_t k = 0; k < 010u; k++)
        m50_mem[03400 + k] = 07777;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 7;
    c.d = 027;
    c.x = 03400;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0321;
    const MonResult r = mon_nd100_dispatch(&ctx, &c);
    for (int k = 0; k < 3; k++)
        w[k] = m50_mem[03400 + k];
    return r == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested;
}

/* 321B function 7 after a user break or an error and the end after it: nd-lang probes M2WT, M2E0, M2CS, MOZP and
 * MOZS, command file M2BK on lane 2 (SYSTEM on terminal 1, 2026-12-22, BUGS M42):
 *   ESCAPE end, then a 0B end, then function 7: 0 5 (the break is kept by the 0B end);
 *   ESCAPE end, then a program that starts the reader with 317B: 0 5 (kept by the chain);
 *   ERROR 00 AT 5, then the chain: 030060B 2 5 (kept by the chain). */
static void test_321B_fn7_break_and_chain(void)
{
    uint16_t w[3];
    printf("== 321B function 7 after a break or an error, then a 0B end or a chain (M2BK) ==\n");
    mon_terminal_state_init();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    mon_last_error_user_break();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    m2bk_end_0b_next();
    check(m2bk_fn7(w) && w[0] == 0 && w[1] == 5 && w[2] == 07777,
          "M2BK 2: a user break, a 0B end, then function 7: 0 5");

    mon_terminal_state_init();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    mon_last_error_user_break();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    mon_last_error_program_chained();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    check(m2bk_fn7(w) && w[0] == 0 && w[1] == 5 && w[2] == 07777,
          "M2BK 3: a user break, then a chain: 0 5");

    mon_terminal_state_init();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    mon_last_error_runtime_error(030060u, 5u);
    mon_program_load(MON_CPU_ND100, "F7", 0);
    mon_last_error_program_chained();
    mon_program_load(MON_CPU_ND100, "F7", 0);
    check(m2bk_fn7(w) && w[0] == 030060u && w[1] == 2 && w[2] == 5,
          "M2BK 4: ERROR 00 AT 5, then a chain: 030060B 2 5");
    mon_terminal_state_init();
}

/* 321B functions 3 to 8 from an ND-500 program, a direct call with a descriptor: nd-lang probe M2G32 on lane 2
 * (SYSTEM, 2026-12-22, BUGS M42). Function 7, count 48, nothing set: the normal return, W1 0, 48 bytes of 0.
 * Function 6, count 64: W1 0, 48 bytes: 023447B then 0 (the cut at 48 of functions 1 and 2). Functions 3 and 4,
 * count 2, a word with bit 1 set: W1 312B, the area kept. Function 8: W1 174B (SINTRAN refuses it unless a word it
 * saves is 2, which is not read: it stops by name, as from the ND-100). */
static MonResult m2g32_call(MonContext *x, uint32_t fn, uint32_t count)
{
    init_ctx(x);
    for (uint32_t a = 0x500; a < 0x540; a += 4u)
        mock_write_word(NULL, a, 0x5A5A5A5Au);
    mock_write_word(NULL, 0x300, fn);
    mock_write_word(NULL, 0x304, 0u);
    mock_write_word(NULL, 0x400, count);
    mock_write_word(NULL, 0x404, 0x500u);
    x->set_i1 = mock_set_i1;
    last_i1 = 0777u;
    x->arg_count = 3;
    x->arg_addresses[0] = 0x300;
    x->arg_addresses[1] = 0x304;
    x->arg_addresses[2] = 0x400;
    x->mon_number = 0321;
    return mon_dispatch(x);
}
static void test_321B_nd500_functions_3_to_8(void)
{
    MonContext x;
    printf("== 321B functions 3 to 8 from an ND-500 program (M2G32) ==\n");
    mon_terminal_state_init();
    for (int k = 0; k < 2; k++)
    {
        int ok = m2g32_call(&x, 7u, 48u) == MON_SUCCESS && !x.halt_requested && last_i1 == 0u;
        for (uint32_t b = 0; b < 0x40u; b++)
            ok = ok && mock_read_byte(NULL, 0x500 + b) == (b < 48u ? 0u : 0x5Au);
        check(ok, "M2G32 1, 2: ND-500 321B function 7, count 48, nothing set: W1 0, 48 bytes of 0");
    }
    {
        int ok = m2g32_call(&x, 6u, 64u) == MON_SUCCESS && !x.halt_requested && last_i1 == 0u &&
                 mock_read_byte(NULL, 0x500) == 047u && mock_read_byte(NULL, 0x501) == 047u;
        for (uint32_t b = 2; b < 0x40u; b++)
            ok = ok && mock_read_byte(NULL, 0x500 + b) == (b < 48u ? 0u : 0x5Au);
        check(ok, "M2G32 3: ND-500 321B function 6, count 64: W1 0, 023447B then 0 to byte 48");
    }
    for (uint32_t fn = 3u; fn <= 4u; fn++)
    {
        int ok = m2g32_call(&x, fn, 2u) == MON_SUCCESS && !x.halt_requested && last_i1 == 0312u &&
                 mock_read_word(NULL, 0x500) == 0x5A5A5A5Au;
        check(ok, "M2G32 4, 5: ND-500 321B functions 3 and 4, bit 1 set: W1 312B, the area kept");
    }
    check(m2g32_call(&x, 8u, 48u) == MON_ERROR && x.halt_requested,
          "ND-500 321B function 8: stops by name (the state SINTRAN accepts it in is not read)");
    /* Function 5 with the words function 6 gave (M2G33 case 4): W1 0, the area kept, function 6 then reads the same. */
    {
        int ok = m2g32_call(&x, 6u, 64u) == MON_SUCCESS;
        uint8_t got[48];
        for (uint32_t b = 0; b < 48u; b++)
            got[b] = mock_read_byte(NULL, 0x500 + b);
        init_ctx(&x);
        for (uint32_t b = 0; b < 0x40u; b++)
            mock_write_byte(NULL, 0x500 + b, b < 48u ? got[b] : 0x5Au);
        mock_write_word(NULL, 0x300, 5u);
        mock_write_word(NULL, 0x304, 0u);
        mock_write_word(NULL, 0x400, 64u);
        mock_write_word(NULL, 0x404, 0x500u);
        x.set_i1 = mock_set_i1;
        last_i1 = 0777u;
        x.arg_count = 3;
        x.arg_addresses[0] = 0x300;
        x.arg_addresses[1] = 0x304;
        x.arg_addresses[2] = 0x400;
        x.mon_number = 0321;
        ok = ok && mon_dispatch(&x) == MON_SUCCESS && !x.halt_requested && last_i1 == 0u &&
             mock_read_byte(NULL, 0x500) == 047u && mock_read_byte(NULL, 0x501) == 047u &&
             mock_read_byte(NULL, 0x530) == 0x5Au;
        ok = ok && m2g32_call(&x, 6u, 64u) == MON_SUCCESS && mock_read_byte(NULL, 0x500) == 047u &&
             mock_read_byte(NULL, 0x502) == 0u;
        check(ok, "M2G33 4, 5: ND-500 321B function 5 with the words function 6 gave: W1 0, the "
                  "area kept, "
                  "the table the same");
    }
    /* Function 5 with other words: not measured from an ND-500 program, stops. */
    {
        init_ctx(&x);
        for (uint32_t a = 0x500; a < 0x540; a += 4u)
            mock_write_word(NULL, a, 0x01020304u);
        mock_write_word(NULL, 0x300, 5u);
        mock_write_word(NULL, 0x304, 0u);
        mock_write_word(NULL, 0x400, 64u);
        mock_write_word(NULL, 0x404, 0x500u);
        x.arg_count = 3;
        x.arg_addresses[0] = 0x300;
        x.arg_addresses[1] = 0x304;
        x.arg_addresses[2] = 0x400;
        x.mon_number = 0321;
        check(mon_dispatch(&x) == MON_ERROR && x.halt_requested,
              "ND-500 321B function 5 with other words: not measured, stops");
    }
    /* Function 7 after ERROR 00 AT 5 in the program before (M2G33 cases 1 and 2, after PMOZP): 030060B 2 5, then
     * zeros to byte 48; read again: 0 0 5 - the read clears the code but not the address. */
    {
        static const uint8_t want[2][6] = {{060u, 060u, 0u, 2u, 0u, 5u}, {0u, 0u, 0u, 0u, 0u, 5u}};
        mon_terminal_state_init();
        mon_last_error_runtime_error(030060u, 5u);
        for (int k = 0; k < 2; k++)
        {
            int ok = m2g32_call(&x, 7u, 48u) == MON_SUCCESS && !x.halt_requested && last_i1 == 0u;
            for (uint32_t b = 0; b < 0x40u; b++)
                ok = ok && mock_read_byte(NULL, 0x500 + b) == (b < 6u    ? want[k][b]
                                                               : b < 48u ? 0u
                                                                         : 0x5Au);
            check(ok, k == 0
                          ? "M2G33 1: ND-500 321B function 7 after ERROR 00 AT 5: 030060B 2 5"
                          : "M2G33 2: ND-500 321B function 7 read again: 0 0 5, the address kept");
        }
        mon_terminal_state_init();
    }
    check(m2g32_call(&x, 7u, 10u) == MON_ERROR && x.halt_requested,
          "ND-500 321B function 7, count 10: not measured, stops");
    mon_last_error_user_break();
    check(m2g32_call(&x, 7u, 48u) == MON_ERROR && x.halt_requested,
          "ND-500 321B function 7 with a last error set: not measured, stops");
    mon_terminal_state_init();
}

/* One ND-100 call through the generated calling form, the registers loaded as given. */
static MonResult m2_regs(MonContext *ctx, MonNd100 *c, uint16_t mon, uint16_t a, uint16_t d,
                         uint16_t t, uint16_t x)
{
    memset(c, 0, sizeof *c);
    c->read_word = m50_read;
    c->write_word = m50_write;
    c->skip = -1;
    c->a = a;
    c->d = d;
    c->t = t;
    c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* 242B OldUser from an ND-100 program: the skip with A 0, D T X kept (nd-lang probe MONUS, lane 2; the
 * registers COS-BAS-IN-E04 and UE-INSTALL-C load). */
static void test_nd100_242B(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 242B OldUser from an ND-100 program (MONUS) ==\n");
    check(m2_regs(&ctx, &c, 0242, 047, 021, 0224, 0254) == MON_SUCCESS && c.skip == 1 && c.a == 047 &&
              c.d == 021 && c.t == 0224 && c.x == 0254 && !ctx.halt_requested,
          "MONUS: ND-100 242B: skip, A D T X kept (A as loaded: lane 2, boot 33)");
}

/* 230B GetEscLocalChars: P+1 with A 33B (local 0, ESCAPE 33B), T as it was, for T 1, 0, 200B (probe ELOCA) and
 * 60000B (probe M2EU, lane 2, 2026-12-22: the T BACKUP-SYS-I05 and BACKUP-H06 pass). */
static void test_nd100_230B(void)
{
    static const uint16_t ts[] = {1, 0, 0200, 060000};
    MonContext ctx;
    MonNd100 c;
    printf("== 230B GetEscLocalChars from an ND-100 program (ELOCA, M2EU) ==\n");
    mon_terminal_state_reset();
    for (size_t k = 0; k < sizeof ts / sizeof ts[0]; k++)
    {
        (void)m2_regs(&ctx, &c, 0230, 012345, 1, ts[k], 3);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 033 && c.t == ts[k] && c.d == 1,
              "ELOCA/M2EU: ND-100 230B: P+1, A 33B, D T kept");
    }
}

/* 332B TerminalLineInfo, T 1: functions 1, 2, 0 the skip with A 0; 3 at P+1 with 201B (probe TLINA). */
static void test_nd100_332B(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 332B TerminalLineInfo from an ND-100 program (TLINA) ==\n");
    static const uint16_t fn[] = {1, 2, 0, 2};
    for (size_t k = 0; k < sizeof fn / sizeof fn[0]; k++)
    {
        (void)m2_regs(&ctx, &c, 0332, fn[k], 0, 1, 0130776);
        check(!ctx.halt_requested && c.skip == 1 && c.a == 0 && c.t == 1 && c.x == 0130776,
              "TLINA: ND-100 332B functions 1, 2, 0: skip, A 0, T X kept");
    }
    (void)m2_regs(&ctx, &c, 0332, 3, 0, 1, 0);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0201 && c.t == 1,
          "TLINA: ND-100 332B function 3: P+1, 201B");
    (void)m2_regs(&ctx, &c, 0332, 1, 0, 1, 0); /* leave continue on, as the probe did, then off */
    (void)m2_regs(&ctx, &c, 0332, 0, 0, 1, 0);
    /* The own terminal by its logical device number answers as T 1: nd-lang probe M2TL (lane 2, SYSTEM on the telnet
     * terminal 39, logical device 47B, 2026-12-23): functions 1, 2, 0, 2 with T 47B the skip with A 0 and T kept;
     * SNA-3270-SW-C032 passes its own number (A 1, T 53B on terminal 43 in round 53). Another terminal (44B) gave
     * P+1 with 5B there; only that one case is measured, so it still stops by name. */
    {
        const uint32_t term_before = mon_session()->terminal_no;
        mon_session()->terminal_no = 047;
        for (size_t k = 0; k < sizeof fn / sizeof fn[0]; k++)
        {
            (void)m2_regs(&ctx, &c, 0332, fn[k], 0, 047, 0130776);
            check(!ctx.halt_requested && c.skip == 1 && c.a == 0 && c.t == 047 && c.x == 0130776,
                  "M2TL: ND-100 332B functions 1, 2, 0 with T 47B on terminal 47B: skip, A 0, T X "
                  "kept");
        }
        (void)m2_regs(&ctx, &c, 0332, 2, 0, 044, 0);
        check(ctx.halt_requested,
              "M2TL: ND-100 332B with T another terminal (44B): still stops by name");
        mon_session()->terminal_no = term_before;
    }
}

/* 277B DisableLocal: the skip with A 0, twice in a row too (probe LOCFA). */
static void test_nd100_277B(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 277B DisableLocal from an ND-100 program (LOCFA) ==\n");
    for (int k = 0; k < 2; k++)
    {
        (void)m2_regs(&ctx, &c, 0277, 0, 0, 1, 04235);
        check(!ctx.halt_requested && c.skip == 1 && c.a == 0 && c.t == 1 && c.x == 04235,
              "LOCFA: ND-100 277B: skip, A 0, T X kept");
    }
}

/* 260B UserControl: P+1 with 240B, T as it was: A 0 and 156B (USCNA, USCNB, USCNC) and A 100B with D 27B (probe
 * M2EU, lane 2, 2026-12-22: what UE-RUN-C03 and UE-RUN-NO-B02 load). */
static void test_nd100_260B(void)
{
    static const uint16_t as[] = {0, 0156, 0100};
    MonContext ctx;
    MonNd100 c;
    printf("== 260B UserControl from an ND-100 program (USCNA, M2EU) ==\n");
    for (size_t k = 0; k < sizeof as / sizeof as[0]; k++)
    {
        (void)m2_regs(&ctx, &c, 0260, as[k], 027, 1, 04154);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0240 && c.t == 1 && c.d == 027,
              "USCNA/M2EU: ND-100 260B: P+1, A 240B, D T kept");
    }
}

/* 257B OpenFileInfo, the cases the programs hit: a name of no file 056B (TELNET-CLIEN-D01, FTP-CLIEN-D01), a file
 * that is there and not open 255B (WP-MAIN-N09, UE-PSERVER-C03, ...): nd-lang probe MONQA, lane 2. */
static void test_nd100_257B(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 257B OpenFileInfo from an ND-100 program (MONQA) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    m50_text(03200, "M257T-A'");
    m50_text(03240, "DATA'");
    m50_text(03300, "M257T-A'");
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.x = 03300;
    c.t = 03340;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0221;
    const MonResult made = mon_nd100_dispatch(&ctx, &c);
    m50_text(03250, "ZZNOSUCHQ'");
    (void)m2_regs(&ctx, &c, 0257, 03240, 044, 0112, 03250);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 056 && c.t == 0112 && c.d == 044,
          "MONQA: ND-100 257B no such file: 056B at P+1, T and D kept (M2QAD 05, D stored alone)");
    (void)m2_regs(&ctx, &c, 0257, 03240, 044, 0112, 03200);
    check(made == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0255 && c.t == 0112,
          "MONQA: ND-100 257B a file that is there, not open: 255B at P+1");
}

/* nd-lang probe M2OT (lane 2, SYSTEM on the telnet terminal 39, logical device 47B, 2026-12-22): a program that
 * names its own terminal by its device number, as IR-MAIN-SW-G03 (310B) and LED-NEW (313B) do in sintranx with
 * 44B. 313B T 47B with nothing typed: the skip with A 0 and X 0, as T 1. 310B T 47B, A 1 D 2 X 3, then A typed:
 * the skip with A 040400B and T 100001B, as T 1 (MONQX). */
static void test_own_terminal_number_310B_313B(void)
{
    static ConsoleIO script_console = {
        script_read, script_write, script_available, NULL, NULL, NULL, NULL, NULL};
    ConsoleIO *before = mon_file_table_get_console();
    const uint32_t term_before = mon_session()->terminal_no;
    MonContext ctx;
    MonNd100 c;
    printf("== 310B and 313B with T the own terminal by number (M2OT) ==\n");
    mon_terminal_state_reset();
    mon_session()->terminal_no = 047;
    mon_clear_console_queue();
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 012345;
    c.t = 047;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0313;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
              c.a == 0 && c.x == 0,
          "M2OT: ND-100 313B T 47B on terminal 47B, nothing typed: skip, A 0, X 0");
    script_text = "A";
    script_pos = 0;
    mon_file_table_set_console(&script_console);
    memset(&c, 0, sizeof c);
    c.read_word = m50_read;
    c.write_word = m50_write;
    c.skip = -1;
    c.a = 1;
    c.d = 2;
    c.t = 047;
    c.x = 3;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
              c.a == 0040400u && c.d == 2 && c.x == 3 && c.t == 0100001u,
          "M2OT: ND-100 310B T 47B on terminal 47B, A typed: skip, A 040400B, D X kept, T 100001B");
    mon_session()->terminal_no = term_before;
    mon_terminal_state_reset();
    mon_file_table_set_console(before);
}

/* BUGS.md M35, measured on lane 2 (nd-lang probes G001B, G001C, G503K, after 4B break
 * strategy 1): a 1B that started with nothing typed does not return on E, F or G and returns
 * E when RETURN is typed; a 1B that starts with a byte already typed returns it at once; with
 * break strategy 0 every character breaks, so the waiting 1B returns at once. Each byte read
 * is echoed as the terminal's echo table says (all, before any 3B). Before the fix 1B returned
 * E as soon as it was typed and echoed nothing. */
static void test_inbyte_1B_waits_for_break_M35(void) {
    MonContext ctx;
    printf("== M35: 1B after an empty wait returns at a break character, and echoes ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_terminal_state_reset();
    mon_clear_console_queue();
    mon_queue_console_input("");                 /* the queued console, nothing typed */
    mon_set_break_strategy(1u, 1, NULL, 0u);
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "nothing typed: 1B waits");
    mon_queue_console_input("E");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1,
          "the same 1B again with E typed: still waits (G001B B4)");
    check(mon_get_console_output_len() == 1u && mon_get_console_output()[0] == 'E',
          "E echoed when it came in, while the 1B waits (BUGS.md M36)");
    mon_queue_console_input("FG");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1,
          "E F G typed, none breaks: still waits (G001C C2 to C4)");
    check(mon_get_console_input_remaining() == 3u, "nothing was taken while it waited");
    check(mon_get_console_output_len() == 3u && memcmp(mon_get_console_output(), "EFG", 3) == 0,
          "F and G echoed as they came in (BUGS.md M36)");
    mon_queue_console_input("\r");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 && !ctx.error_flag &&
              mock_read_word(NULL, 0x314) == 'E',
          "RETURN typed: the 1B returns E (G503K K3)");
    check(mon_get_console_output_len() == 4u && memcmp(mon_get_console_output(), "EFG\r", 4) == 0,
          "RETURN echoed when it came in; reading E echoes nothing more (BUGS.md M36)");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 &&
              mock_read_word(NULL, 0x314) == 'F',
          "a new 1B with F already typed returns it at once (G001B B2)");
    mon_clear_console_queue();
    mon_queue_console_input("");
    mon_set_break_strategy(1u, 0, NULL, 0u);
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "BRK0, nothing typed: waits");
    mon_queue_console_input("E");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 &&
              mock_read_word(NULL, 0x314) == 'E',
          "BRK0: E breaks, the waiting 1B returns it (G001B B8)");
    /* BASIC waiting in 1B (strategy 1, after an empty wait) and a line of 72 characters and RETURN typed at once:
     * lane 2 gave every byte, the 72nd and the RETURN too, the next line straight after (lane B, BASIC JANUARY 85,
     * WSL ~/laneB-keep/qbas72b, 2026-12-22). On sintranx the 72 bytes filled the buffer, the RETURN was thrown away
     * and the 1B waited for ever (application lane, ~/app-ue/logs-bas72-72). */
    mon_clear_console_queue();
    mon_queue_console_input("");
    mon_set_break_strategy(1u, 1, NULL, 0u);
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "BAS72: nothing typed, 1B waits");
    {
        char line[80];
        memset(line, 'X', 72);
        line[72] = '\r';
        line[73] = '\0';
        mon_queue_console_input(line);
        int got = 0, waits = 0, last = -1;
        for (int k = 0; k < 200 && got < 73; k++) {
            if (call_inbt_empty(&ctx) != MON_SUCCESS) break;
            if (ctx.wait_requested) { if (++waits > 3) break; continue; }
            last = (int)(mock_read_word(NULL, 0x314) & 0x7Fu);
            got++;
        }
        check(got == 73 && last == '\r', "BAS72: the waiting 1B gives all 72 characters and the RETURN (lane 2)");
    }
    /* The buffer nearly full (BUGS.md M35, nd-lang probe M35G, lane 2 2026-12-23): after 4B strategy 1 and an
     * empty wait, ten letters at a time and no break character; the 1B returned A when the sixth ten were typed.
     * The driver restarts the waiting program when fewer than 20B places are free (MP-P2-TERM-DRIV 055066B,
     * CFREE < 20B): 72 places, so at the 57th byte waiting. 56 waiting: it waits on. */
    mon_clear_console_queue();
    mon_queue_console_input("");
    mon_set_break_strategy(1u, 1, NULL, 0u);
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "CFREE: nothing typed, 1B waits");
    {
        char line[80];
        memset(line, 'A', 56);
        line[56] = '\0';
        mon_queue_console_input(line);
        check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 1,
              "CFREE: 56 bytes waiting (16 places free), no break: the 1B waits on");
        mon_queue_console_input("A");
        check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 && !ctx.error_flag &&
                  mock_read_word(NULL, 0x314) == 'A',
              "CFREE: the 57th byte leaves 15 places free: the 1B returns A (M35G)");
    }
    mon_console_read_wait_clear();
    mon_terminal_state_reset();
    mon_clear_console_queue();
}

/* 310B from an ND-100 program on a console whose bytes come one at a time (nd100x's terminal
 * card, at line speed): after 4B strategy 1, with A B typed the call waits, not committed, and
 * nothing is taken; with C RETURN after them it reads the four bytes as SINTRAN gave them for
 * ABC RETURN (MONQZ: A D = A B C RETURN, T 100004B), each echoed. Before the fix it read A and
 * B and stopped by name ("the input ended after 2 bytes"), which ended COB-GEN-C00 in the
 * nd100x shell at its first prompt. */
static void test_in8andflag_310B_waits_for_line(void) {
    MonContext ctx; MonNd100 c;
    printf("== 310B waits until 8 bytes or a break are typed ==\n");
    mon_terminal_state_reset();
    mon_clear_console_queue();
    mon_queue_console_input("AB");
    mon_set_break_strategy(1u, 1, NULL, 0u);
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 1; c.d = 2; c.t = 1; c.x = 3;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.halt_requested && ctx.wait_requested == 1,
          "A B typed: 310B waits, no stop");
    check(mon_get_console_input_remaining() == 2u, "A and B are still waiting");
    mon_queue_console_input("C\r");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 1; c.d = 2; c.t = 1; c.x = 3; c.l = 016;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && c.skip == 1 && !ctx.halt_requested &&
              c.a == 0040502u && c.d == 0141615u && c.t == 0100004u,
          "A B C RETURN: one call, A D T as SINTRAN gave (MONQZ)");
    check(mon_get_console_output_len() == 4u && memcmp(mon_get_console_output(), "ABC\r", 4) == 0,
          "each byte echoed");
    /* A typed byte with its parity bit (R as nd100x's terminal card gives it, 322B) is echoed
     * as SINTRAN's output path sends it: bit 7 not shown. Before, 0xD2 went to the host. */
    mon_clear_console_queue();
    mon_queue_console_input("\xD2\r");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 1; c.d = 2; c.t = 1; c.x = 3;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    (void)mon_nd100_dispatch(&ctx, &c);
    check(mon_get_console_output_len() >= 1u && mon_get_console_output()[0] == 'R',
          "322B echoed as R (bit 7 is the parity bit)");
    mon_terminal_state_reset();
    mon_clear_console_queue();
}


/* The session record (mon_session.h): the open files and the user belong to one session. A file
 * opened in the console session is not open in a second session, and is open again when the
 * console session is served again. */
static void test_session_holds_files_and_user(void) {
    printf("Test: open files and the user are per session\n");
    make_file("SESSTEST.DATA", 10);
    int fno = mon_file_open("SESSTEST", "DATA", 1);
    check(fno >= 0, "the file opens in the console session");
    static MonSession other;
    mon_session_init(&other);
    MonSession* before = mon_session_serve(&other);
    check(fno < 0 || !mon_file_table_get(fno) || !mon_file_table_get(fno)->in_use,
          "the file is not open in the other session");
    check(strcmp(mon_config_get_current_user(), "GUEST") == 0,
          "the other session has nobody logged in (GUEST)");
    (void)mon_session_serve(before);
    check(fno >= 0 && mon_file_table_get(fno) && mon_file_table_get(fno)->in_use,
          "the file is open again in the console session");
    check(strcmp(mon_config_get_current_user(), "TESTUSER") == 0, "the console user is back");
    if (fno >= 0) (void)mon_file_close(fno);
}

/* 50B with a file number 2-77B from an ND-500 program (nd-lang probes G50F and G50G on lane 2,
 * SINTRAN III VSX/500 L, 2026-12-02): a file that is there opens and the number given comes
 * back (5, 12B); later calls on that number reach the file (FORTRAN-500-K02's unit 12B: 45B,
 * 62B, 76B, 117B, 120B, 73B, 43B in the lane-2 MON log); a name that is not there gives 56B. */
static void test_open_with_nd500_number(void) {
    printf("Test: 50B with a file number 2-77B given by an ND-500 program\n");
    make_file("G50GA.DATA", 10);
    int fno = mon_file_open_ex("G50GA", "DATA", 1, 10);
    check(fno == 10, "G50GA opened with 12B: 12B back (G50G case 1)");
    check(mon_file_table_get(10) && mon_file_table_get(10)->in_use, "12B names the open file");
    check(is_mass_storage_file(10) && !is_character_device(10), "12B is a file, not a device");
    check(mon_file_number_resolve(10) >= FILE_NUMBER_MIN, "12B stands for a file number 100B-177B");
    check(mon_file_open_ex("G50GA", "DATA", 1, 10) == -54, "12B again while open: in use (inference)");
    check(mon_file_close(10) == 0, "close 12B");
    check(!is_mass_storage_file(10) && is_character_device(10), "after the close 12B is a device again");
    check(mon_file_open_ex("G50NOSUCH", "DATA", 10, 10) == -46,
          "a name that is not there with 12B: no such file, 56B (G50F case 1)");
    fno = mon_file_open_ex("G50GA", "DATA", 1, 5);
    check(fno == 5, "G50GA opened with 5: 5 back (G50G case 4)");
    if (fno == 5) (void)mon_file_close(5);
}
/* 30B from an ND-100 program on terminal 1 (nd-lang probes MONRB and MR30, lane 2): A 023337B, the RT
 * description of BAK01 (L07 SYMBOL-2-LIST), and D T X as loaded (MR30 stores each register alone after the call,
 * 2026-12-23, WSL ~/laneB-keep/qmr70; MONRB showed 0s for the same call, cause not found). */
static void test_getownrtaddress_30B_nd100(void) {
    printf("Test: 30B from an ND-100 program gives BAK01 023337B\n");
    MonContext ctx;
    MonNd100 c;
    memset(&c, 0, sizeof c);
    c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 0; c.d = 01111; c.t = 02222; c.x = 03333;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 030;
    MonResult r = mon_nd100_dispatch(&ctx, &c);
    check(r == MON_SUCCESS && !ctx.halt_requested, "the call is carried out");
    check(c.a == 023337u, "A is 023337B");
    check(c.d == 01111 && c.t == 02222 && c.x == 03333, "D T X as loaded (MR30)");
    check(c.skip == 0, "back at P+1");
}

/* 30B from an ND-500 program on terminal 1 (nd-lang probe G30R, lane 2): normal return,
 * RTDescrAddress 023337B. */
static void test_getownrtaddress_30B_nd500(void) {
    printf("Test: 30B from an ND-500 program gives BAK01 023337B\n");
    MonContext ctx;
    init_ctx(&ctx);
    memset(mock_mem, 0, sizeof(mock_mem));
    ctx.set_i1 = mock_set_i1;
    last_i1 = 0xF8000072u;
    mock_write_word(NULL, 0x300, 0x5555u);
    ctx.arg_count = 1;
    ctx.arg_addresses[0] = 0x300;
    ctx.mon_number = 030;
    MonResult r = mon_dispatch(&ctx);
    check(r == MON_SUCCESS && ctx.error_flag == 0 && !ctx.halt_requested, "normal return");
    check(mock_read_word(NULL, 0x300) == 023337u, "RTDescrAddress is 023337B");
    check(mock_read_word(NULL, 0xF8001000u & 0xFFFFu) == 0, "no RT description is written into the program's memory");
}

/* 27B copies a word only from state the core keeps: with the register block marked saved,
 * words 8..15 are the block (RDSC copies 8 words from RTDLG with MOVEW, 037512B..037525B); with
 * it not saved (the shells never take a program off the CPU) they are left as they were. */
static void test_getrtdescr_27B_copies_kept_words(void) {
    printf("Test: 27B copies the words the core keeps, leaves the others\n");
    MonContext ctx;
    MonNd100 c;
    MonRtDescription* rt = mon_session_rt(mon_session());
    check(rt != NULL && !rt->registers.saved, "BAK01 kept, its register block not saved");
    if (!rt) return;
    rt->registers.saved = true;
    for (unsigned i = 0; i < MON_RT_REGISTER_WORDS; i++) rt->registers.w[i] = (uint16_t)(0100u + i);
    (void)nd100_rtdsc(&ctx, &c, 0);
    int ok = 1;
    for (unsigned i = 0; i < 8u; i++) ok &= m50_mem[0400 + 8 + i] == 0100u + i;
    check(ok && m50_mem[0400 + 7] == 052525u && m50_mem[0400 + 16] == 052525u,
          "register block saved: words 8..15 copied from it; 7 and 16 still left");
    rt->registers.saved = false;
    memset(rt->registers.w, 0, sizeof rt->registers.w);
    (void)nd100_rtdsc(&ctx, &c, 0);
    check(m50_mem[0400 + 8] == 052525u && m50_mem[0400 + 15] == 052525u,
          "register block not saved: words 8..15 left as they were");
}

/* P14 (nd-lang BUGS.md): a terminal has no end of file. When the line is lost SINTRAN III sets
 * FLAGB bit 5LSTA ("line dead", MP-P2-TERM-DRIV 063503B and the others), and every read gives
 * 316B "terminal line is not connected": TTGET tests the bit before the empty-buffer test
 * (13-MRES-SINI 110606B..110614B, DERROR := TER02), CHERR before any transfer
 * (RP-P2-MONCALLS 112314B..112316B), and an ND-500 program's terminal call ends with 316
 * (MP-P2-N500 141126B..141136B). ndmonlib: host input closed is the hang-up. */
static bool gone_flag;
static bool gone_line_gone(void* c) { (void)c; return gone_flag; }
static int gone_read(void* c) { (void)c; return 'A'; }
static bool gone_available(void* c) { (void)c; return true; }
static void gone_write(void* c, int ch) { (void)c; (void)ch; }

static void test_line_gone_gives_316B(void) {
    MonContext ctx; MonNd100 c;
    ConsoleIO* before = mon_file_table_get_console();
    printf("== P14: a lost terminal line gives 316B on every read ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));

    /* The queued console hung up with nothing typed: 1B gives 316B, not a wait. */
    mon_terminal_state_reset();
    mon_clear_console_queue();
    mon_queue_console_input("");
    mon_queue_console_hang_up();
    check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316 && ctx.wait_requested == 0,
          "1B after the hang-up: 316B, no wait (TTGET 5LSTA)");
    check(mock_read_word(NULL, 0x314) == 0xFFFFFFF9u, "1B after the hang-up leaves the value alone");
    /* No Wait on: still 316B, not 3 (the line test comes first). */
    check(call_nowait(&ctx, 199u, 1u) == MON_SUCCESS, "307B No Wait on");
    check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316,
          "1B with No Wait on after the hang-up: 316B, not 3 (5LSTA before No Wait)");
    check(call_nowait(&ctx, 199u, 0u) == MON_SUCCESS, "307B No Wait off");
    /* 503B and 310B, 21B, 50B X 0: the same. */
    check(call_503B(&ctx, 1u, 1, 0) == MON_ERROR && ctx.error_code == 0316 && ctx.wait_requested == 0,
          "503B after the hang-up: 316B (CHERR)");
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 1; c.d = 2; c.t = 1; c.x = 3;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0310;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR && c.skip == 0 && c.a == 0316 && !ctx.halt_requested,
          "ND-100 310B after the hang-up: 316B in A at P+1, no stop");
    check(nd100_open(&ctx, &c, NULL, "DATA'", 1) == MON_ERROR && c.skip == 0 && c.a == 0316 &&
              ctx.wait_requested == 0 && !ctx.halt_requested,
          "ND-100 50B X 0 after the hang-up: 316B in A at P+1, no wait");
    /* Bytes typed before the hang-up are not read: TTGET tests 5LSTA before the buffer. */
    mon_clear_console_queue();
    mon_queue_console_input("AB\r");
    mon_queue_console_hang_up();
    check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316,
          "1B with bytes typed before the hang-up: 316B");
    /* A new console is a new line: the bit goes. */
    mon_clear_console_queue();
    mon_queue_console_input("Q");
    check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.error_flag == 0 && ctx.wait_requested == 0,
          "after mon_clear_console_queue the line is up again: 1B reads");

    /* A host console reports the hang-up through line_gone. */
    {
        static ConsoleIO gone_console = { gone_read, gone_write, gone_available,
                                          NULL, NULL, NULL, NULL, NULL };
        gone_console.line_gone = gone_line_gone;
        mon_terminal_state_reset();
        gone_flag = false;
        mon_file_table_set_console(&gone_console);
        check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "line up: 1B reads A");
        gone_flag = true;
        check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316,
              "the console says the line is gone: 1B gives 316B though a byte is there");
        init_ctx(&ctx);
        mock_write_word(NULL, 0x300, 1u);
        mock_write_word(NULL, 0x304, 8u);
        mock_write_word(NULL, 0x308, 0x1000u);
        mock_write_word(NULL, 0x1000, 8u);
        mock_write_word(NULL, 0x1004, 0x2000u);
        ctx.arg_count = 3;
        ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304; ctx.arg_addresses[2] = 0x1000;
        ctx.mon_number = 021;
        check(mon_dispatch(&ctx) == MON_ERROR && ctx.error_code == 0316, "21B after the hang-up: 316B");
    }

    /* A console that has no line_gone: its read giving the end of its input is the hang-up. */
    {
        static ConsoleIO script_console = { script_read, script_write, gone_available,
                                            NULL, NULL, NULL, NULL, NULL };
        mon_terminal_state_reset();
        script_text = "X";
        script_pos = 0;
        mon_file_table_set_console(&script_console);
        check(call_inbt_empty(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "script: 1B reads X");
        check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316,
              "script at its end: 1B gives 316B, not 3");
        script_text = "Y";
        script_pos = 0;
        check(call_inbt_empty(&ctx) == MON_ERROR && ctx.error_code == 0316,
              "the line stays dead: a later byte is not read");
    }
    mon_file_table_set_console(before);
    mon_clear_console_queue();
    mon_terminal_state_reset();
}

/* Typed ahead, then 503B with break strategy 2: the line is read to RETURN. SINTRAN III's input
 * driver does the echo and break test on a byte when it comes in ONLY while DFLAG bit 5ECHO is
 * on (MP-P2-TERM-DRIV 055025B..055036B); it turns 5ECHO off at the first break (055100B) and the
 * bytes after it wait untested. TTGET turns 5ECHO on when a read finds the buffer empty
 * (13-MRES-SINI 110616B) and does TECHO and TBREAK at read time, with the reader's tables, on a
 * byte the driver did not test (110652B..110671B). The ND-500 503B sets its own break and echo
 * tables first and reads the bytes waiting through TTGET; 5ECHO is given to the driver only when
 * none wait (MP-P2-N500 141160B..141402B). nd500x test "MON 503B DVINST with queued HELP input"
 * read only H since M36, which tested each byte on arrival with the break-on-everything rule. */
static void test_typed_ahead_line_read_with_503B_tables(void) {
    MonContext ctx;
    printf("== typed ahead HELP RETURN LF, then 503B break strategy 2 ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_terminal_state_reset();
    mon_clear_console_queue();
    while (mon_read_command_buffer_char() != -1) { }   /* device 0: the command line is read */
    mon_queue_console_input("HELP\r\n");
    check(call_503B(&ctx, 0u, 2, 2) == MON_SUCCESS && ctx.error_flag == 0 && ctx.wait_requested == 0,
          "503B dev 0 break 2 echo 2 on typed-ahead HELP RETURN: normal return");
    check(mock_read_word(NULL, 0x308) == 5u, "503B read 5 bytes, HELP and RETURN (break at RETURN)");
    check(mock_read_byte(NULL, 0x400) == 'H' && mock_read_byte(NULL, 0x403) == 'P' &&
              mock_read_byte(NULL, 0x404) == '\r',
          "503B buffer holds HELP RETURN");
    mon_clear_console_queue();
    mon_terminal_state_reset();
}

/* 511B DVIO on the terminal sets the call's break and echo tables on the terminal, as 503B
 * does (NPL MP-P2-N500 141160B..141306B: both calls take 5BRST and 5ECHS from the message).
 * With echo strategy -1 the typed reply is not echoed: the output is the prompt only. nd500x
 * test "MON 511B DVIO prompt-then-read" echoed the reply after M36. */
static void test_dvio_511B_sets_terminal_tables(void) {
    MonContext ctx;
    printf("== 511B DVIO: prompt, then the reply with echo strategy -1 ==\n");
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_terminal_state_reset();
    mon_clear_console_queue();
    while (mon_read_command_buffer_char() != -1) { }   /* device 0: the command line is read */
    mon_queue_console_input("LOAD B\r");
    init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 0u);                 /* device 0 */
    mock_write_word(NULL, 0x304, 5u);                 /* bytes to write */
    memcpy(&mock_mem[0x500], "NDL: ", 5);             /* the prompt */
    mock_write_word(NULL, 0x310, 2u);                 /* break strategy 2 */
    mock_write_word(NULL, 0x314, 0xFFFFFFFFu);        /* echo strategy -1 */
    mock_write_word(NULL, 0x340, 100u);               /* MaxNo */
    mock_write_word(NULL, 0x344, 0xDEADBEEFu);        /* returned count */
    ctx.arg_count = 16;
    ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304;
    ctx.arg_addresses[2] = 0x500; ctx.arg_addresses[3] = 0x600;
    ctx.arg_addresses[4] = 0x310; ctx.arg_addresses[5] = 0x314;
    for (int i = 6; i <= 13; i++) ctx.arg_addresses[i] = 0x320u + (uint32_t)(i - 6) * 4u;
    ctx.arg_addresses[14] = 0x340; ctx.arg_addresses[15] = 0x344;
    ctx.mon_number = 0511u;
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.error_flag == 0 && ctx.wait_requested == 0,
          "511B prompt then read: normal return");
    check(mon_get_console_output_len() == 5u && memcmp(mon_get_console_output(), "NDL: ", 5) == 0,
          "511B echo strategy -1: the output is the prompt only, the reply is not echoed");
    check(memcmp(&mock_mem[0x600], "LOAD B\r", 7) == 0, "511B the reply is in the input buffer");
    mon_clear_console_queue();
    mon_terminal_state_reset();
}

/* A host whose program threads do the input waits (MonSession.reads_wait_outside): no read
 * waits for a key inside the call. The console counts reads made when it holds nothing, which
 * on a terminal would wait. */
static char  tw_keys[64];
static size_t tw_n, tw_pos;
static int   tw_empty_reads;
static int   tw_read(void* c) {
    (void)c;
    if (tw_pos < tw_n) return (int)(uint8_t)tw_keys[tw_pos++];
    tw_empty_reads++;
    return -1;
}
static bool  tw_avail(void* c) { (void)c; return tw_pos < tw_n; }
static int   tw_peek(void* c) { (void)c; return tw_pos < tw_n ? (int)(uint8_t)tw_keys[tw_pos] : -1; }
static bool  tw_typed(void* c) { (void)c; return true; }
static bool  tw_gone(void* c) { (void)c; return false; }
static size_t tw_waiting(void* c, uint8_t* out, size_t max) {
    (void)c;
    for (size_t i = 0; tw_pos + i < tw_n && i < max; i++) out[i] = (uint8_t)tw_keys[tw_pos + i];
    return tw_n - tw_pos;
}
static int   tw_wait(void* c) { (void)c; return 1; }
static int   tw_wait_new(void* c) { (void)c; return 0; }
static ConsoleIO tw_console = { .read_char = tw_read, .write_char = capture_char,
                                .char_available = tw_avail, .peek_char = tw_peek,
                                .peek_waiting = tw_waiting, .is_typed = tw_typed,
                                .line_gone = tw_gone, .wait_for_input = tw_wait,
                                .wait_for_new_input = tw_wait_new };
static void tw_type(const char* k) {
    const size_t n = strlen(k);
    memcpy(&tw_keys[tw_n], k, n);
    tw_n += n;
}
static void tw_start(void) {
    memset(mock_mem, 0, sizeof(mock_mem));
    mon_terminal_state_reset();
    mon_clear_console_queue();
    while (mon_read_command_buffer_char() != -1) { }
    tw_n = tw_pos = 0;
    tw_empty_reads = 0;
    out_len = 0;
    out_text[0] = '\0';
    mon_file_table_set_console(&tw_console);
    mon_session()->reads_wait_outside = true;
}
static MonResult call_511B_prompt(MonContext* ctx) {
    init_ctx(ctx);
    ctx->instruction_address = 0x01001000u;
    mock_write_word(NULL, 0x300, 1u);
    mock_write_word(NULL, 0x304, 5u);
    memcpy(&mock_mem[0x500], "NDL: ", 5);
    mock_write_word(NULL, 0x310, 2u);
    mock_write_word(NULL, 0x314, 0xFFFFFFFFu);
    mock_write_word(NULL, 0x340, 100u);
    ctx->arg_count = 16;
    ctx->arg_addresses[0] = 0x300; ctx->arg_addresses[1] = 0x304;
    ctx->arg_addresses[2] = 0x500; ctx->arg_addresses[3] = 0x600;
    ctx->arg_addresses[4] = 0x310; ctx->arg_addresses[5] = 0x314;
    for (int i = 6; i <= 13; i++) ctx->arg_addresses[i] = 0x320u + (uint32_t)(i - 6) * 4u;
    ctx->arg_addresses[14] = 0x340; ctx->arg_addresses[15] = 0x344;
    ctx->mon_number = 0511u;
    return mon_dispatch(ctx);
}
static void test_reads_wait_outside(void) {
    MonContext ctx;
    MonInputWait w;
    printf("== reads that wait outside the call (503B, 511B, two sessions) ==\n");
    ConsoleIO* before = mon_file_table_get_console();

    tw_start();
    tw_type("HE");
    check(call_503B(&ctx, 1u, 2, 2) == MON_SUCCESS && ctx.wait_requested == 1,
          "503B with part of a line: waits, not committed");
    check(tw_empty_reads == 0, "503B with part of a line: no console read that would wait");
    mon_console_wait_begin(&w);
    check(!w.ready && w.wait == tw_wait_new, "the wait is for a byte not seen yet");
    tw_type("LP\r");
    check(call_503B(&ctx, 1u, 2, 2) == MON_SUCCESS && ctx.wait_requested == 0 &&
              mock_read_word(NULL, 0x308) == 5u && mock_read_byte(NULL, 0x400) == 'H' &&
              mock_read_byte(NULL, 0x403) == 'P',
          "503B made again when the line is there: HELP RETURN");
    check(tw_empty_reads == 0, "503B: no console read that would wait, to the end");
    char outside[64];
    memcpy(outside, out_text, sizeof outside);
    tw_start();
    mon_session()->reads_wait_outside = false;
    tw_type("HELP\r");
    (void)call_503B(&ctx, 1u, 2, 2);
    check(strcmp(outside, out_text) == 0, "503B: the echo is the one of a line read in one go");

    tw_start();
    tw_type("L");
    check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "511B with part of a line: waits");
    tw_type("O");
    check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 1, "511B with more of it: waits");
    tw_type("\r");
    check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 &&
              memcmp(&mock_mem[0x600], "LO\r", 3) == 0, "511B with the line: LO RETURN");
    check(strcmp(out_text, "NDL: ") == 0 && tw_empty_reads == 0, "511B: the prompt once, no read that would wait");

    /* Nothing typed yet when 511B is made, then the line: the prompt is written once, as on
     * real SINTRAN (lane 2 boot 316, LINKER-B01 at terminal type 93: one field clear at
     * "NDL(ADV): ", then the echo of the typed line; BUGS.md M242). */
    for (int outside_wait = 1; outside_wait >= 0; outside_wait--) {
        tw_start();
        mon_session()->reads_wait_outside = (outside_wait != 0);
        check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 1,
              "511B with nothing typed: waits, not committed");
        check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 1,
              "511B made again with still nothing typed: waits");
        tw_type("LO\r");
        check(call_511B_prompt(&ctx) == MON_SUCCESS && ctx.wait_requested == 0 &&
                  memcmp(&mock_mem[0x600], "LO\r", 3) == 0, "511B after the wait: LO RETURN");
        check(strcmp(out_text, "NDL: ") == 0, "511B after a wait with nothing typed: the prompt once");
        check(!mon_session()->part_line_on, "511B read done: no call is marked as waiting");
    }

    /* Each session has its own waiting 1B: a read of another session does not end it. */
    tw_start();
    static MonSession other;
    mon_session_init(&other);
    mon_console_read_wait_mark(0x2000u);
    MonSession* served = mon_session_serve(&other);
    check(!mon_console_read_waited(0x2000u), "another session has no waiting read");
    mon_console_read_wait_clear();
    (void)mon_session_serve(served);
    check(mon_console_read_waited(0x2000u), "the session's own waiting read is still there");
    mon_console_read_wait_clear();

    mon_session()->reads_wait_outside = false;
    mon_file_table_set_console(before);
    mon_clear_console_queue();
    mon_terminal_state_reset();
}

/* ND-500 programs at a terminal that is not the console, 39 (47B), with the console at 1 and terminal
 * 48 (60B) that has ABC typed ahead: nd-lang probe GTNA, MONTN and GTNR on lane 2 (BUGS.md M55; the
 * typed ABC was at 47B and the program at the console). */
static size_t mt_abc(void* c, uint8_t* out, size_t max) {
    (void)c;
    for (size_t i = 0; i < 3u && i < max; i++) out[i] = (uint8_t)"ABC"[i];
    return 3u;
}
static size_t mt_none(void* c, uint8_t* out, size_t max) { (void)c; (void)out; (void)max; return 0u; }
static ConsoleIO mt_io = { .write_char = capture_char, .peek_waiting = mt_none };
static ConsoleIO mt_abc_io = { .write_char = capture_char, .peek_waiting = mt_abc };
/* Arguments at 0x300 + 8 * i; b 0: one word each, the second word holds the text's descriptor. */
static MonResult mt_call(MonContext* ctx, uint32_t no, uint32_t n, uint32_t dev, uint32_t v1) {
    init_ctx(ctx);
    ctx->session = mon_session();
    memset(mock_mem, 0, 0x800);
    ctx->set_i1 = mock_set_i1;
    ctx->set_error_code = mock_w1_313;
    ctx->mon_number = no;
    ctx->arg_count = n;
    for (uint32_t i = 0; i < n; i++) {
        ctx->arg_addresses[i] = 0x300u + 8u * i;
        mock_write_word(NULL, 0x300u + 8u * i, i == 0 ? dev : 0123456u);
    }
    mock_write_word(NULL, 0x308, v1);
    memcpy(&mock_mem[0x500], "TNTNTNTN", 8);
    return mon_dispatch(ctx);
}
/* 22B, 24B, 162B: the descriptor of the 8 bytes; 504B: the bytes as they are. */
static MonResult mt_text(MonContext* ctx, uint32_t no, uint32_t dev) {
    init_ctx(ctx);
    ctx->session = mon_session();
    memset(mock_mem, 0, 0x800);
    ctx->set_i1 = mock_set_i1;
    ctx->mon_number = no;
    ctx->arg_count = no == 0504u ? 3u : 2u;
    ctx->arg_addresses[0] = 0x300;
    ctx->arg_addresses[1] = 0x310;
    ctx->arg_addresses[2] = 0x500;
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x310, 8u);
    mock_write_word(NULL, 0x314, 0x500u);
    memcpy(&mock_mem[0x500], "TNTNTNTN", 8);
    out_len = 0;
    out_text[0] = '\0';
    return mon_dispatch(ctx);
}
static bool mt_err(const MonContext* c, MonResult r, int32_t code) {
    const bool ok = r == MON_ERROR && !c->halt_requested && c->error_code == code;
    if (!ok) printf("  got r %d error %o halt %s\n", (int)r, (unsigned)c->error_code,
                    c->halt_requested ? c->halt_reason : "-");
    return ok;
}
static bool mt_ok(const MonContext* c, MonResult r) {
    const bool ok = r == MON_SUCCESS && !c->halt_requested;
    if (!ok) printf("  got r %d error %o halt %s\n", (int)r, (unsigned)c->error_code,
                    c->halt_requested ? c->halt_reason : "-");
    return ok;
}
/* An ND-100 call with T and A loaded; D 7. */
static MonResult mt_100(MonContext* ctx, MonNd100* c, uint32_t no, uint16_t t, uint16_t a) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read;
    c->write_word = m50_write;
    c->skip = -1;
    c->t = t;
    c->a = a;
    c->d = 7;
    memset(ctx, 0, sizeof *ctx);
    ctx->session = mon_session();
    ctx->mon_number = no;
    out_len = 0;
    out_text[0] = '\0';
    return mon_nd100_dispatch(ctx, c);
}

/* An ND-100 call with the address of a list of three addresses in A: dev, v2, v3 (162B: the text XY, 2 bytes). */
static MonResult mt_list(MonContext* ctx, MonNd100* c, uint32_t no, uint16_t dev) {
    m50_mem[0100] = 0110;
    m50_mem[0101] = 0120;
    m50_mem[0102] = 0130;
    m50_mem[0110] = dev;
    m50_mem[0120] = no == 0162u ? (uint16_t)(('X' << 8) | 'Y') : 0u;
    m50_mem[0130] = no == 0162u ? 2u : 0u;
    return mt_100(ctx, c, no, 0, 0100);
}

/* nd-lang probe MONTW, at the console and at 47B, run by LANE2 and by SYSTEM. */
static void terminal_numbers_nd100(MonSession* s39, MonSession* s48) {
    static const uint16_t others[] = { 044u, 061u, 01040u };
    MonContext ctx;
    MonNd100 c;
    for (size_t i = 0; i < 3; i++) {
        (void)mt_list(&ctx, &c, 0162, others[i]);
        check(!ctx.halt_requested && c.skip != 1 && c.a == 0140005u && out_len == 0u,
              "ND-100 162B of another terminal: 140005B, nothing printed");
        for (uint16_t io = 1; io <= 2; io++) {
            (void)mt_100(&ctx, &c, 0263, others[i], io);
            check(!ctx.halt_requested && c.skip == 1 && c.t == 1 && c.a == 0 && c.d == (others[i] > 077u ? 01005u : 5u),
                  "ND-100 263B of another terminal, IOFlag 1 and 2");
        }
        (void)mt_100(&ctx, &c, 017, others[i], 7);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 025, "ND-100 17B of another terminal by LANE2: 25B");
    }
    (void)mt_list(&ctx, &c, 0162, 2);
    check(!ctx.halt_requested && c.a == 0140005u && out_len == 0u, "ND-100 162B of 2 away from the console: 140005B");
    (void)mt_list(&ctx, &c, 0162, 047);
    check(!ctx.halt_requested && c.a == 0 && strcmp(out_text, "XY") == 0, "ND-100 162B of the own number");
    for (uint16_t io = 1; io <= 2; io++) {
        (void)mt_100(&ctx, &c, 0263, 1, io);
        check(!ctx.halt_requested && c.skip == 1 && c.d == 5, "ND-100 263B of 1 at 47B, output part: 5B");
        (void)mt_100(&ctx, &c, 0263, 2, io);
        check(!ctx.halt_requested && c.skip == 1 && c.t == 1 && c.d == 045, "ND-100 263B of 2, output part: 45B");
        (void)mt_100(&ctx, &c, 0263, 011, io);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 263B of 11B, output part: 33B");
    }
    (void)mt_100(&ctx, &c, 0263, 2, 0);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 263B of 2, input part: 33B");
    (void)mt_100(&ctx, &c, 017, 2, 7);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 025, "ND-100 17B of 2 by LANE2: 25B");
    /* MONOV: 52B and 122B, A the address of the list of the parameters' addresses */
    m50_mem[0100] = 0110; m50_mem[0101] = 0120; m50_mem[0102] = 0130;
    m50_mem[0110] = 1; m50_mem[0120] = 1;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0 && s39->terminals[1].terminal_mode == 1, "ND-100 52B of 1, mode 1: A 0");
    m50_mem[0120] = 0;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.a == 0 && s39->terminals[1].terminal_mode == 0, "ND-100 52B of 1, mode 0: A 0");
    /* The carve of MTERM (NDInsight L-VSX-500 re/mon-analysis/52B-TerminalMode, 025-S3IRPIT 046535B):
     * mode bit 10B (FLAGB bit 5) is jumped over at 046645B, so 52B never writes it; a mode above 17B
     * gives 201B (046546B-046551B); a device 100B-177B gives 2 (046536B-046542B). A no skip each. */
    s39->terminals[1].terminal_mode = 010;
    m50_mem[0120] = 0;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.a == 0 && s39->terminals[1].terminal_mode == 010, "ND-100 52B mode 0: bit 10B kept (MTERM 046645B)");
    m50_mem[0120] = 017;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.a == 0 && s39->terminals[1].terminal_mode == 017, "ND-100 52B mode 17B: 1, 2, 4 set, 10B as it was");
    s39->terminals[1].terminal_mode = 0;
    m50_mem[0120] = 010;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.a == 0 && s39->terminals[1].terminal_mode == 0, "ND-100 52B mode 10B: 10B not set (MTERM)");
    m50_mem[0120] = 020;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0201 && s39->terminals[1].terminal_mode == 0, "ND-100 52B mode 20B: A 201B (MTERM 046546B)");
    m50_mem[0120] = 0177777;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0201, "ND-100 52B mode -1: A 201B (MTERM 046545B JAN)");
    m50_mem[0110] = 0100; m50_mem[0120] = 1;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 2 && s39->terminals[1].terminal_mode == 0, "ND-100 52B of device 100B: A 2 (MTERM 046540B)");
    m50_mem[0110] = 0177; m50_mem[0120] = 020;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(!ctx.halt_requested && c.a == 2, "ND-100 52B of device 177B, mode 20B: the device is looked at first, A 2");
    m50_mem[0110] = 1; m50_mem[0120] = 0;
    m50_mem[0110] = 060;
    (void)mt_100(&ctx, &c, 052, 0, 0100);
    check(ctx.halt_requested, "ND-100 52B of another terminal: stops by name");
    s48->logged_in = false;
    m50_mem[0120] = 1; m50_mem[0130] = 1;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 60B with nobody logged in: A 0");
    (void)mon_release_device(060, 1);
    s48->logged_in = true;
    m50_mem[0110] = 1;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 1 at 47B: A 177777B");
    /* 1 output, wait flag 0, from terminal 47B while a user holds the console: busy, the wait was not measured (M122O
     * reserved 1 output from the console itself, terminal 1, where it was the program's own terminal) */
    m50_mem[0130] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(ctx.halt_requested, "ND-100 122B of 1 output, wait flag 0, held by the console's user: stops by name");
    ctx.halt_requested = false;
    /* MONMC (lane 2, SYSTEM on terminal 1, 2026-12-11): 377B and 310B input part, wait flag 0, and 377B with
     * wait flag 1: P+1 with A 177777B, the calls BACKUP-SERV-I02 and PICDISP-07 make */
    m50_mem[0110] = 0377; m50_mem[0120] = 0; m50_mem[0130] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 377B input, wait flag 0: A 177777B (MONMG I, M122X)");
    /* MONMG L (lane 2, 2026-12-23): 123B of 377B input, which nobody holds, A 0 at P+1 */
    (void)mt_100(&ctx, &c, 0123, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 123B of 377B input, not reserved: A 0 (MONMG L)");
    m50_mem[0110] = 0310;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    /* 310B: A 0 (nd-lang probes M122X, M310A and MONMG, lane 2, 2026-12-23). MONMC's 177777B (2026-12-11) is void: MONMC
     * assembled with 2 MAC diagnostics (its label IOF is a MAC mnemonic); MONMG is MONMC with that label renamed. */
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 310B input, wait flag 0: A 0 (MONMG J, M122X)");
    (void)mon_release_device(0310, 0);
    /* M122W (lane 2, SYSTEM on terminal 1, 2026-12-23, MON lane low): every number 0 to 275B, input part, wait flag 0;
     * the numbers SINTRAN III reserved are the list's, every other one came back at once at P+1 with A 177777B. 276B
     * (190, held by a system RT program, GTNU) did not come back in either run, and stays a stop here. */
    {
        static const uint16_t none[] = {0, 4, 5, 6, 010, 016, 040, 0100, 0177, 0236, 0275};
        m50_mem[0120] = 0; m50_mem[0130] = 0;
        for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
            m50_mem[0110] = none[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
                  "ND-100 122B of a number SINTRAN III does not reserve, input, wait flag 0: A 177777B (M122W)");
        }
        /* M276A (lane 2, 2026-12-24): 276B input with wait flag 1 came back at P+1 with A 177777B; with wait flag 0
         * it did not come back, and ESCAPE ended the program (USER BREAK AT 15B, the call's return address). So the
         * call waits for the device, with no limit, until the run is stopped. */
        m50_mem[0110] = 0276;
        m50_mem[0130] = 1;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
              "ND-100 122B of 276B input, wait flag 1: A 177777B (M276A line A)");
        m50_mem[0130] = 0;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(ctx.halt_requested, "ND-100 122B of 276B input, wait flag 0, no run library to wait in: stops by name");
        ctx.halt_requested = false;
        for (int k = 0; k < 2; k++) {
            memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1; c.a = 0100; c.d = 7;
            memset(&ctx, 0, sizeof ctx); ctx.session = mon_session(); ctx.mon_number = 0122; ctx.waits_made = 1;
            ctx.wait_retry = k;
            MonResult r = mon_nd100_dispatch(&ctx, &c);
            check(r == MON_SUCCESS && !ctx.halt_requested && ctx.wait_requested && ctx.call_wait.timeout_ms == -1 &&
                      c.skip == -1,
                  "ND-100 122B of 276B input, wait flag 0: waits with no limit, and again when woken (M276A line B)");
        }
        /* M122O and M122P (lane 2, SYSTEM on terminal 1, 2026-12-24, MON lane low): every number 0 to 377B, OUTPUT
         * part, wait flag 0. Reserved (A 0 at P+1, given back with 123B): 1-3, 7, 17B, 44B-47B, 52B-77B, 200B-235B,
         * 276B, 277B; every other number A 177777B at once at P+1. 276B output was reserved, where 276B input waits. */
        {
            static const uint16_t res_o[] = {3, 7, 017, 044, 046, 052, 077, 0200, 0235, 0276, 0277};
            static const uint16_t none_o[] = {0, 4, 6, 010, 016, 020, 043, 050, 051, 0100, 0177, 0236, 0275, 0300,
                                              0362, 0371, 0372, 0377};
            m50_mem[0120] = 1; m50_mem[0130] = 0;
            for (size_t i = 0; i < sizeof res_o / sizeof res_o[0]; i++) {
                m50_mem[0110] = res_o[i];
                (void)mt_100(&ctx, &c, 0122, 0, 0100);
                check(!ctx.halt_requested && c.skip == 0 && c.a == 0,
                      "ND-100 122B of a number reserved, output, wait flag 0: A 0 (M122O)");
                (void)mon_release_device(res_o[i], 1);
                ctx.halt_requested = false;
            }
            for (size_t i = 0; i < sizeof none_o / sizeof none_o[0]; i++) {
                m50_mem[0110] = none_o[i];
                (void)mt_100(&ctx, &c, 0122, 0, 0100);
                check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
                      "ND-100 122B of a number not reserved, output, wait flag 0: A 177777B (M122O, M122P)");
                ctx.halt_requested = false;
            }
            m50_mem[0110] = 0400;
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(ctx.halt_requested, "ND-100 122B of 400B output, wait flag 0: not measured, stops by name");
            ctx.halt_requested = false;
            m50_mem[0120] = 0;
        }
        /* M122X (lane 2, 2026-12-23): 277B-361B reserved (the list's), 362B-377B A 177777B, among them 373B-376B
         * that the ND-500 list (MC28) has as reserved */
        static const uint16_t none2[] = {0362, 0372, 0373, 0376};
        for (size_t i = 0; i < sizeof none2 / sizeof none2[0]; i++) {
            m50_mem[0110] = none2[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
                  "ND-100 122B of 362B-376B input, wait flag 0: A 177777B (M122X)");
            ctx.halt_requested = false;
        }
        m50_mem[0110] = 0361;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 361B input, wait flag 0: A 0 (M122X)");
        (void)mon_release_device(0361, 0);
        ctx.halt_requested = false;
        /* M122Y (lane 2, 2026-12-23): 400B-777B; the ND-500 list (MC28) has 500B, 501B, 503B-507B, 517B, 521B, 527B, 532B-537B,
         * 544B-553B, 561B, 562B and 600B-602B as reserved, the ND-100 program got A 177777B for them */
        static const uint16_t none3[] = {0421, 0444, 0500, 0503, 0517, 0521, 0527, 0532, 0544, 0553, 0561, 0600, 0602, 0777};
        for (size_t i = 0; i < sizeof none3 / sizeof none3[0]; i++) {
            m50_mem[0110] = none3[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
                  "ND-100 122B of a number 400B-777B lane 2 does not reserve, input, wait flag 0: A 177777B (M122Y)");
            ctx.halt_requested = false;
        }
        static const uint16_t res3[] = {0400, 0420, 0440, 0450, 0470, 0515, 0516, 0520, 0526, 0530, 0540, 0543, 0700, 0701};
        for (size_t i = 0; i < sizeof res3 / sizeof res3[0]; i++) {
            m50_mem[0110] = res3[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0,
                  "ND-100 122B of a number 400B-777B lane 2 reserves, input, wait flag 0: A 0 (M122Y)");
            (void)mon_release_device(res3[i], 0);
            ctx.halt_requested = false;
        }
        /* M122Z (lane 2, 2026-12-23): 1000B-3377B */
        static const uint16_t none4[] = {01007, 01037, 01053, 01117, 01224, 01363, 01412, 01561, 02232, 03177, 03201, 03377};
        for (size_t i = 0; i < sizeof none4 / sizeof none4[0]; i++) {
            m50_mem[0110] = none4[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
                  "ND-100 122B of a number 1000B-3377B lane 2 does not reserve, input, wait flag 0: A 177777B (M122Z)");
            ctx.halt_requested = false;
        }
        static const uint16_t res4[] = {01000, 01006, 01040, 01052, 01116, 01223, 01400, 01411, 01730, 02120, 02226, 02231, 03200};
        for (size_t i = 0; i < sizeof res4 / sizeof res4[0]; i++) {
            m50_mem[0110] = res4[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0,
                  "ND-100 122B of a number 1000B-3377B lane 2 reserves, input, wait flag 0: A 0 (M122Z)");
            (void)mon_release_device(res4[i], 0);
            ctx.halt_requested = false;
        }
        static const uint16_t stop4[] = {03400, 03403, 03777, 04000};
        for (size_t i = 0; i < sizeof stop4 / sizeof stop4[0]; i++) {
            m50_mem[0110] = stop4[i];
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(ctx.halt_requested, "ND-100 122B of 3400B and up, input, wait flag 0: not measured, stops by name");
            ctx.halt_requested = false;
        }
        m50_mem[0110] = 4; m50_mem[0120] = 1;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u,
              "ND-100 122B of 4 output, wait flag 0: A 177777B (M122O; it stopped by name before)");
        ctx.halt_requested = false;
        m50_mem[0120] = 0;
    }
    /* MPEA (lane 2, SYSTEM on terminal 1, 2026-12-14; nd-lang docs/measurements/mon37-lane2-2026-12-14.md): 1363B
     * input part, the device PICDISP-07/08/09 ask for, wait flag 1 and wait flag 0: P+1 with A 177777B both times,
     * back at once */
    m50_mem[0110] = 01363; m50_mem[0130] = 1;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 1363B input, wait flag 1: A 177777B (MPEA B)");
    m50_mem[0130] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 1363B input, wait flag 0: A 177777B (MPEA E)");
    /* MPEK (lane 2, SYSTEM on terminal 1, 2026-12-18; nd-lang docs/measurements/mon37-lane2-2026-12-14.md): 1365B
     * (PICDISP-08) and 1371B (PICDISP-09) input part, wait flag 1 and 0: P+1 with A 177777B each time, at once */
    static const uint16_t mpek_dev[2] = {01365, 01371};
    for (int i = 0; i < 2; i++) {
        for (uint16_t wf = 0; wf <= 1; wf++) {
            m50_mem[0110] = mpek_dev[i]; m50_mem[0130] = wf;
            (void)mt_100(&ctx, &c, 0122, 0, 0100);
            check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 1365B/1371B input: A 177777B (MPEK)");
        }
    }
    m50_mem[0130] = 0;
    /* 201B HDLCfunction from an ND-100 program (nd-lang probe MPEL, lane 2, SYSTEM on terminal 1, 2026-12-18;
     * docs/measurements/mon37-lane2-2026-12-14.md section 6): A the list Func, DevNo, Buffer, USize, MSize. Send (0)
     * and receive (1) on 1363B, 1365B and 1371B (not reserved: 122B gives 177777B for them) came back at once at
     * P+1 with A 177776B, USize as it was; function 7 on 1363B with A 177770B. Another device stops by name. */
    {
        static const uint16_t hd[3] = {01363, 01365, 01371};
        m50_mem[0100] = 0110; m50_mem[0101] = 0111; m50_mem[0102] = 0200; m50_mem[0103] = 0112;
        m50_mem[0104] = 0113;
        for (int i = 0; i < 3; i++) {
            for (uint16_t fn = 0; fn <= 1; fn++) {
                m50_mem[0110] = fn; m50_mem[0111] = hd[i]; m50_mem[0112] = fn ? 0 : 2; m50_mem[0113] = fn ? 0 : 040;
                (void)mt_100(&ctx, &c, 0201, 0, 0100);
                check(!ctx.halt_requested && c.skip == 0 && c.a == 0177776u && m50_mem[0112] == (fn ? 0 : 2),
                      "ND-100 201B send/receive on 1363B/1365B/1371B: P+1, A 177776B (MPEL A-F)");
            }
        }
        m50_mem[0110] = 7; m50_mem[0111] = 01363; m50_mem[0112] = 0; m50_mem[0113] = 0;
        (void)mt_100(&ctx, &c, 0201, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0177770u, "ND-100 201B function 7 on 1363B: A 177770B (MPEL G)");
        m50_mem[0110] = 0; m50_mem[0111] = 060;
        (void)mt_100(&ctx, &c, 0201, 0, 0100);
        check(ctx.halt_requested, "ND-100 201B on a device not measured: stops by name");
        m50_mem[0100] = 0110; m50_mem[0101] = 0120; m50_mem[0102] = 0130; /* the 122B list again */
    }
    m50_mem[0110] = 0310;
    m50_mem[0110] = 0377; m50_mem[0130] = 1;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 377B input, wait flag 1: A 177777B (MONMG K)");
    /* MONIR (lane 2, SYSTEM on terminal 1, 2026-12-14): 1223B input part, the call NOTIS-IR-SW-G makes, wait flag 1
     * and wait flag 0: P+1 with A 0 both times (reserved at once); output part with wait flag 1: A 177777B */
    m50_mem[0110] = 01223; m50_mem[0130] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 1223B input, wait flag 0: A 0 (MONIR C)");
    (void)mon_release_device(01223, 0);
    /* MRSV (lane 2, SYSTEM on terminal 1, 2026-12-22; nd-lang docs/measurements/moncall-122b-own-terminal-lane2-2026-12-22.md):
     * SERVER-ADM's call, 44B input part with wait flag 0 (its own terminal under sintranx), and 44B with wait flag 1: P+1
     * with A 0 at once; 123B gave the device back with A 0 each time. */
    for (uint16_t wf = 0; wf <= 1; wf++) {
        m50_mem[0110] = 044; m50_mem[0120] = 0; m50_mem[0130] = wf;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 44B input: A 0 (MRSV E, G)");
        (void)mon_release_device(044, 0);
    }
    /* MRSW (lane 2, SYSTEM on terminal 1, 2026-12-22; nd-lang docs/measurements/moncall-122b-own-terminal-lane2-2026-12-22.md):
     * SERVER-ADM's list holds the addresses (own terminal), 0, 0, so SINTRAN reads the part and wait flag from word 0
     * (113004B in that program). Device 135004B (its word 44B under sintranx) and device 0 (its word 1 on lane 2)
     * with part and wait flag 113004B: P+1 with A 177777B; SERVER-ADM then went on to "Server system   :". Device
     * 44B with the same part reserved something (A 0) but which part was not seen: that still stops by name. */
    m50_mem[0120] = 0113004u; m50_mem[0130] = 0113004u;
    m50_mem[0110] = 0135004u;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 135004B, part 113004B: A 177777B (MRSW B)");
    m50_mem[0110] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 0, part 113004B: A 177777B (MRSW A)");
    m50_mem[0110] = 044;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(ctx.halt_requested, "ND-100 122B of 44B, part 113004B: which part was reserved was not seen, stops by name");
    ctx.halt_requested = false;
    /* MRSX (lane 2, SYSTEM on terminal 1, 2026-12-23; nd-lang docs/measurements/moncall-122b-own-terminal-lane2-2026-12-22.md
     * section MRSX): SERVER-ADM's SECOND call. After the first gave 177777B it stores 1 in the list's part address, so
     * the part is word 1 (0, input) and the wait flag word 0 (113004B). Device 135004B and device 0: P+1 with A 177777B;
     * device 44B: P+1 with A 0, and 123B of 44B input after it A 0 (the input part was reserved). */
    m50_mem[0120] = 0; m50_mem[0130] = 0113004u;
    m50_mem[0110] = 0135004u;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 135004B, input, wait flag 113004B: A 177777B (MRSX A)");
    m50_mem[0110] = 0;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0177777u, "ND-100 122B of 0, input, wait flag 113004B: A 177777B (MRSX C)");
    m50_mem[0110] = 044;
    (void)mt_100(&ctx, &c, 0122, 0, 0100);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of 44B, input, wait flag 113004B: A 0 (MRSX E)");
    check(mon_release_device(044, 0) == 0, "ND-100 122B of 44B, input, wait flag 113004B: the input part is held (MRSX F)");
    ctx.halt_requested = false;
    m50_mem[0120] = 0; m50_mem[0130] = 0;
    (void)mon_session_serve(&mon_system()->console);
    /* MRSV A and C: the console's own device 1, input part, wait flag 1 and 0, at the console: A 0 both times. */
    for (uint16_t wf = 0; wf <= 1; wf++) {
        m50_mem[0110] = 1; m50_mem[0120] = 0; m50_mem[0130] = wf;
        (void)mt_100(&ctx, &c, 0122, 0, 0100);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 122B of the own terminal 1 at the console, input: A 0 (MRSV A, C)");
        (void)mon_release_device(1, 0);
    }
    m50_mem[0130] = 0;
    (void)mt_100(&ctx, &c, 0263, 1, 1);
    check(!ctx.halt_requested && c.skip == 1 && c.d == 045, "ND-100 263B of 1 at the console, output part: 45B");
    (void)mt_list(&ctx, &c, 0162, 047);
    check(!ctx.halt_requested && c.a == 0140005u, "ND-100 162B of 47B at the console: 140005B");
    (void)mon_session_serve(s39);

    (void)snprintf(s39->user, sizeof s39->user, "SYSTEM");
    (void)mt_100(&ctx, &c, 017, 060, 53);
    check(!ctx.halt_requested && c.skip == 1 && mon_get_terminal_type(060u) == 53, "ND-100 17B of a used terminal by SYSTEM");
    (void)mon_terminal_type_of_set(060u, 0);
    (void)mt_100(&ctx, &c, 017, 044, 7);
    check(!ctx.halt_requested && c.skip == 1, "ND-100 17B by SYSTEM of a terminal nobody uses: taken (GTPA)");
    (void)mt_100(&ctx, &c, 016, 044, 0);
    check(!ctx.halt_requested && c.a == 7, "ND-100 16B of it gives the type back");
    {
        static MonSession s36;
        mon_session_init(&s36);
        (void)mon_session_add(&s36, 044);
        check(mon_terminal_type_free(044u) == 7, "a session coming to the terminal keeps the type (TTF2, GTPD); GTPB 0 open, BUGS M125");
        mon_session_remove(&s36);
        (void)mon_session_serve(s39);
    }
    mon_device_records_reset();
    (void)mt_100(&ctx, &c, 017, 011, 7);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 17B of 11B by SYSTEM: 33B");
    (void)mt_100(&ctx, &c, 017, 2, 7);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 033, "ND-100 17B of 2 by SYSTEM: 33B");
    (void)mt_100(&ctx, &c, 017, 0100, 7);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 2, "ND-100 17B of 100B by SYSTEM: 2");
    s39->user[0] = '\0';
}

/* Output to another terminal: nd-lang probes GTOT (ND-500), MONOT (ND-100) and GTCL on lane 2, by LANE2 and by SYSTEM. */
static char ot_text[64];
static size_t ot_len;
static uint16_t ot_no;
static int ot_calls[2];
static void ot_put(int* calls, uint16_t no, const uint8_t* bytes, size_t n) {
    (*calls)++;
    ot_no = no;
    for (size_t i = 0; i < n && ot_len + 1u < sizeof ot_text; i++) ot_text[ot_len++] = (char)bytes[i];
    ot_text[ot_len] = '\0';
}
static void ot_system(void* host, uint16_t no, const uint8_t* bytes, size_t n) { ot_put(host, no, bytes, n); }
static bool ot_got(uint16_t no, const char* want) {
    const bool ok = ot_no == no && strcmp(ot_text, want) == 0 && ot_len == strlen(want) && out_len == 0u;
    if (!ok) printf("  terminal %o [%s], own [%s]\n", ot_no, ot_text, out_len ? out_text : "");
    ot_len = 0;
    ot_text[0] = '\0';
    ot_no = 0;
    return ok;
}
static const char* ot_keys;
static int ot_read(void* c) { (void)c; return *ot_keys ? (uint8_t)*ot_keys++ : -1; }
static bool ot_available(void* c) { (void)c; return *ot_keys != '\0'; }
static ConsoleIO ot_keyboard = { .read_char = ot_read, .write_char = capture_char, .char_available = ot_available };

/* 504B OutputString from an ND-500 program to its own terminal (device 1), as XA5, XCK5 and NC-A06 call it: the bytes
 * as they are, in order, K 0. Backed by the compiler check on lane 2 (nd-lang plan page, NC-A06 + LINKER-B01: the whole
 * output of the program, printed by 504B, the same line by line). Device 0: the bytes taken, nothing printed, K 0
 * (nd-lang probe DEV505). */
static void test_nd500_504B(void)
{
    ConsoleIO *before = mon_file_table_get_console();
    MonContext ctx;
    printf("== 504B OutputString from an ND-500 program, own terminal and device 0 ==\n");
    mon_file_table_set_console(&capture_console);
    MonResult r = mt_text(&ctx, 0504u, 1u);
    check(mt_ok(&ctx, r) && out_len == 8u && strcmp(out_text, "TNTNTNTN") == 0,
          "504B to device 1: the 8 bytes as they are, in order, K 0");
    r = mt_text(&ctx, 0504u, 0u);
    check(mt_ok(&ctx, r) && out_len == 0u, "DEV505: 504B to device 0: nothing printed, K 0");
    mon_file_table_set_console(before);
}

static void test_output_to_other_terminals(void) {
    static MonSession s39, s48, s49;
    static const uint32_t text_calls[] = { 0162u, 0504u, 022u, 024u };
    MonSession* before = mon_session();
    ConsoleIO* console_before = mon_system()->console.console;
    MonContext ctx;
    MonNd100 c;
    MonResult r;
    printf("== output to another terminal ==\n");
    mon_session_init(&s39);
    mon_session_init(&s48);
    s39.console = &mt_io;
    s48.console = &mt_io;
    check(mon_session_add(&s39, 39) == 39 && mon_session_add(&s48, 48) == 48, "terminals 47B and 60B");
    s39.logged_in = true;   /* a user at each (GTOT: LANE2 at both) */
    s48.logged_in = true;
    (void)mon_session_serve(&s39);

    mon_set_terminal_output(NULL, NULL);
    out_len = 0;
    (void)mt_call(&ctx, 2, 2, 2, '*');
    check(ctx.halt_requested && out_len == 0u, "a host with no way to the window: stops by name");
    mon_set_terminal_output(ot_system, &ot_calls[0]);

    /* the error device (2) at 47B */
    out_len = 0;
    r = mt_call(&ctx, 2, 2, 2, '*' | 0200);
    check(mt_ok(&ctx, r) && ot_got(1, "*"), "2B of 2 at 47B: at the console, no parity bit");
    for (size_t i = 0; i < 4; i++) {
        r = mt_text(&ctx, text_calls[i], 2);
        if (i < 2) check(mt_ok(&ctx, r) && ot_got(1, "TNTNTNTN"), "162B, 504B of 2 at 47B: at the console");
        else check(mt_err(&ctx, r, 5) && ot_got(0, ""), "22B, 24B of 2 at 47B: 5");
    }
    out_len = 0;
    (void)mt_100(&ctx, &c, 2, 2, '*');
    check(!ctx.halt_requested && c.skip == 1 && ot_got(1, "*"), "ND-100 2B of 2 at 47B: the skip, at the console");
    (void)mt_list(&ctx, &c, 0162, 2);
    check(!ctx.halt_requested && c.a == 0140005u && ot_got(0, ""), "ND-100 162B of 2 at 47B: 140005B");
    (void)mt_100(&ctx, &c, 022, 2, 041102u);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 5u && ot_got(0, ""), "ND-100 22B of 2 at 47B: 5");
    r = mt_call(&ctx, 0122, 4, 2, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0xFFFFFFFFu, "122B of 2 at 47B: -1");
    r = mt_call(&ctx, 0123, 2, 2, 1);           check(mt_ok(&ctx, r), "123B of 2 at 47B: normal return");
    (void)mt_call(&ctx, 0511, 16, 2, 4);
    check(ctx.halt_requested && ot_got(0, ""), "511B of 2 at 47B: not measured, stops by name");
    (void)mon_session_serve(&mon_system()->console);
    mon_system()->console.console = &mt_io;
    r = mt_call(&ctx, 0122, 4, 2, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0u, "122B of 2 at the console: 0");
    r = mt_text(&ctx, 022, 2);                  check(mt_ok(&ctx, r) && strcmp(out_text, "TNTNTNTN") == 0, "22B of 2 at the console");
    (void)mt_call(&ctx, 0123, 2, 2, 1);
    (void)mon_session_serve(&s39);

    /* the console's own hook before the process-wide one; its ring has the bytes */
    const MonSessionHooks own = { .host = &ot_calls[1], .terminal_output = ot_system };
    const uint32_t ring = mon_system()->console.console_out_count;
    mon_session_set_hooks(NULL, &own);
    out_len = 0;
    r = mt_call(&ctx, 2, 2, 2, '+');
    check(mt_ok(&ctx, r) && ot_got(1, "+") && ot_calls[1] == 1, "the receiving session's own hook");
    check(mon_system()->console.console_out_count == ring + 1u && mon_system()->console.console_out[ring % MON_CONSOLE_RING] == '+',
          "the receiving terminal's last bytes have it");
    mon_session_set_hooks(NULL, NULL);
    mon_system()->console.terminals[1].eight_bit_io = true;
    r = mt_call(&ctx, 2, 2, 2, 0301);
    check(mt_ok(&ctx, r) && ot_got(1, "\301"), "an 8-bit receiver takes bit 7");
    mon_system()->console.terminals[1].eight_bit_io = false;

    /* 61B, nobody there: refused, then reserved (122B, output part), then given back */
    for (int by = 0; by < 3; by++) {
        const bool mine = by == 1;
        if (by == 1) {
            r = mt_call(&ctx, 0122, 4, 061, 1);
            check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0u, "122B of 61B, output part: 0");
        }
        if (by == 2) {
            (void)mon_session_serve(&s48);      /* another session has it reserved */
        }
        out_len = 0;
        r = mt_call(&ctx, 2, 2, 061, '*');
        check(mine ? mt_ok(&ctx, r) && ot_got(061, "*") : mt_err(&ctx, r, 5) && ot_got(0, ""), "2B of 61B");
        for (size_t i = 0; i < 4; i++) {
            r = mt_text(&ctx, text_calls[i], 061);
            /* 504B: nobody is connected at 61B, and on lane 2 504B to such a terminal never returned (GTOY) */
            check(mine && i == 1u ? ctx.halt_requested && ot_got(0, "")
                  : mine ? mt_ok(&ctx, r) && ot_got(061, "TNTNTNTN")
                       : mt_err(&ctx, r, i < 2 ? 01003 : 5) && ot_got(0, ""), "162B, 504B, 22B, 24B of 61B");
        }
        (void)mt_100(&ctx, &c, 2, 061, '*');
        check(mine ? c.skip == 1 && ot_got(061, "*") : c.skip == 0 && c.a == 5u && ot_got(0, ""), "ND-100 2B of 61B");
        (void)mt_list(&ctx, &c, 0162, 061);
        check(mine ? c.a == 0u && ot_got(061, "XY") : c.a == 0140005u && ot_got(0, ""), "ND-100 162B of 61B");
        (void)mt_100(&ctx, &c, 022, 061, 041102u);
        check(mine ? c.skip == 1 && c.a == 041102u && ot_got(061, "BB") : c.skip == 0 && c.a == 5u && ot_got(0, ""), "ND-100 22B of 61B");
        (void)mt_call(&ctx, 0511, 16, 061, 4);
        check(mine ? ctx.halt_requested : ctx.error_code == 01013, "511B of 61B: 1013B, reserved it stops by name");
        check(ot_got(0, ""), "511B writes nothing there");
    }
    (void)mon_session_serve(&s39);
    init_ctx(&ctx);
    ctx.session = mon_session();
    ctx.set_i1 = mock_set_i1;
    ctx.mon_number = 0162u;
    ctx.arg_count = 2u;
    ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310;
    mock_write_word(NULL, 0x300, 061u);
    mock_write_word(NULL, 0x310, 5u);
    mock_write_word(NULL, 0x314, 0x500u);
    memcpy(&mock_mem[0x500], "A$B'C", 5);
    r = mon_dispatch(&ctx);
    check(mt_ok(&ctx, r) && ot_got(061, "A$\nB"), "162B of 61B: the dollar sign and the apostrophe as at the own terminal");
    (void)mt_call(&ctx, 0123, 2, 061, 1);
    r = mt_call(&ctx, 2, 2, 061, '*');
    check(mt_err(&ctx, r, 5) && ot_got(0, ""), "2B of 61B after 123B: 5");
    r = mt_call(&ctx, 0122, 4, 060, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0xFFFFFFFFu, "122B of a terminal with a user: -1");
    r = mt_call(&ctx, 2, 2, 060, '*');
    check(mt_err(&ctx, r, 5) && ot_got(0, ""), "2B of a terminal with a user: 5");
    /* GTOU: a terminal connected with nobody logged in is free; at ENTER it is not */
    s48.logged_in = false;
    r = mt_call(&ctx, 0122, 4, 060, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0u, "122B of a terminal on the list with nobody logged in: 0");
    r = mt_call(&ctx, 2, 2, 060, '*');
    check(mt_ok(&ctx, r) && ot_got(060, "*"), "2B there after it: the byte goes out there");
    (void)mt_call(&ctx, 0123, 2, 060, 1);
    s48.logging_in = true;
    r = mt_call(&ctx, 0122, 4, 060, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0xFFFFFFFFu, "122B of a terminal at ENTER: -1");
    s48.logging_in = false;
    s48.logged_in = true;
    r = mt_call(&ctx, 0142, 2, 55, 3);
    check(mt_err(&ctx, r, 01013) && ot_got(0, ""), "142B from a user's ND-500 program: 1013B, nothing printed (GTOW)");

    /* 52B of another terminal: its mode, and the capital letters there */
    r = mt_call(&ctx, 052, 2, 060, 1);
    check(mt_ok(&ctx, r) && s48.terminals[1].terminal_mode == 1 && s39.terminals[1].terminal_mode == 0, "52B of 60B: its mode, not the own");
    check(mon_terminal_in_byte(&s48, 'a') == 'A' && mon_terminal_in_byte(&s48, '}') == ']' && mon_terminal_in_byte(&s48, 0341) == 0301 &&
          mon_terminal_in_byte(&s48, '`') == '`' && mon_terminal_in_byte(&s48, '~') == '~' && mon_terminal_in_byte(&s48, 0177) == 0177 &&
          mon_terminal_in_byte(&s48, '1') == '1', "capital letters: 141B to 175B");
    s48.console = &ot_keyboard;
    ot_keyboard.even_parity = true;
    check(mon_terminal_in_byte(&s48, 0341) == 0101 && mon_terminal_in_byte(&s48, 0342) == 0102 && mon_terminal_in_byte(&s48, 0143) == 0303 &&
          mon_terminal_in_byte(&s48, 0175) == 0335, "the capital's own parity, from a line with parity (GTCL)");
    ot_keyboard.even_parity = false;
    check(mon_terminal_in_byte(&s39, 'a') == 'a', "not at 47B");
    s48.terminals[1].escape_set = true;
    s48.terminals[1].escape_char = 'x';
    check(mon_terminal_in_byte(&s48, 'x') == 'x' && mon_terminal_in_byte(&s48, 'y') == 'Y', "the escape character stays");
    s48.terminals[1].escape_set = false;
    (void)mon_session_serve(&s48);
    s48.console = &ot_keyboard;
    ot_keys = "ab";
    out_len = 0;
    s48.terminals[1].initialized = true;
    s48.terminals[1].break_strategy = BREAK_STRAT_USER;
    bit_table_clear(&s48.terminals[1].user_break_table);
    bit_table_set_bit(&s48.terminals[1].user_break_table, 'A');
    MonTermFlags flags = mon_terminal_flags_get(1u);
    check(mon_terminal_peek_break(&flags, 1u, 'a') && !mon_terminal_peek_break(&flags, 1u, 'b'), "the break test is on the capital");
    (void)mon_set_break_strategy(1u, 0, NULL, 0u);
    r = mt_call(&ctx, 1, 2, 1, 0);
    check(mt_ok(&ctx, r) && (mock_read_word(NULL, 0x308) & 0177u) == 'A' && out_len == 1u && out_text[0] == 'A', "1B there gives A and echoes it");
    r = mt_call(&ctx, 052, 2, 1, 0);
    check(mt_ok(&ctx, r) && mt_call(&ctx, 1, 2, 1, 0) == MON_SUCCESS && (mock_read_word(NULL, 0x308) & 0177u) == 'b', "52B mode 0: b as typed");
    /* GTOX: a console that converts when typed (the queued one): bytes typed before 52B set the
     * mode are read as typed, bytes typed while it was set come as capitals after it is cleared */
    mon_clear_console_queue();
    mon_queue_console_input("ab");
    (void)mt_call(&ctx, 052, 2, 1, 1);
    s48.terminals[1].break_strategy = BREAK_STRAT_USER;
    bit_table_clear(&s48.terminals[1].user_break_table);
    bit_table_set_bit(&s48.terminals[1].user_break_table, 'A');
    flags = mon_terminal_flags_get(1u);
    check(!mon_terminal_peek_break(&flags, 1u, 'a'), "the look-ahead takes the byte as it was typed, before 52B mode 1");
    (void)mon_set_break_strategy(1u, 0, NULL, 0u);
    r = mt_call(&ctx, 1, 2, 1, 0);
    check(mt_ok(&ctx, r) && (mock_read_word(NULL, 0x308) & 0177u) == 'a' && mt_call(&ctx, 1, 2, 1, 0) == MON_SUCCESS &&
          (mock_read_word(NULL, 0x308) & 0177u) == 'b', "typed before 52B mode 1: a b");
    mon_queue_console_input("ab");
    (void)mt_call(&ctx, 052, 2, 1, 0);
    r = mt_call(&ctx, 1, 2, 1, 0);
    check(mt_ok(&ctx, r) && (mock_read_word(NULL, 0x308) & 0177u) == 'A' && mt_call(&ctx, 1, 2, 1, 0) == MON_SUCCESS &&
          (mock_read_word(NULL, 0x308) & 0177u) == 'B', "typed while mode 1, read after mode 0: A B");
    mon_clear_console_queue();
    s48.console = &ot_keyboard;
    (void)mon_session_serve(&s39);
    r = mt_call(&ctx, 052, 2, 061, 1);          check(mt_ok(&ctx, r), "52B of a terminal nobody is at");
    mon_session_init(&s49);
    check(mon_session_add(&s49, 061) == 061 && s49.terminals[1].terminal_mode == 1, "the mode is there after the log-in");
    mon_session_remove(&s49);
    mon_session_init(&s49);
    check(mon_session_add(&s49, 061) == 061 && s49.terminals[1].terminal_mode == 1, "and after another log-in");
    (void)mon_session_serve(&s49);
    r = mt_call(&ctx, 052, 2, 1, 0);
    check(mt_ok(&ctx, r), "52B of the own terminal");
    mon_session_remove(&s49);
    mon_session_init(&s49);
    check(mon_session_add(&s49, 061) == 061 && s49.terminals[1].terminal_mode == 0, "the own 52B stays with the terminal too");
    mon_session_remove(&s49);

    mon_set_terminal_output(NULL, NULL);
    mon_session_remove(&s39);
    mon_session_remove(&s48);
    mon_system()->console.console = console_before;
    (void)mon_session_serve(before);
}

static void test_terminal_numbers_nd500(void) {
    static const uint32_t none[] = { 011u, 0777u }, others[] = { 044u, 060u, 01040u, 1u };
    static MonSession s39, s48;
    MonSession* before = mon_session();
    ConsoleIO* console_before = mon_system()->console.console;
    MonContext ctx;
    MonResult r;
    printf("== terminal numbers, ND-500 programs at terminal 47B ==\n");
    mon_session_init(&s39);
    mon_session_init(&s48);
    s39.console = &mt_io;
    s48.console = &mt_abc_io;
    check(mon_session_add(&s39, 39) == 39 && mon_session_add(&s48, 48) == 48, "terminals 39 and 48");
    s39.logged_in = true;
    s48.logged_in = true;
    (void)mon_session_serve(&s48);
    (void)mon_set_break_strategy(1u, 1, NULL, 0u);   /* at @ a letter does not break */
    (void)mon_session_serve(&s39);

    for (size_t i = 0; i < 2; i++) {
        const uint32_t d = none[i];
        r = mt_call(&ctx, 066, 1, d, 0);        check(mt_err(&ctx, r, 0240), "66B, no device: 240B");
        r = mt_call(&ctx, 0313, 2, d, 0);       check(mt_err(&ctx, r, 0240), "313B, no device: 240B");
        r = mt_call(&ctx, 041, 2, d, 0);        check(mt_err(&ctx, r, 0132), "41B, no device: 132B");
        r = mt_call(&ctx, 045, 4, d, 0);        check(mt_err(&ctx, r, 2), "45B, no device: 2");
        r = mt_call(&ctx, 0263, 4, d, 0);       check(mt_err(&ctx, r, 033), "263B, no device: 33B");
        r = mt_call(&ctx, 2, 2, d, '*');        check(mt_err(&ctx, r, 0123), "2B, no device: 123B");
        r = mt_text(&ctx, 022, d);              check(mt_err(&ctx, r, 0240), "22B, no device: 240B");
        r = mt_text(&ctx, 024, d);              check(mt_err(&ctx, r, 0240), "24B, no device: 240B");
        r = mt_text(&ctx, 0162, d);             check(mt_err(&ctx, r, 0123), "162B, no device: 123B");
        r = mt_text(&ctx, 0504, d);             check(mt_err(&ctx, r, 0123), "504B, no device: 123B");
        r = mt_call(&ctx, 1, 2, d, 0);          check(mt_err(&ctx, r, 0124), "1B, no device: 124B");
        r = mt_call(&ctx, 021, 3, d, 0);        check(mt_err(&ctx, r, 0240), "21B, no device: 240B");
        r = mt_call(&ctx, 0310, 3, d, 0);       check(mt_err(&ctx, r, 0240), "310B, no device: 240B");
        r = mt_call(&ctx, 0503, 14, d, 8);      check(mt_err(&ctx, r, 0127) &&
                                                      mock_read_word(NULL, 0x310) == 0123456u, "503B, no device: 127B");
    }
    for (size_t i = 0; i < 3; i++) {
        const uint32_t d = others[i];
        r = mt_call(&ctx, 016, 2, d, 0123456u); check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0u, "16B, another terminal: 0");
        r = mt_call(&ctx, 041, 2, d, 0);        check(mt_err(&ctx, r, 0133), "41B, another terminal: 133B");
        r = mt_call(&ctx, 045, 4, d, 0);
        check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0114044u && mock_read_word(NULL, 0x310) == 3u &&
              mock_read_word(NULL, 0x318) == d, "45B, another terminal: 114044B, 3, the number");
        for (uint32_t f = 0; f < 2u; f++) {
            r = mt_call(&ctx, 0263, 4, d, f);
            check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x310) == 1u &&
                  mock_read_word(NULL, 0x318) == (d == 01040u ? 01005u : 5u), "263B, another terminal, both parts");
        }
        r = mt_call(&ctx, 2, 2, d, '*');        check(mt_err(&ctx, r, 5), "2B, another terminal: 5");
        r = mt_text(&ctx, 022, d);              check(mt_err(&ctx, r, 5), "22B, another terminal: 5");
        r = mt_text(&ctx, 024, d);              check(mt_err(&ctx, r, 5), "24B, another terminal: 5");
        r = mt_text(&ctx, 0162, d);             check(mt_err(&ctx, r, 01003), "162B, another terminal: 1003B");
        r = mt_text(&ctx, 0504, d);             check(mt_err(&ctx, r, 01003), "504B, another terminal: 1003B");
        r = mt_call(&ctx, 1, 2, d, 0);          check(mt_err(&ctx, r, 5), "1B, another terminal: 5");
        r = mt_call(&ctx, 021, 3, d, 0);        check(mt_err(&ctx, r, 5), "21B, another terminal: 5");
        r = mt_call(&ctx, 0310, 3, d, 0);       check(mt_err(&ctx, r, 5), "310B, another terminal: 5");
        r = mt_call(&ctx, 0503, 14, d, 8);      check(mt_err(&ctx, r, 5) && mock_read_word(NULL, 0x310) == 0u,
                                                      "503B, another terminal: 5 and the count 0");
        r = mt_call(&ctx, 066, 2, d, 0);
        check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == (d == 060u ? 3u : 0u), "66B, another terminal: its count");
        r = mt_call(&ctx, 0313, 3, d, 0);
        check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == (d == 060u ? 3u : 0u) &&
              mock_read_word(NULL, 0x310) == 0u, "313B, another terminal: its count, no break");
    }

    (void)mon_terminal_type_of_set(047u, 52);
    r = mt_call(&ctx, 016, 2, 047, 0);          check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 52u, "16B of the own number");
    (void)mon_terminal_type_of_set(047u, 0);
    r = mt_call(&ctx, 066, 2, 047, 0123456u);   check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0u, "66B of the own number");
    r = mt_call(&ctx, 0313, 3, 047, 0123456u);  check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0u, "313B of the own number");
    r = mt_call(&ctx, 041, 2, 047, 0);          check(mt_err(&ctx, r, 0133), "41B of the own number: 133B");
    r = mt_call(&ctx, 041, 2, 1, 0);            check(mt_err(&ctx, r, 0133), "41B of 1: 133B");
    r = mt_call(&ctx, 045, 4, 047, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0114044u && mock_read_word(NULL, 0x318) == 047u,
          "45B of the own number: as another terminal");
    r = mt_call(&ctx, 0263, 4, 047, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x310) == 1u && mock_read_word(NULL, 0x318) == 5u,
          "263B of the own number, output part: 5B (45B is device 1's)");
    r = mt_text(&ctx, 022, 047);                check(mt_ok(&ctx, r) && strcmp(out_text, "TNTNTNTN") == 0, "22B of the own number");
    r = mt_text(&ctx, 024, 047);                check(mt_ok(&ctx, r) && strcmp(out_text, "TNTNTNTN") == 0, "24B of the own number");
    r = mt_text(&ctx, 0162, 047);               check(mt_ok(&ctx, r) && strcmp(out_text, "TNTNTNTN") == 0, "162B of the own number");
    r = mt_text(&ctx, 0504, 047);               check(mt_ok(&ctx, r) && strcmp(out_text, "TNTNTNTN") == 0, "504B of the own number");
    out_len = 0;
    r = mt_call(&ctx, 2, 2, 047, '*');          check(mt_ok(&ctx, r) && strcmp(out_text, "*") == 0, "2B of the own number");
    r = mt_call(&ctx, 036, 3, 047, 0);          check(mt_ok(&ctx, r), "36B of the own number");
    r = mt_call(&ctx, 0307, 3, 047, 0);         check(mt_ok(&ctx, r), "307B of the own number");
    r = mt_call(&ctx, 013, 1, 047, 0);          check(mt_ok(&ctx, r), "13B of the own number");
    r = mt_call(&ctx, 052, 2, 047, 0);          check(mt_ok(&ctx, r), "52B of the own number");

    /* 140B: the part's holder (nd-lang probes GTNR, GTNS): the status in W1 and the third argument */
    static const struct { uint32_t dev, part, want; } who[] = {
        { 0, 0, 0177777u }, { 5, 0, 0177777u }, { 011, 1, 0177777u }, { 0100, 0, 0177777u }, { 0777, 1, 0177777u },
        { 1, 0, 023337u }, { 1, 1, 023337u }, { 2, 0, 023337u }, { 2, 1, 023337u }, { 3, 0, 0 }, { 7, 1, 0 },
        { 017, 0, 0 }, { 044, 0, 0 }, { 01040, 0, 0 }, { 01400, 1, 0 } };
    for (size_t i = 0; i < sizeof who / sizeof who[0]; i++) {
        last_i1 = 0123456u;
        r = mt_call(&ctx, 0140, 3, who[i].dev, who[i].part);
        check(mt_ok(&ctx, r) && last_i1 == who[i].want && mock_read_word(NULL, 0x310) == who[i].want, "140B of a device");
        if (last_i1 != who[i].want) printf("  device %o part %u: %o\n", who[i].dev, who[i].part, last_i1);
    }
    r = mt_call(&ctx, 0140, 3, 047, 0);
    check(mt_ok(&ctx, r) && last_i1 == mon_session_rt(&s39)->address, "140B of the own number: the own background program");
    r = mt_call(&ctx, 0140, 3, 0xFFFFFFFFu, 0);
    check(mt_err(&ctx, r, 0174), "140B of -1: 174B");
    r = mt_call(&ctx, 0140, 3, 1, 3);
    check(mt_ok(&ctx, r) && last_i1 == 023337u, "140B of 1, part 3: as its parts");
    r = mt_call(&ctx, 0140, 3, 0177777u, 0);
    check(mt_ok(&ctx, r) && last_i1 == 0177777u, "140B of 177777B: no device");
    static const uint16_t unmeasured[][2] = { { 190, 0 }, { 646, 0 }, { 646, 1 }, { 670, 0 }, { 671, 0 }, { 1600, 0 } };
    for (size_t i = 0; i < sizeof unmeasured / sizeof unmeasured[0]; i++) {
        (void)mt_call(&ctx, 0140, 3, unmeasured[i][0], unmeasured[i][1]);
        check(ctx.halt_requested, "140B of a number held by a program of the system, or not swept: stops by name");
    }
    (void)mon_session_serve(&mon_system()->console);
    mon_session_remove(NULL);
    (void)mon_session_serve(&s39);
    r = mt_call(&ctx, 0140, 3, 1, 0);
    check(mt_ok(&ctx, r) && last_i1 == 0, "140B of the console with nobody there: 0");
    (void)mt_call(&ctx, 0140, 3, 1, 3);
    check(ctx.halt_requested, "140B of 1 with nobody there, part 3: stops by name");
    check(mon_session_add(&mon_system()->console, 1) == 1, "the console is there again");
    (void)mon_session_serve(&s39);
    check(mon_reserve_device(061, 1, false) == 0, "61B reserved, output part");
    r = mt_call(&ctx, 0140, 3, 061, 1);
    check(mt_ok(&ctx, r) && last_i1 == mon_session_rt(&s39)->address, "140B of 61B, output part reserved here");
    r = mt_call(&ctx, 0140, 3, 061, 0);
    check(mt_ok(&ctx, r) && last_i1 == 0, "140B of 61B, its input part");
    (void)mon_release_device(061, 1);
    check(mon_reserve_device(061, 0, false) == 0, "61B reserved, input part");
    r = mt_call(&ctx, 0140, 2, 061, 0);
    check(mt_ok(&ctx, r) && last_i1 == mon_session_rt(&s39)->address, "140B of 61B, reserved here");
    r = mt_call(&ctx, 0140, 3, 061, 1);
    check(mt_ok(&ctx, r) && last_i1 == 0, "140B of 61B, its output part");
    (void)mon_session_serve(&s48);
    r = mt_call(&ctx, 0140, 3, 061, 0);
    check(mt_ok(&ctx, r) && last_i1 == mon_session_rt(&s39)->address, "140B of 61B from another terminal");
    (void)mon_session_serve(&s39);
    (void)mon_release_device(061, 0);
    r = mt_call(&ctx, 0140, 3, 061, 0);
    check(mt_ok(&ctx, r) && last_i1 == 0, "140B of 61B after its release");

    /* 41B of every other device below 100B (GTNS): 133B for a device, 132B for none */
    static const struct { uint32_t dev; int32_t code; } e41[] = {
        { 0, 0132 }, { 2, 0133 }, { 3, 0133 }, { 5, 0132 }, { 7, 0133 }, { 017, 0133 }, { 01042, 0133 } };
    for (size_t i = 0; i < sizeof e41 / sizeof e41[0]; i++) {
        r = mt_call(&ctx, 041, 2, e41[i].dev, 0);
        check(mt_err(&ctx, r, e41[i].code), "41B of a device, ND-500");
        check(mock_mem[0x308] == 0 && mock_mem[0x309] == 0 && mock_mem[0x30A] == 0, "41B: the buffer is not written");
    }
    /* 17B (GTNS): another terminal and a number that is none 1003B, -1 and 200000B 174B, 0 the own terminal */
    static const struct { uint32_t dev, type; int32_t code; } e17[] = {
        { 044, 7, 01003 }, { 011, 7, 01003 }, { 0777, 7, 01003 }, { 0100, 7, 01003 }, { 0xFFFFFFFFu, 7, 0174 },
        { 1, 0xFFFFFFFFu, 0174 }, { 1, 0200000u, 0174 } };
    (void)mon_terminal_type_of_set(047u, 40);
    for (size_t i = 0; i < sizeof e17 / sizeof e17[0]; i++) {
        r = mt_call(&ctx, 017, 2, e17[i].dev, e17[i].type);
        check(mt_err(&ctx, r, e17[i].code) && mon_terminal_type_free(047u) == 40, "17B refused, ND-500");
    }
    r = mt_call(&ctx, 017, 2, 0, 41);
    check(mt_ok(&ctx, r) && mon_terminal_type_free(047u) == 41, "17B of 0: the own terminal");
    r = mt_call(&ctx, 017, 2, 1, 0177777u);
    check(mt_ok(&ctx, r) && mt_call(&ctx, 016, 2, 1, 0) == MON_SUCCESS && mock_read_word(NULL, 0x308) == 0177777u,
          "17B of 177777B: 16B gives 177777B");
    (void)mon_terminal_type_of_set(047u, 0);

    /* 8-bit output mode is kept for the own terminal: a byte sent to its number has it too */
    mon_set_eight_bit_io(1u, true);
    static const uint32_t out_calls[] = { 022u, 024u, 0162u, 0504u };
    for (size_t i = 0; i < 4; i++) {
        (void)mt_text(&ctx, out_calls[i], 047);
        init_ctx(&ctx);
        ctx.session = mon_session();
        ctx.set_i1 = mock_set_i1;
        ctx.mon_number = out_calls[i];
        ctx.arg_count = out_calls[i] == 0504u ? 3u : 2u;
        ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310; ctx.arg_addresses[2] = 0x500;
        mock_mem[0x500] = 0xC1u;
        out_len = 0;
        r = mon_dispatch(&ctx);
        check(mt_ok(&ctx, r) && (uint8_t)out_text[0] == 0xC1u, "22B, 24B, 162B, 504B of the own number: its 8-bit mode");
    }
    mon_set_eight_bit_io(1u, false);
    r = mt_call(&ctx, 017, 2, 047, 52u);
    check(mt_ok(&ctx, r) && mon_terminal_type_free(047u) == 52, "17B of the own number sets the own type");
    r = mt_call(&ctx, 052, 2, 047, 3u);
    check(mt_ok(&ctx, r) && mon_get_terminal_mode(1u) == 3, "52B of the own number sets the own mode");
    (void)mon_terminal_type_of_set(047u, 0);
    (void)mt_call(&ctx, 052, 2, 047, 0u);

    /* The reads: a typed byte, and the tables of 503B and 511B on the own terminal */
    s39.console = &tw_console;
    tw_n = tw_pos = 0; tw_type("A");
    init_ctx(&ctx);
    memset(mock_mem, 0, 0x800);
    ctx.session = mon_session();
    ctx.mon_number = 021u; ctx.arg_count = 3u;
    ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x308; ctx.arg_addresses[2] = 0x310;
    mock_write_word(NULL, 0x300, 047u); mock_write_word(NULL, 0x310, 8u); mock_write_word(NULL, 0x314, 0x500u);
    r = mon_dispatch(&ctx);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 1u && (mock_mem[0x500] & 0x7Fu) == 'A', "21B of the own number reads");
    for (uint32_t no = 0503u; no <= 0511u; no += 6u) {
        tw_n = tw_pos = 0; tw_type("B\r");
        out_len = 0; out_text[0] = '\0';
        init_ctx(&ctx);
        memset(mock_mem, 0, 0x800);
        ctx.session = mon_session();
        ctx.set_i1 = mock_set_i1;
        ctx.mon_number = no;
        mock_write_word(NULL, 0x300, 047u);
        mock_write_word(NULL, 0x310, 2u);                 /* break strategy 2 */
        mock_write_word(NULL, 0x314, 0xFFFFFFFFu);        /* echo strategy -1 */
        mock_write_word(NULL, 0x340, 100u);
        ctx.arg_count = no == 0503u ? 14u : 16u;
        ctx.arg_addresses[0] = 0x300;
        ctx.arg_addresses[1] = no == 0503u ? 0x340 : 0x304;
        ctx.arg_addresses[2] = no == 0503u ? 0x344 : 0x500;
        ctx.arg_addresses[3] = 0x600;
        ctx.arg_addresses[4] = 0x310; ctx.arg_addresses[5] = 0x314;
        for (int i = 6; i <= 13; i++) ctx.arg_addresses[i] = 0x320u + (uint32_t)(i - 6) * 4u;
        ctx.arg_addresses[14] = 0x340; ctx.arg_addresses[15] = 0x344;
        mon_set_echo_strategy(1u, 0, NULL);
        r = mon_dispatch(&ctx);
        check(mt_ok(&ctx, r) && out_len == 0u && mon_get_echo_strategy(1u) == -1,
              "503B, 511B of the own number: the own terminal's tables");
    }
    s39.console = &mt_io;

    /* 263B, 45B and 41B of a TAD and of 1042B to 1052B, 263B of 1 (GTNS) */
    for (uint32_t d = 01042u; d <= 01052u; d++) {
        r = mt_call(&ctx, 0263, 4, d, 0);
        check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 01005u, "263B of 1042B to 1052B: 1005B");
    }
    r = mt_call(&ctx, 0263, 4, 1, 1);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 5u, "263B of 1 at 47B, output part: 5B");
    /* nd-lang probe G2DT run on terminal 39 (47B) of lane 2 (lane2-commands/G2DT2.cmds, 2026-12-22): its own terminal
     * by number (47B), 44B, IOFlag 0 and 1, and 1 input: type 1, DevAttr 5B. sintranx runs the ND-500 compilers on 44B. */
    {
        static const uint32_t g2[][2] = {{047u, 0u}, {047u, 1u}, {044u, 0u}, {044u, 1u}, {1u, 0u}};
        for (size_t k = 0; k < sizeof g2 / sizeof g2[0]; k++)
        {
            r = mt_call(&ctx, 0263, 4, g2[k][0], g2[k][1]);
            check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x310) == 1u &&
                      mock_read_word(NULL, 0x318) == 5u,
                  "263B at 47B: its own number, 44B and 1: type 1, 5B (G2DT on terminal 39)");
        }
    }
    for (uint32_t io = 0; io < 2u; io++) {
        r = mt_call(&ctx, 0263, 4, 01400, io);
        check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x310) == 2u && mock_read_word(NULL, 0x318) == 5u, "263B of a TAD");
    }
    r = mt_call(&ctx, 045, 4, 01400, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 0114060u && mock_read_word(NULL, 0x310) == 3u, "45B of a TAD");
    r = mt_call(&ctx, 041, 2, 01400, 0);        check(mt_err(&ctx, r, 0133), "41B of a TAD: 133B");

    /* 511B of another number (GTNV): W1 1013B, nothing printed, the count as it was */
    static const uint32_t d511[] = { 011u, 0777u, 044u, 01040u, 0100u };
    for (size_t i = 0; i < sizeof d511 / sizeof d511[0]; i++) {
        (void)mt_call(&ctx, 0511, 16, d511[i], 4);
        mock_write_word(NULL, 0x300, d511[i]);
        mock_write_word(NULL, 0x308, 4u);
        mock_write_word(NULL, 0x300u + 14u * 8u, 3u);
        mock_write_word(NULL, 0x300u + 15u * 8u, 0123456u);
        out_len = 0;
        r = mon_dispatch(&ctx);
        check(mt_err(&ctx, r, 01013) && out_len == 0u && mock_read_word(NULL, 0x300u + 15u * 8u) == 0123456u,
              "511B of another number: 1013B");
    }
    terminal_numbers_nd100(&s39, &s48);

    /* At 47B and at the console (GTNX): 36B and 307B of 1 and 2, 13B, 52B, 17B by SYSTEM */
    for (uint32_t no = 036u; no <= 0307u; no += 0307u - 036u) {
        r = mt_call(&ctx, no, 4, 1, 0);         check(mt_err(&ctx, r, 01003), "36B, 307B of 1 at 47B: 1003B");
        r = mt_call(&ctx, no, 4, 2, 0);         check(mt_err(&ctx, r, 01003), "36B, 307B of 2 at 47B: 1003B");
        r = mt_call(&ctx, no, 4, 047, 0);       check(mt_ok(&ctx, r), "36B, 307B of the own number at 47B");
        (void)mon_session_serve(&mon_system()->console);
        r = mt_call(&ctx, no, 4, 1, 0);         check(mt_ok(&ctx, r), "36B, 307B of 1 at the console");
        r = mt_call(&ctx, no, 4, 2, 0);         check(mt_ok(&ctx, r), "36B, 307B of 2 at the console");
        r = mt_call(&ctx, no, 4, 044, 0);       check(mt_err(&ctx, r, 01003), "36B, 307B of another terminal: 1003B");
        (void)mon_session_serve(&s39);
        MonNd100 c100;
        (void)mt_list(&ctx, &c100, no, 1);      check(c100.a == 0177777u, "ND-100 36B, 307B of 1 at 47B: 177777B");
        (void)mt_list(&ctx, &c100, no, 047);    check(c100.a == 0, "ND-100 36B, 307B of the own number: 0");
    }
    r = mt_call(&ctx, 013, 1, 2, 0);            check(mt_err(&ctx, r, 2), "13B of 2: 2");
    r = mt_call(&ctx, 013, 1, 044, 0);          check(mt_err(&ctx, r, 5), "13B of another terminal: 5");
    r = mt_call(&ctx, 013, 1, 1, 0);            check(mt_ok(&ctx, r), "13B of 1 at 47B");
    r = mt_call(&ctx, 052, 2, 2, 0);            check(mt_err(&ctx, r, 01003), "52B of 2: 1003B");
    r = mt_call(&ctx, 052, 2, 1, 0);            check(mt_ok(&ctx, r), "52B of 1 at 47B");
    r = mt_call(&ctx, 052, 2, 044, 0);          check(mt_ok(&ctx, r), "52B of another terminal: normal return");
    (void)snprintf(s39.user, sizeof s39.user, "SYSTEM");
    r = mt_call(&ctx, 017, 2, 060, 7);
    check(mt_ok(&ctx, r) && mon_terminal_type_free(060u) == 7, "17B of a used terminal by SYSTEM, ND-500");
    r = mt_call(&ctx, 016, 2, 060, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x308) == 7u, "16B gives it");
    (void)mon_terminal_type_of_set(060u, 0);
    r = mt_call(&ctx, 017, 2, 011, 7);          check(mt_err(&ctx, r, 01003), "17B of 11B by SYSTEM: 1003B");
    r = mt_call(&ctx, 017, 2, 0777, 7);         check(mt_err(&ctx, r, 01003), "17B of 777B by SYSTEM: 1003B");
    (void)snprintf(s39.user, sizeof s39.user, "RT");
    (void)mt_call(&ctx, 017, 2, 060, 7);        check(ctx.halt_requested, "17B of another terminal by RT: stops by name");
    s39.user[0] = '\0';

    /* Reservations: 1 is the console's terminal, not the own one (GTNR). */
    r = mt_call(&ctx, 0122, 4, 1, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0xFFFFFFFFu, "122B of 1 at 47B: -1, the console has it");
    r = mt_call(&ctx, 0122, 4, 047, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0u, "122B of the own number: 0");
    r = mt_call(&ctx, 0123, 2, 1, 0);           check(mt_ok(&ctx, r), "123B of the console's terminal: normal return");
    r = mt_call(&ctx, 0123, 2, 047, 0);         check(mt_ok(&ctx, r), "123B of the own number");
    (void)mon_session_serve(&mon_system()->console);
    r = mt_call(&ctx, 0122, 4, 1, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0u, "122B of 1 at the console: 0");
    r = mt_call(&ctx, 0122, 4, 047, 0);
    check(mt_ok(&ctx, r) && mock_read_word(NULL, 0x318) == 0xFFFFFFFFu, "122B of 47B at the console: -1, after the 123B too");

    mon_session_remove(&s39);
    mon_session_remove(&s48);
    mon_system()->console.console = console_before;
    (void)mon_session_serve(before);
}

/* 217B, 67B and 325B from an ND-100 program (nd-lang probe MONLA on lane 2, SYSTEM on terminal 1;
 * nd-lang docs/measurements/moncall-217b-67b-325b-nd100-2026-12-10.md; BUGS.md M115). */
static MonResult nd100_call4(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t a, uint16_t d, uint16_t t,
                             uint16_t x) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = a; c->d = d; c->t = t; c->x = x;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

/* 77B SetStartBlock from an ND-100 program (T the file, A the block), as lane 2 answered probe M77A (new-planc
 * tools/image/nd100-probes/M77A.MAC, boot 11b, 2026-12-25): the probe's own source of 3665 bytes opened with access 1;
 * blocks 0, 1 and 2 gave the skip with A as loaded, and the next 1B gave the byte at 0, 512 and 1024 (the default
 * block of 512 bytes); block 0 again gave byte 0 again. A block past the end and a file number below 100B other than
 * 1 (77B gave 133B there, one point) were not built: they stop by name. */
/* 300B SetEscapeHandling from an ND-500 program: not measured, and the manual's 300B page (ND-860228.2 p.442) says
 * ASSEMBLY-500 "Not available"; 405B USTBRK is the ND-500 form. So it stops by name, as 302B and 303B do from the
 * ND-500 (BUGS.md M84). Until 2026-12-27 it set the handler and gave the normal return. */
static void test_nd500_300B_stops(void) {
    MonContext ctx;
    printf("== 300B from an ND-500 program ==\n");
    check(mon_is_implemented(0300), "300B: registered as implemented, so mon_dispatch runs its handler");
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0300;
    ctx.arg_count = 1;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested && ctx.halt_reason &&
              strstr(ctx.halt_reason, "SetEscapeHandling (300B) from an ND-500 program") != NULL,
          "300B through mon_dispatch (ND-500 form): stops by name (M84)");
    check(!mon_get_user_escape_enabled(1u), "300B from the ND-500: no handler set");
}

static void test_nd100_77B_set_start_block(void) {
    MonContext ctx;
    MonNd100 c;
    char path[700];
    FILE* hf;
    printf("== 77B SetStartBlock from an ND-100 program (M77A) ==\n");
    snprintf(path, sizeof path, "%s/%s/ZQ77A.DATA", root, mon_config_get_current_user());
    hf = fopen(path, "wb");
    if (!hf) { check(0, "77B: the test file can be made"); return; }
    for (int i = 0; i < 3665; i++) fputc(i == 0 ? 0101 : i == 512 ? 0102 : i == 1024 ? 0103 : 040, hf);
    fclose(hf);
    check(nd100_open(&ctx, &c, "ZQ77A'", "DATA'", 1) == MON_SUCCESS && c.skip == 1, "77B: 50B access 1 opens the file");
    const uint16_t fno = (uint16_t)c.a;
    static const uint16_t blocks[4] = {0, 1, 2, 0};
    static const uint16_t bytes[4] = {0101, 0102, 0103, 0101};
    for (int k = 0; k < 4; k++) {
        char what[160];
        const MonResult r = nd100_call4(&ctx, &c, 077, blocks[k], 0, fno, 0);
        snprintf(what, sizeof what, "77B block %u: the skip, A as loaded (M77A access 1)", (unsigned)blocks[k]);
        check(r == MON_SUCCESS && c.skip == 1 && c.a == blocks[k] && !ctx.halt_requested, what);
        const MonResult r1 = nd100_call4(&ctx, &c, 001, 0, 0, fno, 0);
        const uint16_t want = bytes[k];
        snprintf(what, sizeof what, "77B block %u: the next 1B gives byte %u of the file", (unsigned)blocks[k],
                 (unsigned)blocks[k] * 512u);
        check(r1 == MON_SUCCESS && c.skip == 1 && (c.a & 0177) == want, what);
    }
    (void)nd100_call4(&ctx, &c, 077, 0177777, 0, fno, 0);
    check(ctx.halt_requested, "77B block 177777B (past the end): stops by name, not measured as built");
    (void)nd100_call4(&ctx, &c, 077, 0, 0, 077, 0);
    check(ctx.halt_requested, "77B on file 77B: stops by name (lane 2 gave 133B, one point)");
    (void)nd100_call4(&ctx, &c, 043, 0, 0, fno, 0);
    remove(path);
    /* nd100_call4 goes straight to mon_nd100_dispatch, which does not read the registry. mon_dispatch skips a call
     * registered NOT_IMPLEMENTED with its own stop, so the registry entry and the ND-500 form are checked here too. */
    check(mon_is_implemented(077), "77B: registered as implemented, so mon_dispatch runs its handler");
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 077;
    ctx.arg_count = 2;
    (void)mon_dispatch(&ctx);
    check(ctx.halt_requested &&
              strstr(ctx.halt_reason, "SetStartBlock (77B) from an ND-500 program was not measured") != NULL,
          "77B through mon_dispatch (ND-500 form): stops by name in the handler");
}

/* 144B function 0 from an ND-100 program on a file opened with 50B access 3, as lane 2 answered probe M144U (new-planc
 * tools/image/nd100-probes/M144U.MAC, boot 43, 2026-12-25) on "ZQ144":DATA, 16 bytes: 0 words gave P+1, A 0, PARA2 0,
 * the pointer and the buffer unchanged. 24B words from byte 0 (past the end) gave P+1, A 0, PARA2 10B (the words in
 * the file), the pointer 50B, and all 24B words written: the file, then the page's old bytes after its end. This host
 * cuts the file at its end, so those bytes are not here: the read stops by name. COBOL-100's PAPPKB reads so. */
static void test_nd100_144B_access3_m144u(void) {
    MonContext ctx; MonNd100 c;
    static const uint16_t words[8] = {040502, 041504, 042506, 043510, 023400, 0, 0, 0};
    printf("== 144B DeviceFunction, ND-100 form, access 3 (M144U) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    char path[700];
    snprintf(path, sizeof path, "%s/%s/ZQ144U.DATA", root, mon_config_get_current_user());
    FILE* f = fopen(path, "wb");
    check(f != NULL, "144B M144U: the 16-byte test file is made");
    if (!f) return;
    for (size_t i = 0; i < 8; i++) { fputc(words[i] >> 8, f); fputc(words[i] & 0377, f); }
    fclose(f);
    check(nd100_open(&ctx, &c, "ZQ144U'", "DATA'", 3) == MON_SUCCESS && c.skip == 1, "144B M144U: 50B access 3 opens it");
    const uint16_t fno = (uint16_t)c.a;
    static const uint16_t list[5] = {03100, 04000, 03101, 03102, 03103};
    for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
    m50_mem[03101] = fno;
    for (size_t i = 0; i < 030; i++) m50_mem[04000 + i] = 0177777;
    /* 03: 74B 0, 0 words */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03100] = 0; m50_mem[03102] = 0; m50_mem[03103] = 052525;
    MonResult r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 0 && m50_mem[04000] == 0177777 &&
              !ctx.halt_requested,
          "144B function 0, 0 words, access 3: P+1, A 0, PARA2 0, the buffer untouched (M144U 03)");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 0, "144B M144U 03: 75B gives byte 0");
    /* 02: 74B 0, 24B words, past the end: the page's bytes after the end are not on this host */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03102] = 024; m50_mem[03103] = 052525;
    (void)nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(ctx.halt_requested && ctx.halt_reason && strstr(ctx.halt_reason, "past the end") != NULL &&
              m50_mem[04000] == 0177777,
          "144B function 0 past the end, access 3: stops by name, nothing written (M144U 02: the page's old bytes)");
    (void)nd100_call4(&ctx, &c, 043, 0, 0, fno, 0);
    remove(path);
}

/* 144B DeviceFunction from an ND-100 program on a file opened with access 2, as lane 2 answered probe M144B
 * (new-planc tools/image/nd100-probes/M144B.MAC, boot 12, 2026-12-25), on "ZQ144":DATA, a new file. A the list FUNC,
 * BUFF, DEVNO, PARA1, PARA2; PARA1 a count of words; PARA2 052525 before each call. Steps 02, 03, 05 and 06 are built;
 * step 04 (a read that crosses the end of the file) gave the four words after the end out of the page, which this
 * host cannot know, so it stops by name. */
static void test_nd100_144B_access2_m144b(void) {
    MonContext ctx; MonNd100 c;
    printf("== 144B DeviceFunction, ND-100 form, access 2 (M144B) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    char path[700];
    snprintf(path, sizeof path, "%s/%s/ZQ144.DATA", root, mon_config_get_current_user());
    FILE* f = fopen(path, "wb");
    check(f != NULL, "144B: the empty test file is made");
    if (!f) return;
    fclose(f);
    check(nd100_open(&ctx, &c, "ZQ144'", "DATA'", 2) == MON_SUCCESS && c.skip == 1, "144B: 50B access 2 opens it");
    const uint16_t fno = (uint16_t)c.a;
    static const uint16_t list[5] = {03100, 04000, 03101, 03102, 03103};
    for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
    m50_mem[03101] = fno;
    m50_mem[04000] = 040502; m50_mem[04001] = 041504; m50_mem[04002] = 042506; m50_mem[04003] = 043510;
    /* 02 function 1, 4 words at byte 0 */
    m50_mem[03100] = 1; m50_mem[03102] = 4; m50_mem[03103] = 052525;
    MonResult r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 052525 && !ctx.halt_requested,
          "144B function 1, 4 words: P+1, A 0, PARA2 kept (M144B 02)");
    r = nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 010, "144B 02: 75B gives byte 10B");
    r = nd100_call4(&ctx, &c, 062, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 010, "144B 02: 62B gives 10B bytes");
    /* 03 74B 0, function 0, 0 words */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03100] = 0; m50_mem[03102] = 0; m50_mem[03103] = 052525;
    r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 0 && !ctx.halt_requested,
          "144B function 0, 0 words: P+1, A 0, PARA2 0 (M144B 03)");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 0, "144B 03: 75B gives byte 0");
    /* 04 74B 0, function 0, 10B words: crosses the end of the file */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03102] = 010; m50_mem[03103] = 052525;
    (void)nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(ctx.halt_requested, "144B function 0 across the end of the file: stops by name (M144B 04, page bytes)");
    /* 05 function 0, 4 words, at byte 20B, past the end (where 04 left the pointer on lane 2) */
    OpenFileEntry* e = mon_file_table_get((int)fno);
    check(e != NULL, "144B: the open file is found");
    if (e) e->current_position = 020;
    m50_mem[03102] = 4; m50_mem[03103] = 052525;
    r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_ERROR && c.skip == 0 && c.a == 3 && m50_mem[03103] == 052525 && !ctx.halt_requested,
          "144B function 0 past the end: P+1, A 3, PARA2 kept (M144B 05)");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 020, "144B 05: the pointer stays at byte 20B");
    /* 06 74B 0, function 1, 0 words: the file ends at byte 0 */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03100] = 1; m50_mem[03102] = 0; m50_mem[03103] = 052525;
    r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 052525 && !ctx.halt_requested,
          "144B function 1, 0 words at byte 0: P+1, A 0, PARA2 kept (M144B 06)");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 0, "144B 06: 75B gives byte 0");
    (void)nd100_call4(&ctx, &c, 062, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 0, "144B 06: 62B gives 0 bytes");
    /* not measured: a write that neither starts at the end of the file nor is 0 words at byte 0 */
    m50_mem[03102] = 4;
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    (void)nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(!ctx.halt_requested, "144B function 1, 4 words at the end (byte 0 of an empty file) again");
    /* function 1 inside the file: lane 2 boot 28, probe M144S (new-planc tools/image/nd100-probes/M144S.MAC), 74B 0
     * and 13B words at byte 0 of the scratch file 100B (69632 bytes): P+1, A 0, PARA2 kept, then 75B and 62B 26B: the
     * file ends after the write, as G144W gave for the ND-500 form. SORT-MERGE writes its records so (sintranx m12
     * stopped it at P=036073). */
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fno, 0);
    m50_mem[03102] = 2; m50_mem[03103] = 052525;
    r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 052525 && !ctx.halt_requested,
          "144B function 1, 2 words at byte 0 of the 10B-byte file: P+1, A 0, PARA2 kept (M144S 01)");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 4, "144B inside the file: 75B gives byte 4");
    (void)nd100_call4(&ctx, &c, 062, 0, 0, fno, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 4, "144B inside the file: 62B gives 4 bytes, the file ends after the write");
    /* past the end: not measured from an ND-100 program, stops by name */
    if (e) e->current_position = 020;
    (void)nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(ctx.halt_requested, "144B function 1 past the end of the file: not measured, stops by name");
    (void)nd100_call4(&ctx, &c, 043, 0, 0, fno, 0);
    remove(path);

    /* COBOL's order (probe M144C, lane 2 boot 14, 2026-12-25), on "ZQ144C":DATA, new: 62B 0, 76B 2000B, 74B 0, then
     * 2000B words written twice from a buffer of k = k, and 74B 0 and 2000B words read back. On SINTRAN III: each write
     * P+1, A 0, PARA2 kept (75B 4000B then 10000B, 62B the same); the read P+1, A 0, PARA2 2000B, 75B 4000B, the words
     * as written. */
    snprintf(path, sizeof path, "%s/%s/ZQ144C.DATA", root, mon_config_get_current_user());
    f = fopen(path, "wb");
    check(f != NULL, "144B: the second empty test file is made");
    if (!f) return;
    fclose(f);
    check(nd100_open(&ctx, &c, "ZQ144C'", "DATA'", 2) == MON_SUCCESS && c.skip == 1, "144B: 50B access 2 opens ZQ144C");
    const uint16_t fc = (uint16_t)c.a;
    (void)nd100_call4(&ctx, &c, 076, 02000, 0, fc, 0);
    check(c.skip == 1 && !ctx.halt_requested, "144B M144C 03: 76B 2000B, the skip");
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fc, 0);
    for (size_t i = 0; i < 5; i++) m50_mem[03000 + i] = list[i];
    m50_mem[03001] = 04000;
    m50_mem[03101] = fc;
    for (uint16_t w = 0; w < 02000; w++) m50_mem[04000 + w] = w;
    m50_mem[03100] = 1; m50_mem[03102] = 02000;
    for (int k = 1; k <= 2; k++) {
        char what[120];
        m50_mem[03103] = 052525;
        r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
        snprintf(what, sizeof what, "144B M144C 0%d: 2000B words written, P+1, A 0, PARA2 kept", k + 3);
        check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 052525 && !ctx.halt_requested, what);
        (void)nd100_call4(&ctx, &c, 075, 0, 0, fc, 0);
        snprintf(what, sizeof what, "144B M144C 0%d: 75B gives byte %o", k + 3, k * 04000);
        check(c.skip == 1 && c.a == 0 && c.d == (uint16_t)(k * 04000), what);
        (void)nd100_call4(&ctx, &c, 062, 0, 0, fc, 0);
        snprintf(what, sizeof what, "144B M144C 0%d: 62B gives %o bytes", k + 3, k * 04000);
        check(c.skip == 1 && c.a == 0 && c.d == (uint16_t)(k * 04000), what);
    }
    (void)nd100_call4(&ctx, &c, 074, 0, 0, fc, 0);
    for (uint16_t w = 0; w < 02000; w++) m50_mem[04000 + w] = 07777;
    m50_mem[03100] = 0; m50_mem[03103] = 052525;
    r = nd100_call4(&ctx, &c, 0144, 03000, 0, 0, 0);
    check(r == MON_SUCCESS && c.skip == 0 && c.a == 0 && m50_mem[03103] == 02000 && !ctx.halt_requested &&
              m50_mem[04000] == 0 && m50_mem[04001] == 1 && m50_mem[05777] == 01777,
          "144B M144C 06: 2000B words read inside the file, PARA2 2000B, the words as written");
    (void)nd100_call4(&ctx, &c, 075, 0, 0, fc, 0);
    check(c.skip == 1 && c.a == 0 && c.d == 04000, "144B M144C 06: 75B gives byte 4000B");
    (void)nd100_call4(&ctx, &c, 043, 0, 0, fc, 0);
    remove(path);
}

/* 222B GetAddressArea from an ND-100 program, the follow-up the carve gives (silent lane, NDInsight ae4f7179):
 * back at P+1, D and T the caller's saved ZDREG and ZTREG, X kept; only A changes (the page count, SEGLE). The
 * page count is 200B on lane 2 (probe M222A, boot 8a, cases 01 and 02: A 200B, D T X as loaded). */
static void test_nd100_222B_follow_up(void) {
    MonContext ctx; MonNd100 c;
    printf("== 222B GetAddressArea, ND-100 form (carve) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    const MonResult r = nd100_call4(&ctx, &c, 0222, 0, 0111111, 0122222, 0133333);
    check(r == MON_SUCCESS && c.skip == 0 && !ctx.halt_requested && c.a == 0200 && c.d == 0111111 &&
              c.t == 0122222 && c.x == 0133333,
          "ND-100 222B: back at P+1, A 200B, D T X kept (M222A 02)");
    check(nd100_call4(&ctx, &c, 0222, 0, 0, 0, 0) == MON_SUCCESS && c.skip == 0 && c.a == 0200 && c.d == 0 &&
              c.t == 0 && c.x == 0,
          "ND-100 222B with all registers 0 (as SIMULA): A 200B, P+1 (M222A 01)");
}

/* 164B SaveSegment from an ND-100 program: DMAC-1915E's )9TSS on lane 2 saved segment 7 (S3DMAC) and came
 * back at P+1 with the registers as loaded (BUGS.md M181); sintranx has no S3DMAC, nothing is written. */
static void test_nd100_164B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 164B SaveSegment, ND-100 form (DMAC-1915E )9TSS on lane 2) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    m50_mem[0300] = 0301; m50_mem[0301] = 7;
    check(nd100_call4(&ctx, &c, 0164, 0300, 042323, 0, 0) == MON_SUCCESS && c.skip != 1 && !ctx.halt_requested &&
              c.a == 0300 && c.d == 042323 && c.t == 0 && c.x == 0 && m50_mem[0300] == 0301 && m50_mem[0301] == 7,
          "ND-100 164B segment 7: back at P+1, the registers as loaded, nothing written");
    m50_mem[0301] = 5;
    check(nd100_call4(&ctx, &c, 0164, 0300, 042323, 0, 0) == MON_ERROR && ctx.halt_requested,
          "ND-100 164B segment 5: not measured, stops by name");
}

static void test_nd100_217B_67B_325B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 217B, 67B, 325B, ND-100 forms (nd-lang MONLA) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);

    /* 217B: A the file number, D a buffer; skip, T dir<<8|user, X object, A D as loaded */
    char upath[1024], usaved[8192];
    size_t usaved_len = 0;
    snprintf(upath, sizeof upath, "%s/" MON_CONFIG_USER_FILE, root);
    FILE* uf = fopen(upath, "rb");
    if (uf) { usaved_len = fread(usaved, 1, sizeof usaved, uf); fclose(uf); }
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 3 }\n"
                    "] }\n");
    make_file("MONLA.MAC", 1);
    const int fno = mon_file_open("MONLA", "MAC", 1);
    check(fno >= 0100, "MONLA:MAC opens");
    unsigned di = 9, ui = 9, oi = 0;
    char why[200];
    check(fno >= 0100 && mon_file_indexes(fno, &di, &ui, &oi, why, sizeof why) == 0 && di == 0 && ui == 3,
          "its indexes: directory 0, user 3");
    check(nd100_call4(&ctx, &c, 0217, (uint16_t)fno, 0376, 033, 044) == MON_SUCCESS && c.skip == 1 &&
              c.t == 3 && c.x == (uint16_t)oi && c.a == (uint16_t)fno && c.d == 0376,
          "ND-100 217B an open file: skip, T directory and user index, X object index, A D as loaded (MONLA b)");
    check(nd100_call4(&ctx, &c, 0217, 0, 0376, 033, 044) == MON_ERROR && c.skip == 0 && c.a == 0132 &&
              c.t == 033 && c.x == 044 && !ctx.halt_requested, "ND-100 217B A 0: 132B at P+1, T X as loaded (MONLA c)");
    check(nd100_call4(&ctx, &c, 0217, 1, 0376, 033, 044) == MON_ERROR && c.skip == 0 && c.a == 0133,
          "ND-100 217B A 1: 133B at P+1 (MONLA d)");
    check(nd100_call4(&ctx, &c, 0217, 0177, 0376, 033, 044) == MON_ERROR && c.skip == 0 && c.a == 0132,
          "ND-100 217B a file number not open: 132B at P+1 (MONLA e)");

    /* 67B: T the device; skip with the free bytes in A, or the code in A at P+1 */
    check(nd100_call4(&ctx, &c, 067, 011, 022, 1, 044) == MON_SUCCESS && c.skip == 1 && c.a == 0270 &&
              c.d == 022 && c.t == 1 && c.x == 044, "ND-100 67B T 1: skip, A 270B, D T X as loaded (MONLA f, g, q)");
    check(nd100_call4(&ctx, &c, 067, 011, 022, 3, 044) == MON_SUCCESS && c.skip == 1 && c.a == 0200,
          "ND-100 67B T 3, the paper tape punch: skip, A 200B (MONLA j)");
    check(nd100_call4(&ctx, &c, 067, 011, 022, 0, 044) == MON_ERROR && c.skip == 0 && c.a == 0240 &&
              !ctx.halt_requested, "ND-100 67B T 0: 240B at P+1 (MONLA h)");
    check(nd100_call4(&ctx, &c, 067, 011, 022, 0177776, 044) == MON_ERROR && c.skip == 0 && c.a == 0240,
          "ND-100 67B T 177776B: 240B at P+1 (MONLA i)");
    check(nd100_call4(&ctx, &c, 067, 011, 022, (uint16_t)fno, 044) == MON_ERROR && ctx.halt_requested,
          "ND-100 67B T an open file number: not measured, stops by name (M115)");
    /* 77B is a terminal of the lane-2 pack (TERMINAL-STATUS, mon_session.c), nobody on it: 270B, as MONLA gave */
    check(nd100_call4(&ctx, &c, 067, 011, 022, 077, 044) == MON_SUCCESS && c.skip == 1 && c.a == 0270 &&
              !ctx.halt_requested,
          "ND-100 67B T 77B, a terminal nobody is on: skip, A 270B (MONLA, MQYA)");
    if (fno >= 0100) mon_file_close(fno);
    uf = fopen(upath, "wb");
    if (uf) { if (usaved_len) fwrite(usaved, 1, usaved_len, uf); fclose(uf); }

    /* 325B: A the mask; P+1, -1 gives 0 outside a job, a mask leaves A as loaded */
    MonSession* s = mon_session();
    s->batch_echo_mask = 0; s->mode_job_started = false;
    check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.skip == 0 && c.a == 0 &&
              c.d == 022 && c.t == 033 && c.x == 044, "ND-100 325B A -1: A 0 at P+1 (MONLA l)");
    check(nd100_call4(&ctx, &c, 0325, 5, 022, 033, 044) == MON_SUCCESS && c.skip == 0 && c.a == 5,
          "ND-100 325B A 5: A 5 at P+1 (MONLA m)");
    check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 0,
          "ND-100 325B A -1 after the 5: A 0 (MONLA n)");
    char mwhy[160] = "";
    check(nd100_call4(&ctx, &c, 0325, 0, 022, 033, 044) == MON_SUCCESS && c.a == 0,
          "ND-100 325B A 0: A 0 (MONLA o)");
    /* In a MODE job and after it (probe Q325 on lane 2 as SYSTEM, new-planc tools/image/nd100-probes/Q325.MAC and
     * lane2-commands/Q325.cmds, 2026-12-23). At @ first: -1 0, 5 5, -1 0. Then MODE Q325M,TERMINAL with the 5 set at
     * @ just before: the job ran, and in it -1 0, 5 5, -1 5. At @ after the job: -1 5, 5 5, -1 5. */
    check(nd100_call4(&ctx, &c, 0325, 5, 022, 033, 044) == MON_SUCCESS && c.a == 5,
          "ND-100 325B A 5 at @ (Q325)");
    make_file("Q325M.MODE", 1);
    const int qno = mon_file_open("Q325M", "MODE", 1);
    check(qno >= 0100, "Q325M:MODE opens");
    if (qno >= 0100 && mon_mode_begin(qno, 0, mwhy, sizeof mwhy) == 0)
    {
        check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.skip == 0 &&
                  c.a == 0,
              "ND-100 325B A -1 in a MODE job after 5 at @: A 0 (Q325 job 1)");
        check(nd100_call4(&ctx, &c, 0325, 5, 022, 033, 044) == MON_SUCCESS && c.a == 5,
              "ND-100 325B A 5 in the job: A 5 (Q325 job 2)");
        check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 5,
              "ND-100 325B A -1 in the job after the 5: A 5 (Q325 job 3)");
        mon_mode_escape();
    }
    else
    {
        check(false, "a MODE job begins on Q325M:MODE after 325B set 5 at @ (Q325)");
    }
    check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 5,
          "ND-100 325B A -1 at @ after the job: the job's 5 (Q325 after 1)");
    check(nd100_call4(&ctx, &c, 0325, 5, 022, 033, 044) == MON_SUCCESS && c.a == 5 &&
              nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 5,
          "ND-100 325B A 5 then -1 at @ after the job: 5 and 5 (Q325 after 2, 3)");
    check(nd100_call4(&ctx, &c, 0325, 3, 022, 033, 044) == MON_ERROR && ctx.halt_requested,
          "ND-100 325B a mask other than the job's at @ after a job: not measured, stops by name "
          "(M115)");
    /* A second job and the masks (probe Q325E on lane 2 as SYSTEM, new-planc lane2-commands/Q325E.cmds,
     * 2026-12-23): five MODE jobs one after another, each read -1 first, then set its mask, then -1. Every job read
     * 0 first, also after a job left 1 or 4. Masks 1 and 4 (and 5, Q325) were read back in the job and at @ after
     * it; 2, 10B and 20B gave A as loaded and then read 0, in the job and at @. The job's output, CC lines and
     * WHO-IS-ON echoed to the terminal, was the same with every mask. */
    static const uint16_t q325_set[] = {1u, 2u, 4u, 010u, 020u};
    static const uint16_t q325_kept[] = {1u, 0u, 4u, 0u, 0u};
    for (size_t i = 0; i < sizeof q325_set / sizeof q325_set[0]; i++) {
        const int qn = mon_file_open("Q325M", "MODE", 1);
        char qmsg[200];
        if (qn >= 0100 && mon_mode_begin(qn, 0, mwhy, sizeof mwhy) == 0) {
            const MonResult r1 = nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044);
            const uint16_t first = c.a;
            const MonResult r2 = nd100_call4(&ctx, &c, 0325, q325_set[i], 022, 033, 044);
            const uint16_t set = c.a;
            const MonResult r3 = nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044);
            const uint16_t again = c.a;
            snprintf(qmsg, sizeof qmsg, "ND-100 325B in MODE job %zu: -1 0, %o as loaded, -1 %o (got %o %o %o; Q325E)",
                     i + 1u, q325_set[i], q325_kept[i], first, set, again);
            check(r1 == MON_SUCCESS && r2 == MON_SUCCESS && r3 == MON_SUCCESS && first == 0u && set == q325_set[i] &&
                      again == q325_kept[i], qmsg);
            mon_mode_escape();
        } else {
            check(false, "a MODE job begins on Q325M:MODE after a job (Q325E)");
        }
        snprintf(qmsg, sizeof qmsg, "ND-100 325B -1 at @ after MODE job %zu: %o (Q325E)", i + 1u, q325_kept[i]);
        check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == q325_kept[i], qmsg);
    }
    {
        const int qn = mon_file_open("Q325M", "MODE", 1);
        if (qn >= 0100 && mon_mode_begin(qn, 0, mwhy, sizeof mwhy) == 0) {
            check(nd100_call4(&ctx, &c, 0325, 3, 022, 033, 044) == MON_ERROR && ctx.halt_requested,
                  "ND-100 325B mask 3 in a MODE job: not measured, stops by name (M115)");
            mon_mode_escape();
        }
    }
    s->batch_echo_mask = 0;
    s->mode_job_started = false;
}


/* 143B ExecutionInfo and 16B GetTerminalType from an ND-100 program of each kind (nd-lang probe MEXA on
 * lane 2, SYSTEM, D T X loaded 111111B 122222B 133333B; nd-lang docs/measurements/
 * execution-info-kinds-lane2-2026-12-19.md). */
static void test_nd100_143B_16B_kinds(void) {
    MonContext ctx; MonNd100 c;
    char why[200], msg[200];
    printf("== 143B and 16B by program kind (nd-lang MEXA) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    MonSession* s = mon_session();
    char upath[1024], usaved[8192];
    size_t usaved_len = 0;
    snprintf(upath, sizeof upath, "%s/" MON_CONFIG_USER_FILE, root);
    FILE* uf = fopen(upath, "rb");
    if (uf) { usaved_len = fread(usaved, 1, sizeof usaved, uf); fclose(uf); }
    write_user_list("{ \"users\": [\n"
                    "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                    "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 3 }\n"
                    "] }\n");
    unsigned di = 0, ui = 0;
    check(mon_config_get_user_index(mon_config_get_current_user(), &di, &ui), "the test user has an index");
    const uint16_t own = (uint16_t)((di << 8) | ui);

    /* At the terminal: 0, the terminal, the terminal, the index (as before). */
    check(nd100_call4(&ctx, &c, 0143, 0, 0111111, 0122222, 0133333) == MON_SUCCESS && c.skip == 0 && c.a == 0 &&
              c.d == s->terminal_no && c.t == s->terminal_no && c.x == own,
          "ND-100 143B at the terminal: A 0, D T the terminal, X the index");

    /* An RT program: A 3, D T X as loaded; 16B of device 0 is 33B, of device 1 the type. */
    MonRtProgram rt;
    memset(&rt, 0, sizeof rt);
    snprintf(rt.name, sizeof rt.name, "MEXA");
    snprintf(rt.started_by, sizeof rt.started_by, "SYSTEM");
    MonRtProgram* const rt_before = s->rt_program;
    s->rt_program = &rt;
    check(nd100_call4(&ctx, &c, 0143, 0, 0111111, 0122222, 0133333) == MON_SUCCESS && c.skip == 0 && c.a == 3 &&
              c.d == 0111111 && c.t == 0122222 && c.x == 0133333,
          "ND-100 143B in an RT program: A 3 at P+1, D T X as loaded (MEXA RT)");
    check(nd100_call4(&ctx, &c, 016, 0, 0, 0, 0) == MON_ERROR && c.skip == 0 && c.a == 033,
          "ND-100 16B of device 0 in an RT program: 33B at P+1 (MEXA RT)");
    check(nd100_call4(&ctx, &c, 016, 0, 0, 1, 0) == MON_SUCCESS && c.skip == 1,
          "ND-100 16B of device 1 in an RT program: skip (MEXA RT)");
    s->rt_program = rt_before;

    /* A MODE job with the terminal as output: A 2, T the mode file's number, D the terminal, X the index;
     * 16B of devices 0 and 1 as at the terminal. */
    make_file("MEXJ.MODE", 1);
    const int fno = mon_file_open("MEXJ", "MODE", 1);
    check(fno >= 0100, "MEXJ:MODE opens");
    if (fno >= 0100 && mon_mode_begin(fno, 0, why, sizeof why) == 0) {
        const MonResult r = nd100_call4(&ctx, &c, 0143, 0, 0111111, 0122222, 0133333);
        snprintf(msg, sizeof msg, "ND-100 143B in a MODE job: A 2, T the file %o, D the terminal, X the index "
                 "(got A %o D %o T %o X %o; MEXA mode)", (unsigned)fno, c.a, c.d, c.t, c.x);
        check(r == MON_SUCCESS && c.skip == 0 && c.a == 2 && c.t == (uint16_t)fno && c.d == s->terminal_no &&
                  c.x == own, msg);
        check(nd100_call4(&ctx, &c, 016, 0, 0, 0, 0) == MON_SUCCESS && c.skip == 1,
              "ND-100 16B of device 0 in a MODE job: skip (MEXA mode)");
        mon_mode_escape();
    } else {
        check(false, "a MODE job begins on MEXJ:MODE");
    }
    /* A MODE job with a file as output: A 2, T the mode file, D the output file (MEXA, MODE MJOB:MODE,MOUT:SYMB,:
     * 2 102B 101B 0). */
    make_file("MEXO.SYMB", 1);
    const int ono = mon_file_open("MEXO", "SYMB", 1);
    check(ono >= 0100, "MEXO:SYMB opens");
    if (fno >= 0100 && ono >= 0100 && mon_mode_begin(fno, ono, why, sizeof why) == 0) {
        const MonResult r = nd100_call4(&ctx, &c, 0143, 0, 0111111, 0122222, 0133333);
        snprintf(msg, sizeof msg, "ND-100 143B in a MODE job with a file as output: A 2, T %o, D %o (got A %o D %o "
                 "T %o X %o; MEXA)", (unsigned)fno, (unsigned)ono, c.a, c.d, c.t, c.x);
        check(r == MON_SUCCESS && c.a == 2 && c.t == (uint16_t)fno && c.d == (uint16_t)ono && c.x == own, msg);
        mon_mode_escape();
    } else {
        check(false, "a MODE job begins on MEXJ:MODE with MEXO:SYMB as output");
    }
    /* A batch job, input file fno, output file ono: 16B of devices 0 and 1 is 240B; 143B A 1, T the input, D the
     * output (MEXA batch: 1 102B 101B 0). */
    static uint8_t btext[] = "@ENTER SYSTEM,,,\r@PMEXA\r";
    if (fno >= 0100 && ono >= 0100 && mon_mode_begin_batch(btext, sizeof btext - 1u, 17u, fno, ono) == 0) {
        /* 325B in a batch job (probe Q325E, batch file lane2-commands/Q325B.BATC on lane 2): -1 0, 4 as loaded, then
         * -1 0: the 4 is not kept, as it is in a MODE job. */
        check(nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 0 &&
                  nd100_call4(&ctx, &c, 0325, 4, 022, 033, 044) == MON_SUCCESS && c.a == 4 &&
                  nd100_call4(&ctx, &c, 0325, 0177777, 022, 033, 044) == MON_SUCCESS && c.a == 0,
              "ND-100 325B in a batch job: -1 0, 4 4, -1 0 (Q325E batch)");
        check(nd100_call4(&ctx, &c, 016, 0, 0, 0, 0) == MON_ERROR && c.skip == 0 && c.a == 0240,
              "ND-100 16B of device 0 in a batch job: 240B at P+1 (MEXA batch)");
        check(nd100_call4(&ctx, &c, 016, 0, 0, 1, 0) == MON_ERROR && c.skip == 0 && c.a == 0240,
              "ND-100 16B of device 1 in a batch job: 240B at P+1 (MEXA batch)");
        const MonResult r = nd100_call4(&ctx, &c, 0143, 0, 0111111, 0122222, 0133333);
        snprintf(msg, sizeof msg, "ND-100 143B in a batch job: A 1, T the input %o, D the output %o (got A %o D %o "
                 "T %o X %o; MEXA batch)", (unsigned)fno, (unsigned)ono, c.a, c.d, c.t, c.x);
        check(r == MON_SUCCESS && c.a == 1 && c.t == (uint16_t)fno && c.d == (uint16_t)ono && c.x == own, msg);
        mon_mode_escape();
    } else {
        check(false, "a batch job begins");
    }
    if (ono >= 0100) mon_file_close(ono);
    if (fno >= 0100) mon_file_close(fno);
    s->mode_job_started = false;
    uf = fopen(upath, "wb");
    if (uf) { if (usaved_len) fwrite(usaved, 1, usaved_len, uf); fclose(uf); }
}
/* 315B LAMUFunction from an ND-100 program (nd-lang probes MONLB and MONLC on lane 2, no LAMU defined;
 * nd-lang docs/measurements/moncall-315b-nd100-2026-12-11.md; BUGS.md M116). A the list at 0300 of the
 * addresses 0310-0313 of Func, Para2, Para3, Para4. */
static MonResult lamu_call(MonContext* ctx, MonNd100* c, uint16_t fn, uint16_t p2, uint16_t p3, uint16_t p4) {
    m50_mem[0300] = 0310; m50_mem[0301] = 0311; m50_mem[0302] = 0312; m50_mem[0303] = 0313;
    m50_mem[0310] = fn; m50_mem[0311] = p2; m50_mem[0312] = p3; m50_mem[0313] = p4;
    return nd100_call4(ctx, c, 0315, 0300, 022, 033, 044);
}

static void test_nd100_315B(void) {
    MonContext ctx; MonNd100 c;
    printf("== 315B, ND-100 form (nd-lang MONLB, MONLC) ==\n");
    memset(m50_mem, 0, sizeof m50_mem);
    /* MONLB and MONLC ran as SYSTEM, a background program */
    MonSession* ses = mon_session();
    MonRtProgram* const old_rt = ses->rt_program;
    char saved_user[sizeof ses->user];
    memcpy(saved_user, ses->user, sizeof saved_user);
    ses->rt_program = NULL;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    static const struct { uint16_t fn, p2, p3, p4, code; const char* what;
    } rows[] = {
        {0, 0, 0, 0, 0174, "function 0: 174B (MONLB f)"},
        {013, 1, 0, 0, 0174, "function 13B: 174B (MONLC m)"},
        {0177777, 0, 0, 0, 0174, "function 177777B: 174B (MONLB a)"},
        {010, 1, 0, 0, 0300, "function 10B LAMU 1: 300B not defined (MONLC b)"},
        {010, 2, 0, 0, 0300, "function 10B LAMU 2: 300B (MONLC c)"},
        {010, 0, 0, 0, 0271, "function 10B LAMU 0: 271B (MONLC a)"},
        {3, 1, 0, 0, 0300, "function 3 LAMU 1: 300B (MONLC i)"},
        {2, 1, 0, 0, 0300, "function 2 LAMU 1: 300B (MONLC o)"},
        {4, 0, 0, 0, 0271, "function 4 LAMU 0: 271B (MONLB c)"},
        {4, 0400, 0, 0, 0271, "function 4 LAMU 400B: 271B (MONLC g)"},
        {4, 1, 0, 0, 0276, "function 4 LAMU 1: 276B not connected (MONLB d)"},
        {4, 1, 1, 1, 0274, "function 4 LAMU 1, 1, 1: 274B (MONLC p)"},
        /* nd-lang probe M2LA on lane 2, SYSTEM, 2026-12-23: the form OR-MAIN-EN-C00 uses in round 52 */
        {4, 0133, 0, 036153, 0271,
         "function 4 LAMU 133B, 0, 36153B: 271B (M2LA a, OR-MAIN-EN-C00)"},
        {4, 0133, 0, 0, 0271, "function 4 LAMU 133B: 271B (M2LA b)"},
        {4, 0133, 1, 036153, 0274, "function 4 LAMU 133B, 1, 36153B: 274B (M2LA c)"},
        {4, 3, 0, 0, 0276, "function 4 LAMU 3: 276B not connected (M2LA d)"},
        {011, 0, 0, 0, 0277, "function 11B: 277B (MONLC k)"},
        /* The other MONLB/MONLC rows of the YAML (moncall-315b-nd100-2026-12-11.md), built and not tested until
         * 2026-12-27 */
        {0177, 1, 0, 0, 0174, "function 177B: 174B (MONLB, MONLC)"},
        {7, 1, 0, 0, 0300, "function 7 LAMU 1: 300B (MONLB, MONLC)"},
        {3, 0, 0, 0, 0271, "function 3 LAMU 0: 271B (MONLB, MONLC)"},
        {7, 0, 0, 0, 0271, "function 7 LAMU 0: 271B (MONLB, MONLC)"},
        {4, 077, 0, 0, 0271, "function 4 LAMU 77B: 271B (MONLB, MONLC)"},
        {4, 0377, 0, 0, 0271, "function 4 LAMU 377B: 271B (MONLB, MONLC)"},
        {4, 2, 0, 0, 0276, "function 4 LAMU 2: 276B (MONLB, MONLC)"},
        {012, 0, 0, 0, 0277, "function 12B: 277B (MONLB, MONLC)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char w[160];
        snprintf(w, sizeof w, "ND-100 315B %s, at P+1, D T X and the cells as loaded", rows[i].what);
        check(lamu_call(&ctx, &c, rows[i].fn, rows[i].p2, rows[i].p3, rows[i].p4) == MON_ERROR && c.skip == 0 &&
                  c.a == rows[i].code && c.d == 022 && c.t == 033 && c.x == 044 && m50_mem[0310] == rows[i].fn &&
                  m50_mem[0311] == rows[i].p2 && !ctx.halt_requested, w);
    }
    check(lamu_call(&ctx, &c, 4, 0177777, 0, 0) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.d == 022,
          "ND-100 315B function 4 LAMU 177777B: skip, A 0 (MONLC h)");
    check(lamu_call(&ctx, &c, 4, 4, 0, 0) == MON_ERROR && ctx.halt_requested,
          "ND-100 315B function 4 LAMU 4: not measured, stops by name (M116)");
    check(lamu_call(&ctx, &c, 1, 1, 0, 0) == MON_ERROR && ctx.halt_requested,
          "ND-100 315B function 1 (create): not built, stops by name (M116)");

    /* User TCP-IP, an ordinary user made with CREATE-USER by SYSTEM on lane 2 (nd-lang
     * lane2-commands/MT51.cmds, probes MONLF and MONLE, docs/measurements/monb5-2026-12-14.md):
     * function 12B gave 25B at P+1, D T X and the cells as loaded, for every Para set tried. */
    (void)snprintf(ses->user, sizeof ses->user, "%s", "TCP-IP");
    static const uint16_t tcp_rows[][3] = { {0, 0, 0}, {0, 6, 0272}, {0, 1, 0100} };
    for (size_t i = 0; i < sizeof tcp_rows / sizeof tcp_rows[0]; i++) {
        char w[160];
        snprintf(w, sizeof w, "ND-100 315B function 12B %oB %oB %oB as TCP-IP: 25B at P+1 (MONLF, MONLE)",
                 (unsigned)tcp_rows[i][0], (unsigned)tcp_rows[i][1], (unsigned)tcp_rows[i][2]);
        check(lamu_call(&ctx, &c, 012, tcp_rows[i][0], tcp_rows[i][1], tcp_rows[i][2]) == MON_ERROR && c.skip == 0 &&
                  c.a == 025 && c.d == 022 && c.t == 033 && c.x == 044 && m50_mem[0312] == tcp_rows[i][1] &&
                  m50_mem[0313] == tcp_rows[i][2] && !ctx.halt_requested, w);
    }
    check(lamu_call(&ctx, &c, 011, 0, 0, 0) == MON_ERROR && ctx.halt_requested,
          "ND-100 315B function 11B as TCP-IP: not measured for that user, stops by name (M116)");
    check(lamu_call(&ctx, &c, 010, 1, 0, 0) == MON_ERROR && c.a == 0300 && !ctx.halt_requested,
          "ND-100 315B function 10B as TCP-IP: no user check (carve), 300B as for SYSTEM");
    memcpy(ses->user, saved_user, sizeof saved_user);
    ses->rt_program = old_rt;
}


/* D8: mon_wait_time is one host wait for the whole time, ended early only by a wake. */
struct wake_case { volatile int flag; int use_wake; };
static void* wake_case_thread(void* arg) {
    struct wake_case* w = arg;
    struct timespec d = {0, 100 * 1000000L};
    nanosleep(&d, NULL);
    if (w->use_wake) mon_wait_stop(&w->flag, 1);
    else __atomic_store_n(&w->flag, 1, __ATOMIC_RELEASE);
    return NULL;
}
static int64_t wake_case_ms(struct wake_case* w, int64_t timeout_ms, MonWaitResult* r) {
    pthread_t th;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pthread_create(&th, NULL, wake_case_thread, w);
    *r = mon_wait_time((void*)&w->flag, 0, timeout_ms);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    pthread_join(th, NULL);
    return (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
}
static void test_wait_time_wake(void) {
    MonWaitResult r;
    struct wake_case a = {0, 1};
    int64_t ms = wake_case_ms(&a, 10000, &r);
    check(r == MON_WAIT_ABORTED && ms >= 90 && ms < 2000, "mon_wait_stop ends a 10 s wait at once, ABORTED");
    /* A flag set with no wake is not polled: the one wait runs to its end. */
    struct wake_case b = {0, 0};
    ms = wake_case_ms(&b, 600, &r);
    /* At its end it looks at the flag first: ABORTED. */
    check(r == MON_WAIT_ABORTED && ms >= 590,
          "a stop flag set with no wake: the wait runs its whole time (no polling), then ABORTED");
    struct wake_case c = {1, 0};
    check(mon_wait_time((void*)&c.flag, 0, 10000) == MON_WAIT_ABORTED, "a flag already set: ABORTED at once");
    check(mon_wait_time(NULL, 0, 50) == MON_WAIT_TIMEOUT, "no flag: TIMEOUT after the time");
}


/* C5: a console that turns typed letters into capitals itself hears of each change of 52B bit 0 and
 * of the escape character (ConsoleIO.capitals_changed), and turns bytes with mon_capital_when_typed. */
static int  s_caps_calls;
static bool s_caps_on;
static uint8_t s_caps_escape;
static void caps_changed(void* ctx, bool on, uint8_t escape) {
    (void)ctx;
    s_caps_calls++;
    s_caps_on = on;
    s_caps_escape = escape;
}
static void test_capitals_changed(void) {
    MonSession* s = mon_session();
    ConsoleIO* before = s->console;
    const int32_t mode_before = mon_get_terminal_mode(1);
    ConsoleIO con;
    memset(&con, 0, sizeof con);
    con.converts_when_typed = true;
    con.capitals_changed = caps_changed;
    s->console = &con;
    s_caps_calls = 0;
    mon_set_terminal_mode(1, 1);
    check(s_caps_calls == 1 && s_caps_on && s_caps_escape == 033u, "52B bit 0 set: the console hears on, escape 33B");
    mon_set_terminal_mode(1, 0);
    check(s_caps_calls == 2 && !s_caps_on, "52B bit 0 cleared: the console hears off");
    mon_set_terminal_mode(2, 1);
    check(s_caps_calls == 2, "another device: not the own terminal, no call");
    check(mon_capital_when_typed(0141u, true, 033u, false) == 0101u, "a typed a becomes A");
    check(mon_capital_when_typed(0141u, false, 033u, false) == 0141u, "capitals off: a stays a");
    check(mon_capital_when_typed(0176u, true, 033u, false) == 0176u, "176B is not turned");
    check(mon_capital_when_typed(0141u, true, 0141u, false) == 0141u, "the escape character is not turned");
    check(mon_capital_when_typed(0341u, true, 033u, true) == 0101u, "even parity: typed 341B read 101B (GTCL)");
    s->console = before;
    mon_set_terminal_mode(1, mode_before);
}

/* 111B SetClock from an ND-500 program: the worker UPDAT (025-S3IRPIT 041147B) through mon_clock_set.
 * Minute, hour, day, month, year at 0x300 + 8 * i. */
static MonResult set_clock_call(MonContext* ctx, uint32_t mi, uint32_t h, uint32_t d, uint32_t mo, uint32_t y) {
    const uint32_t v[5] = {mi, h, d, mo, y};
    init_ctx(ctx);
    ctx->session = mon_session();
    memset(mock_mem, 0, 0x800);
    ctx->mon_number = 0111;
    ctx->arg_count = 5;
    for (uint32_t i = 0; i < 5u; i++) {
        ctx->arg_addresses[i] = 0x300u + 8u * i;
        mock_write_word(NULL, 0x300u + 8u * i, v[i]);
    }
    return mon_dispatch(ctx);
}

static void test_111B_set_clock(void) {
    MonContext ctx;
    struct tm r;
    printf("== 111B SetClock (UPDAT carve) ==\n");
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    MonResult res = set_clock_call(&ctx, 30, 14, 5, 6, 1990);
    check(res == MON_SUCCESS && !ctx.halt_requested && mon_date_host_to_sintran(mon_clock_now(), &r) != NULL &&
              r.tm_year == 90 && r.tm_mon == 5 && r.tm_mday == 5 && r.tm_hour == 14 && r.tm_min == 30 && r.tm_sec == 0,
          "111B 14.30 5 June 1990: the clock reads it, seconds 0");
    (void)set_clock_call(&ctx, 61, 14, 5, 6, 1990);
    check(ctx.halt_requested && mon_date_host_to_sintran(mon_clock_now(), &r) != NULL && r.tm_min == 30,
          "111B minute 61: the program stops (manual), the clock as it was");
    res = set_clock_call(&ctx, 0, 0, 30, 6, 1990);
    check(res == MON_SUCCESS && !ctx.halt_requested && mon_date_host_to_sintran(mon_clock_now(), &r) != NULL &&
              r.tm_mon == 5 && r.tm_mday == 30,
          "111B 30 June 1990: the month length from MNTH1, taken");
    (void)set_clock_call(&ctx, 0, 0, 31, 6, 1990);
    check(ctx.halt_requested && mon_date_host_to_sintran(mon_clock_now(), &r) != NULL && r.tm_mday == 30,
          "111B 31 June: an illegal value, the program stops, the clock as it was");
    mon_clock_clear_deterministic();
    mon_clock_set_offset_zero();
}

/* MON 206B TerminationHandling from an ND-100 background program (nd-lang probe MB8B, lane 2, SYSTEM,
 * docs/measurements/monb8-2026-12-14.md section 2): A the list (EnDisFlag, Flag); every case came back at P+1
 * with A 174B (ILLEGAL PARAMETER), D T X as loaded, nothing printed. ADA-INST-DD-A00 stopped here. */
static void test_nd100_206B_background(void) {
    MonContext ctx;
    MonNd100 c;
    MonSession* ses = mon_session();
    MonRtProgram* const old_rt = ses->rt_program;
    ses->rt_program = NULL;   /* MB8B ran as a background program */
    static const uint16_t cases[][2] = { {1, 1}, {1, 2}, {1, 0}, {0, 0}, {0, 1}, {0, 2}, {1, 3} };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        m50_mem[0100] = 0102; m50_mem[0101] = 0103; m50_mem[0102] = cases[k][0]; m50_mem[0103] = cases[k][1];
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 0100; c.d = 022; c.t = 033; c.x = 044;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0206;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0174 && c.d == 022 && c.t == 033 && c.x == 044,
              "MB8B: ND-100 206B from a background program: P+1, A 174B, D T X as loaded");
    }
    /* After DEFINE-TERMINATION-HANDLING,B,LIST-FILES HELLO (nd-lang command file TRM2,
     * docs/measurements/termination-handling-lane2-2026-12-20.md): A 0 for every Flag but 0, which is 174B;
     * EnDisFlag 1 sets the Flag's bits of FLBGTERM, 0 clears them */
    static const uint16_t after_a[] = {0, 0, 0174, 0174, 0, 0, 0};
    static const uint16_t after_bits[] = {1, 3, 3, 3, 2, 0, 3};
    mon_system()->term_count = 1;
    ses->bg_term = 0;
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        m50_mem[0100] = 0102; m50_mem[0101] = 0103; m50_mem[0102] = cases[k][0]; m50_mem[0103] = cases[k][1];
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 0100; c.d = 022; c.t = 033; c.x = 044;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0206;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(!ctx.halt_requested && c.skip == 0 && c.a == after_a[k] && c.d == 022 && c.t == 033 && c.x == 044 &&
                  ses->bg_term == after_bits[k],
              "TRM2: ND-100 206B with a termination defined: P+1, A as measured, the flags set and cleared");
    }
    mon_system()->term_count = 0;
    ses->bg_term = 0;
    ses->rt_program = old_rt;
}

/* MON 206B TerminationHandling from an ND-100 RT program (nd-lang probe MB8B started with RT, lane 2, commands
 * MB9A, docs/measurements/monb9-2026-12-14.md section 1): Flag above 0 is 174B; Flag 0 with EnDisFlag 0 clears
 * FLRTTERM and gives A 0; Flag 0 with EnDisFlag 1 is 174B (RTTERM 0); always P+1, D T X as loaded, nothing
 * printed. NPL RP-P2-MONCALLS.NPL EDTRM 102146B-102171B. */
static void test_nd100_206B_rt(void) {
    MonContext ctx;
    MonNd100 c;
    MonSession* ses = mon_session();
    MonRtProgram* const old_rt = ses->rt_program;
    MonRtProgram rt;
    memset(&rt, 0, sizeof rt);
    rt.term_handling = 1;
    ses->rt_program = &rt;
    static const uint16_t cases[][3] = { {1, 1, 0174}, {1, 2, 0174}, {1, 0, 0174}, {0, 0, 0},
                                         {0, 1, 0174}, {0, 2, 0174}, {1, 3, 0174} };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        m50_mem[0100] = 0102; m50_mem[0101] = 0103; m50_mem[0102] = cases[k][0]; m50_mem[0103] = cases[k][1];
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 0100; c.d = 022; c.t = 033; c.x = 044;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0206;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(!ctx.halt_requested && c.skip == 0 && c.a == cases[k][2] && c.d == 022 && c.t == 033 && c.x == 044,
              "MB9A: ND-100 206B from an RT program: P+1, A as lane 2 gave it, D T X as loaded");
        if (k == 3) {
            check(rt.term_handling == 0, "MB9A: 206B EnDisFlag 0 Flag 0 from an RT program clears FLRTTERM");
        }
    }
    ses->rt_program = old_rt;
}

/* MON 245B GetNameEntry from an ND-100 program (nd-lang probes MB9B, MB9C, MB9D, lane 2, SYSTEM,
 * docs/measurements/monb9-2026-12-14.md section 3): T the name index, X a 14-word buffer, A D T X as loaded after
 * the call. 1B to 22B: skip, 14 words of 0. 24B to 37B, 40B, 77B, 100B, 177B, 400B, 1000B, 4000B, 40000B, 60000B,
 * 70000B: P+1, A 174B, the buffer not written. Index 0 (INST-BASY-I05's call) and 100000B gave lane 2's disc entry
 * DISC-75MB-1: what sintranx's pack answers is the owner's decision, so it stops by name (BUGS M153), as do 23B,
 * the unmeasured indexes and 10000B, 20000B, 77776B, 77777B, 177777B (skip with words that are not a name entry). */
/* The main directory as a host gives it for 245B's index 0: on gnaen_device, unit gnaen_unit. */
static char gnaen_device[32];
static int gnaen_unit;
static uint32_t gnaen_size =
    36945u; /* the size the host sets for the main directory: lane 2's 110121B */
static int gnaen_dir_count(void* ctx) { (void)ctx; return 1; }
static int gnaen_dir_entry(void* ctx, int i, MonDirectoryInfo* out) {
    (void)ctx;
    if (i != 0) return -1;
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, "%s", "PACK-ONE");
    snprintf(out->device, sizeof out->device, "%s", gnaen_device);
    out->unit = gnaen_unit;
    out->size_pages = gnaen_size;
    out->is_main = out->is_default = true;
    return 0;
}

/* 245B name index t with the main directory on device/unit: 1 and the 14 words when it skipped, 0 when it stopped
 * by name, -1 for anything else. */
static int gnaen_call(uint16_t t, const char* device, int unit, uint16_t words[14]) {
    static MonDirectoryHost fake;
    const MonHostServices old = *mon_host_services();
    MonHostServices h = old;
    fake = *mon_host_files_builtin();
    fake.dir_count = gnaen_dir_count;
    fake.dir_entry = gnaen_dir_entry;
    snprintf(gnaen_device, sizeof gnaen_device, "%s", device);
    gnaen_unit = unit;
    h.directories = &fake;
    mon_host_services_set(&h);
    MonContext ctx;
    MonNd100 c;
    for (int w = 0; w < 14; w++) m50_mem[0200 + w] = 052525;
    memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
    c.a = 011; c.d = 022; c.t = t; c.x = 0200;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0245;
    (void)mon_nd100_dispatch(&ctx, &c);
    mon_host_services_set(&old);
    for (int w = 0; w < 14; w++) words[w] = m50_mem[0200 + w];
    if (ctx.halt_requested) return 0;
    return (c.skip == 1 && c.a == 011 && c.d == 022 && c.t == t && c.x == 0200) ? 1 : -1;
}

/* 16B and 17B from an ND-100 program on its own terminal (T 1): the whole 16-bit type word is kept and given back,
 * and D T X come back as loaded (nd-lang probe MR16, each register stored alone, lane 2 console 2026-12-23,
 * WSL ~/laneB-keep/qmr16: 16B on a fresh boot A 0; after 17B 135B A 135B; after 17B 166135B A 166135B; after
 * 17B 0 A 0; every time the skip, D 1111 T 1 X 3333). */
static MonResult nd100_tt(MonContext* ctx, MonNd100* c, uint32_t mon, uint16_t a) {
    memset(c, 0, sizeof *c);
    c->read_word = m50_read; c->write_word = m50_write; c->skip = -1;
    c->a = a; c->d = 01111; c->t = 1; c->x = 03333;
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    return mon_nd100_dispatch(ctx, c);
}

static void test_nd100_16B_17B_regs(void) {
    MonContext ctx; MonNd100 c;
    printf("== 16B / 17B, ND-100 form, own terminal (probe MR16) ==\n");
    static const uint16_t types[3] = {0135u, 0166135u, 0u};
    int ok = 1;
    for (unsigned i = 0; i < 3u; i++) {
        ok &= nd100_tt(&ctx, &c, 017, types[i]) == MON_SUCCESS && c.skip == 1;
        ok &= nd100_tt(&ctx, &c, 016, 0) == MON_SUCCESS && c.skip == 1 && c.a == types[i] && c.d == 01111 &&
              c.t == 1 && c.x == 03333;
    }
    check(ok, "ND-100 17B then 16B: the whole type word back (135B, 166135B, 0), skip, D T X as loaded (MR16)");
}

static void test_nd100_245B(void) {
    /* 23B: nd-lang probe MB9E (lane 2, SYSTEM, test-system round 28): skip with 14 words of 0, as 22B.
     * 5, 6, 7 and 12B to 17B: nd-lang probe M2NE (lane 2, SYSTEM, 2026-12-22), the indexes INST-BASY-I05 asks
     * for that MB9B and MB9C did not: skip with 14 words of 0, A D T as loaded, each one */
    static const uint16_t zero_idx[] = {1,   2,   3,   4,   5,   6,   7,   010, 011, 012,
                                        013, 014, 015, 016, 017, 020, 021, 022, 023};
    static const uint16_t bad_idx[] = { 024, 030, 034, 036, 037, 040, 077, 0100, 0177, 0400, 01000, 04000,
                                        040000, 060000, 070000 };
    static const uint16_t stop_idx[] = { 025, 010000, 020000, 077776, 077777, 0177777 };
    MonContext ctx;
    MonNd100 c;
    for (size_t k = 0; k < sizeof zero_idx / sizeof zero_idx[0]; k++) {
        for (int w = 0; w < 14; w++) m50_mem[0200 + w] = 052525;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 011; c.d = 022; c.t = zero_idx[k]; c.x = 0200;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0245;
        (void)mon_nd100_dispatch(&ctx, &c);
        int zeros = 1;
        for (int w = 0; w < 14; w++) zeros &= (m50_mem[0200 + w] == 0);
        check(!ctx.halt_requested && c.skip == 1 && c.a == 011 && c.d == 022 &&
                  c.t == zero_idx[k] && c.x == 0200 && zeros,
              "MB9B/MB9C/MB9D/MB9E/M2NE: ND-100 245B name index 1B to 23B: skip, 14 words of 0, A "
              "D T X as loaded");
    }
    for (size_t k = 0; k < sizeof bad_idx / sizeof bad_idx[0]; k++) {
        for (int w = 0; w < 14; w++) m50_mem[0200 + w] = 052525;
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 011; c.d = 022; c.t = bad_idx[k]; c.x = 0200;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0245;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0174 && c.d == 022 && c.t == bad_idx[k] && c.x == 0200 &&
              m50_mem[0200] == 052525 && m50_mem[0215] == 052525,
              "MB9C/MB9D: ND-100 245B name index past the table: P+1, A 174B, the buffer not written");
    }
    for (size_t k = 0; k < sizeof stop_idx / sizeof stop_idx[0]; k++) {
        memset(&c, 0, sizeof c); c.read_word = m50_read; c.write_word = m50_write; c.skip = -1;
        c.a = 011; c.d = 022; c.t = stop_idx[k]; c.x = 0200;
        memset(&ctx, 0, sizeof ctx); ctx.mon_number = 0245;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(ctx.halt_requested, "MB9B/MB9D: ND-100 245B name index unmeasured or odd: stops by name");
    }
    /* Index 0 and 100000B: the main directory's drive (the host's directory 0, which sintranx takes from the root's
     * PACK.json, ndmonlib BUGS M153). On lane 2's DISC-75MB-1 unit 0: its entry as MB9B gave it. */
    static const uint16_t lane2[14] = { 042111, 051503, 026467, 032515, 041055, 030447, 0, 0, 0, 0110121, 01000,
                                        02001, 030346, 0515 };
    uint16_t got[14];
    check(gnaen_call(0, "DISC-75MB-1", 0, got) == 1 && memcmp(got, lane2, sizeof lane2) == 0,
          "MB9B: ND-100 245B name index 0, main pack DISC-75MB-1 unit 0: skip with lane 2's entry");
    check(gnaen_call(0100000, "DISC-75MB-1", 0, got) == 1 && memcmp(got, lane2, sizeof lane2) == 0,
          "MB9B: ND-100 245B name index 100000B: the words of index 0");
    /* Another drive or unit, or a host that names no drive (the built-in): not measured, stops by name. */
    check(gnaen_call(0, "DISC-75MB-2", 0, got) == 0 && got[0] == 052525,
          "ND-100 245B name index 0 on another drive: stops by name, buffer not written");
    check(gnaen_call(0, "DISC-75MB-1", 1, got) == 0, "ND-100 245B name index 0 on unit 1: stops by name");
    check(gnaen_call(0, "", 0, got) == 0, "ND-100 245B name index 0, no drive named: stops by name");
    /* The capacity (words 8 and 9) is the size the host sets for the main directory, the same number
     * DIRECTORY-STATISTICS prints after OUT OF (the owner's decision 2026-12-21, BUGS M174). At the edges: none set
     * (0) and one above MON_DIRECTORY_MAX_PAGES stop by name; the largest gives 37777B 177777B. */
    gnaen_size = MON_DIRECTORY_MAX_PAGES;
    check(gnaen_call(0, "DISC-75MB-1", 0, got) == 1 && got[8] == 037777 && got[9] == 0177777 &&
              got[10] == 01000,
          "ND-100 245B name index 0, the largest size: words 8 and 9 hold 2^30 - 1");
    gnaen_size = MON_DIRECTORY_MAX_PAGES + 1u;
    check(gnaen_call(0, "DISC-75MB-1", 0, got) == 0,
          "ND-100 245B name index 0, a size above the largest: stops");
    gnaen_size = 0u;
    check(gnaen_call(0, "DISC-75MB-1", 0, got) == 0,
          "ND-100 245B name index 0, no size set: stops by name");
    gnaen_size = 36945u;
}

int main(void) {
    test_capitals_changed();
    test_wait_time_wake();
    printf("MON handler integration tests\n\n");
    setup();
    test_111B_set_clock();

    test_session_holds_files_and_user();
    test_terminal_numbers_nd500();
    test_output_to_other_terminals();
    test_open_with_nd500_number();
    test_line_gone_gives_316B();
    test_typed_ahead_line_read_with_503B_tables();
    test_dvio_511B_sets_terminal_tables();
    test_reads_wait_outside();
    test_getownrtaddress_30B_nd100();
    test_getownrtaddress_30B_nd500();
    test_getrtdescr_27B_copies_kept_words();
    test_halt_reason_is_copied();
    test_quoted_create_over_existing_reports_076B();
    test_unquoted_missing_reports_056B();
    test_open_stop_names_file_and_check();
    test_412B_flagged_file();
    test_quoted_create_of_absent_file_succeeds();
    test_outbt_writes_survive_close_truncation();
    test_62B_after_sequential_write_open();
    test_m18c_76B_size_0_1B_access_3();
    test_inbt_past_the_end_reports_003B();
    test_inbt_on_write_open_reports_124B();
    test_outbt_to_device_5();
    test_outstring_162B_as_sintran();
    test_outmessage_32B_keeps_trailing_spaces();
    test_out8_22B_24B_as_sintran();
    test_reserve_122B_as_sintran();
    test_inbufferstate_313B_slots();
    test_clearinbuffer_13B_empties();
    test_clearinbuffer_13B_keeps_a_script();
    test_50B_colon_own_directory();
    test_236B_set_permanent_open();
    test_nd100_251B_copy_page();
    test_nd100_272B_delete_page();
    test_nd100_252B_backup_close();
    test_in8andflag_310B_nd100();
    test_own_terminal_number_310B_313B();
    test_nd100_242B();
    test_nd100_230B();
    test_nd100_332B();
    test_nd100_277B();
    test_nd100_260B();
    test_nd100_257B();
    test_nd500_504B();
    test_413B_after_412B();
    test_in8andflag_310B_waits_for_line();
    test_inbyte_1B_waits_for_break_M35();
    test_echo_after_previous_program_appq5();
    test_inupto8bytes_21B_as_sintran();
    test_inbufferspace_66B_as_sintran();
    test_counts_on_stdio_pipe_M7();
    test_counts_refused_without_peek_M7();
    test_systeminfo_262B_as_sintran();
    test_basictime_11B_from_system_start();
    test_basictime_11B_clock();
    test_nowait_307B_36B_as_sintran();
    test_fsmty_327B_fn3_full_name();
    test_executioninfo_143B_user_index_M8();
    test_devicefunction_144B_fsmty_327B_100B_M8();
    test_devicefunction_144B_read_M8();
    test_devicefunction_144B_write_G144W();
    test_uelogin_320B_M8();
    test_callcommand_70B_create_file_M10();
    test_ueflg_bit2_keeps_error_M192();
    test_callcommand_70B_set_file_access_nd500();
    test_callcommand_70B_errors_nd500_M9E();
    test_callcommand_70B_set_permanent_open();
    test_callcommand_70B_record();
    test_delete_file_70B_54B_as_sintran();
    test_nd100_54B();
    test_nd100_232B();
    test_nd100_m15();
    test_nd100_m17_m18_m21();
    test_nd100_m17_36B_307B_output();
    test_user_param_logout();
    test_nd100_256B();
    test_nd100_256B_entered_floppy();
    test_nd100_243B_213B();
    test_nd100_243B_entered_floppy();
    test_nd100_70B_release_directory_short();
    test_221B_pages_as_sintran();
    test_executecommand_317B();
    test_m15_43B_16B_71B_72B_as_sintran();
    test_m17_36B_307B_as_sintran();
    test_m18_66B_as_sintran();
    test_m18_1B_62B_76B_as_sintran();
    test_g120_odd_address_and_count();
    test_terminal_scratch_file_lasts();
    test_m21_3B_as_sintran();
    test_m23_50B_221B_as_sintran();
    test_117B_contiguous_never_written();
    test_open_twice_50B_as_sintran();
    test_hold_104B_as_sintran();
    test_hold_104B_waits_outside();
    test_hold_104B_restart_flag();
    test_hold_until_whole_time();
    test_hold_104B_typed_escape();
    test_hold_267B_typed_escape();
    test_late_call_of_ended_session();
    test_263B_as_sintran();
    test_503B_as_sintran();
    test_second_terminal_number();
    test_g220_g327_as_sintran();
    test_334B_as_sintran();
    test_400B_ends_program();
    test_close_all_keeps_scratch_43B();
    test_nd100_50B();
    test_nd100_327B();
    test_nd100_254B_152B_250B();
    test_nd100_151B();
    test_nd100_217B_67B_325B();
    test_nd100_143B_16B_kinds();
    test_nd100_222B_follow_up();
    test_nd100_315B();
    test_nd100_batch4();
    test_nd100_215B();
    test_nd100_50B_directory_not_entered();
    test_nd100_50B_block_full();
    test_nd100_273B();
    test_nd100_220B();
    test_nd100_220B_rt_and_codes();
    test_nd100_235B_scratch_open();
    test_nd100_220B_zero_bytes();
    test_nd100_27B();
    test_nd100_323B();
    test_nd100_60B();
    test_nd100_60B_break_address();
    test_nd100_60B_domain_nca06();
    test_nd100_60B_domain_file_form();
    test_nd100_60B_standard_domain();
    test_nd100_60B_list_standard_domains();
    test_nd100_60B_define_standard_domain();
    test_nd100_60B_define_standard_domain_dom();
    test_nd100_164B();
    test_nd100_205B();
    test_nd100_205B_slots();
    test_nd100_1B_device0();
    test_nd500_1B_device0();
    test_nd500_12B_then_device0();
    test_stdio_give_back_readahead();
    test_ensure_scratch();
    test_scratch_closed_by_program_stays_closed();
    test_outnumber_35B_as_sintran();
    test_outnumber_35B_nd100();
    test_334B_nd100_above_377B();
    test_334B_nd100_tails();
    test_321B_nd500_function_outside();
    test_page_table_switch_120B();
    test_321B_fn7_break_and_chain();
    test_321B_nd500_functions_3_to_8();
    test_206B_nd500();
    test_gasgm_421B_as_sintran();
    test_gasgm_421B_scratch_and_files();
    test_422B_segment_above_37B();
    test_412B_segment_above_37B();
    test_open_abbrev_object_name();
    test_open_own_abbreviation_before_system();
    test_open_empty_directory_with_user();
    test_41B_object_entry_221B_file();
    test_nd100_77B_set_start_block();
    test_nd500_300B_stops();
    test_nd100_144B_access2_m144b();
    test_nd100_144B_access3_m144u();
    test_fullfilename_256B_abbreviation();
    test_gtypr_45B_as_sintran();
    test_guioi_217B();
    test_guioi_217B_terminal_scratch();
    test_iomty_336B_unknown_function_stops();
    test_gusna_214B();
    test_241B_nd500();
    test_fullfilename_256B_after_241B();
    test_nd100_206B_background();
    test_nd100_206B_rt();
    test_nd100_245B();
    test_nd100_16B_17B_regs();

    teardown();

    printf("\n%s\n", test_failures == 0 ? "All MON handler tests passed" : "FAILURES PRESENT");
    return test_failures == 0 ? 0 : 1;
}
