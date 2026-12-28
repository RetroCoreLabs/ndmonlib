/*
 * test_command_files.c - LIST-FILES, COPY-FILE, a program typed by name and AMBIGUOUS COMMAND
 * (include/ndmon/mon_command.h) against what SINTRAN III VSX/500 L printed at the @ prompt on
 * lane 2, logged in as LANE2 (nd-lang docs/measurements/sintran-commands-2026-12-02.md, runs r2
 * and r3). The SINTRAN root is laid out like the lane-2 pack of run r3: the same users and the
 * same files, put in the same order so the object indexes are the same.
 */

#define _XOPEN_SOURCE 700
#include "mon_timeq.h"
#include "mon_terminal_state.h"
#include "ndmon/mon.h"
#include "ndmon/mon_command.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_mode.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_xat.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_segments.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_calling_gen.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_host_files.h"
#include "ndmon/mon_batch.h"
#include "ndmon/mon_host_services.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;
static char root[256];

static void check(int ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static char out[8192];
static size_t out_len;
static void put(void* c, int ch) {
    (void)c;
    if (out_len + 1 < sizeof out) { out[out_len++] = (char)ch; out[out_len] = '\0'; }
}
static ConsoleIO console = { NULL, put, NULL, NULL, NULL, NULL, NULL };

/* The page count kept for a file (MON_XAT_PAGES_IN_FILE_KEY), or -1 */
static long pages_of(const char* user, const char* host_name) {
    char path[512], why[200];
    long pages = -1;
    snprintf(path, sizeof path, "%s/%s/%s", root, user, host_name);
    return mon_xat_get_number(path, MON_XAT_PAGES_IN_FILE_KEY, &pages, why, sizeof why) >= 0 ? pages : -1;
}

static void file(const char* user, const char* host_name, const char* text) {
    char path[512];
    FILE* f;
    snprintf(path, sizeof path, "%s/%s/%s", root, user, host_name);
    f = fopen(path, "wb");
    if (!f) { printf("FAIL cannot make %s\n", path); failures++; return; }
    fputs(text, f);
    fclose(f);
}

static int exists(const char* user, const char* host_name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s/%s", root, user, host_name);
    return access(path, F_OK) == 0;
}

static void content(const char* user, const char* host_name, char* buf, size_t n) {
    char path[512];
    FILE* f;
    size_t k = 0;
    snprintf(path, sizeof path, "%s/%s/%s", root, user, host_name);
    buf[0] = '\0';
    f = fopen(path, "rb");
    if (!f) return;
    k = fread(buf, 1, n - 1, f);
    buf[k] = '\0';
    fclose(f);
}

/* Each object index asked for in the order the files went onto the pack in run r3. */
static void index_in_order(const char* user, const char* const* names, size_t n) {
    size_t i;
    unsigned di, ui, oi;
    for (i = 0; i < n; i++) {
        if (!mon_config_get_object_index(user, names[i], &di, &ui, &oi)) {
            printf("FAIL no object index for %s\n", names[i]);
            failures++;
        }
    }
}

static int rm_entry(const char* p, const struct stat* st, int t, struct FTW* w) {
    (void)st; (void)w;
    if (t == FTW_DP) rmdir(p); else unlink(p);
    return 0;
}
static void teardown(void) {
    if (root[0]) (void)nftw(root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    root[0] = '\0';
}

static void setup(void) {
    static const char* const lane2[] = {
        "ABCDEF:DATA", "ABCXYZ:SYMB", "ONLY:DATA", "MYPROG:PROG", "MYPRO2:PROG", "ZZ:PROG",
        "ZZ:BPUN", "FMAC-1408D:BPUN", "F1:DATA", "F2:DATA", "F3:DATA", "F4:DATA"};
    static const char* const lane2_host[] = {
        "ABCDEF.DATA", "ABCXYZ.SYMB", "ONLY.DATA", "MYPROG.PROG", "MYPRO2.PROG", "ZZ.PROG",
        "ZZ.BPUN", "FMAC-1408D.BPUN", "F1.DATA", "F2.DATA", "F3.DATA", "F4.DATA"};
    static const char* const util[] = {"BACKUP-SERV-I05:PROG", "BACKUP-SYS-I05:PROG",
                                       "LINKAGE-LOAD-H02:UTIL"};
    char path[512], why[200];
    FILE* f;
    size_t i;
    snprintf(root, sizeof root, "/tmp/ndmon-command-files-%d", (int)getpid());
    mkdir(root, 0700);
    atexit(teardown);
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    f = fopen(path, "w");
    fputs("{ \"users\": [\n"
          " { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
          " { \"name\": \"UTILITY\", \"directory_index\": 0, \"user_index\": 2 },\n"
          " { \"name\": \"RT\", \"directory_index\": 0, \"user_index\": 5, \"ndfs.pages_reserved\": 0 },\n"
          " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 },\n"
          /* pages for CREATE-FILE NAME, answered 3 (MSLW 01) */
          " { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 9, \"ndfs.pages_reserved\": 500,"
          " \"ndfs.pages_used\": 0 },\n"
          " { \"name\": \"NUMB\", \"directory_index\": 0, \"user_index\": 11 }\n"
          "] }\n", f);
    fclose(f);
    snprintf(path, sizeof path, "%s/SYSTEM", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/UTILITY", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/RONNY", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/RT", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/LANE2", root); mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/NUMB", root); mkdir(path, 0700);
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("LANE2");
    mon_init();
    mon_file_table_init();
    for (i = 0; i < 12; i++) file("LANE2", lane2_host[i], "hello\r\n");
    index_in_order("LANE2", lane2, 12);
    file("UTILITY", "BACKUP-SERV-I05.PROG", "x");
    file("UTILITY", "BACKUP-SYS-I05.PROG", "x");
    file("UTILITY", "LINKAGE-LOAD-H02.UTIL", "x");
    index_in_order("UTILITY", util, 3);
    file("SYSTEM", "HELLO.C", "main(){}\r\n");
    file("SYSTEM", "HELLO.DOM", "x");
    file("SYSTEM", "FMAC-1408D.PROG", "x");
    /* RONNY's TEST:SYMB, which LANE2 may not read (COPY-FILE gave NOT READ ACCESS) */
    file("RONNY", "TEST.SYMB", "secret");
    snprintf(path, sizeof path, "%s/RONNY/TEST.SYMB", root);
    if (mon_xat_set_number(path, MON_XAT_RIGHTS_KEY, (long)MON_RIGHTS_WORD(0, 0, 0x1F), why,
                           sizeof why) != 0) {
        printf("FAIL %s\n", why);
        failures++;
    }
}

/* Runs fn with params, the console captured; returns its result. */
static int run(int (*fn)(const char*, char*, size_t), const char* params, char* why, size_t n) {
    int r;
    out_len = 0;
    out[0] = '\0';
    why[0] = '\0';
    mon_file_table_set_console(&console);
    r = fn(params, why, n);
    mon_file_table_set_console(NULL);
    return r;
}

static void expect_text(int (*fn)(const char*, char*, size_t), const char* params, int want_r,
                        const char* want_out, const char* what) {
    char why[300];
    int r = run(fn, params, why, sizeof why);
    int ok = (r == want_r) && strcmp(out, want_out) == 0;
    if (!ok) printf("     got %d '%s' (%s)\n", r, out, why);
    check(ok, what);
}

/* A line typed at the @ prompt, with up to two answers to its questions: the result, the text in out. */
static int typed_at(const char* line, const char* a, const char* b) {
    MonCommandStep step;
    const char* const answers[2] = {a, b};
    out_len = 0;
    out[0] = '\0';
    mon_file_table_set_console(&console);
    int r = mon_command_begin(line, NULL, 0, &step);
    for (int i = 0; r == MON_COMMAND_ASK && i < 2 && answers[i] != NULL; i++)
        r = mon_command_answer(answers[i], &step);
    if (r == MON_COMMAND_ASK) mon_command_cancel();
    mon_file_table_set_console(NULL);
    return r;
}

static void expect_typed(const char* line, const char* a, const char* b, int want_r, const char* want_out,
                         const char* what) {
    const int r = typed_at(line, a, b);
    const int ok = r == want_r && strcmp(out, want_out) == 0;
    if (!ok) printf("     got %d '%s'\n", r, out);
    check(ok, what);
}

/* A host directory list with lane 2's disc: PACK-ONE, index 0, on DISC-75MB-1 unit 0 (nd-lang probe MPBU). */
static int disc_dir_entry(void* ctx, int i, MonDirectoryInfo* d) {
    const int r = mon_host_files_builtin()->dir_entry(ctx, i, d);
    if (r == 0) {
        (void)snprintf(d->device, sizeof d->device, "%s", "DISC-75MB-1");
        d->unit = 0;
    }
    return r;
}

/* Two entered directories as lane 2 had them in nd-lang UST2.cmds and UST3.cmds: PACK-ONE (index 0, main and default,
 * DISC-75MB-1) and the UE floppy 210518C03-SW-01D (index 40, FLOPPY-DISC-1 unit 0, a folder of its own). floppy_default
 * makes the floppy a default directory too (UST3: SET-DEFAULT-DIRECTORY). */
static bool floppy_default = false;
static int ust_dir_count(void *ctx)
{
    (void)ctx;
    return 2;
}
static int ust_dir_entry(void *ctx, int i, MonDirectoryInfo *d)
{
    if (i == 0)
    {
        const int r = disc_dir_entry(ctx, 0, d);
        if (r == 0)
            d->size_pages = 36945u;
        return r;
    }
    if (i != 1)
        return -1;
    memset(d, 0, sizeof *d);
    (void)snprintf(d->name, sizeof d->name, "%s", "210518C03-SW-01D");
    (void)snprintf(d->device, sizeof d->device, "%s", "FLOPPY-DISC-1");
    (void)snprintf(d->host_root, sizeof d->host_root, "%s", "/nonexistent-floppy-folder");
    d->index =
        40; /* lane 2 printed DIR INDEX 40; DIRST prints the index with DECIM (decimal), 006-S3FS 142073B */
    d->is_default = floppy_default;
    d->size_pages = 616u;
    return 0;
}

static void test_list_files(void) {
    char why[300];
    printf("== LIST-FILES ==\n");
    /* the prompts */
    check(run(mon_command_list_files, "", why, sizeof why) == MON_COMMAND_ASK &&
              strcmp(why, "FILE NAME: ") == 0 && out_len == 0, "LIST-FILES alone asks FILE NAME: ");
    check(run(mon_command_list_files, "ABC", why, sizeof why) == MON_COMMAND_ASK &&
              strcmp(why, "OUTPUT FILE: ") == 0, "LIST-FILES ABC asks OUTPUT FILE: ");
    check(run(mon_command_list_files, "ABC,", why, sizeof why) == MON_COMMAND_ASK &&
              strcmp(why, "OUTPUT FILE: ") == 0, "LIST-FILES ABC, asks OUTPUT FILE: ");
    check(run(mon_command_list_files, ",", why, sizeof why) == MON_COMMAND_ASK,
          "LIST-FILES , asks OUTPUT FILE: ");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n"
                "FILE 1 : (PACK-ONE:LANE2)ABCXYZ:SYMB;1\r\n"
                "FILE 2 : (PACK-ONE:LANE2)ONLY:DATA;1\r\n"
                "FILE 3 : (PACK-ONE:LANE2)MYPROG:PROG;1\r\n"
                "FILE 4 : (PACK-ONE:LANE2)MYPRO2:PROG;1\r\n"
                "FILE 5 : (PACK-ONE:LANE2)ZZ:PROG;1\r\n"
                "FILE 6 : (PACK-ONE:LANE2)ZZ:BPUN;1\r\n"
                "FILE 7 : (PACK-ONE:LANE2)FMAC-1408D:BPUN;1\r\n"
                "FILE 8 : (PACK-ONE:LANE2)F1:DATA;1\r\n"
                "FILE 9 : (PACK-ONE:LANE2)F2:DATA;1\r\n"
                "FILE 10 : (PACK-ONE:LANE2)F3:DATA;1\r\n"
                "FILE 11 : (PACK-ONE:LANE2)F4:DATA;1\r\n",
                ",TERMINAL lists every file of the user, by object index");
    expect_text(mon_command_list_files, "ABC,TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\nFILE 1 : (PACK-ONE:LANE2)ABCXYZ:SYMB;1\r\n",
                "ABC,TERMINAL: the names that start ABC");
    expect_text(mon_command_list_files, "ABCDEF:DATA,TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n", "ABCDEF:DATA,TERMINAL");
    expect_text(mon_command_list_files, ":DA,TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\nFILE 2 : (PACK-ONE:LANE2)ONLY:DATA;1\r\n"
                "FILE 8 : (PACK-ONE:LANE2)F1:DATA;1\r\nFILE 9 : (PACK-ONE:LANE2)F2:DATA;1\r\n"
                "FILE 10 : (PACK-ONE:LANE2)F3:DATA;1\r\nFILE 11 : (PACK-ONE:LANE2)F4:DATA;1\r\n",
                ":DA,TERMINAL: the types that start DA");
    expect_text(mon_command_list_files, "F,TERMINAL", MON_COMMAND_DONE,
                "FILE 7 : (PACK-ONE:LANE2)FMAC-1408D:BPUN;1\r\nFILE 8 : (PACK-ONE:LANE2)F1:DATA;1\r\n"
                "FILE 9 : (PACK-ONE:LANE2)F2:DATA;1\r\nFILE 10 : (PACK-ONE:LANE2)F3:DATA;1\r\n"
                "FILE 11 : (PACK-ONE:LANE2)F4:DATA;1\r\n", "F,TERMINAL");
    expect_text(mon_command_list_files, "ABC;1,TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\nFILE 1 : (PACK-ONE:LANE2)ABCXYZ:SYMB;1\r\n",
                "ABC;1,TERMINAL as ABC");
    expect_text(mon_command_list_files, "NOSUCH,TERMINAL", MON_COMMAND_DONE, "",
                "NOSUCH,TERMINAL prints nothing");
    expect_text(mon_command_list_files, "A-B,TERMINAL", MON_COMMAND_DONE, "",
                "A-B,TERMINAL prints nothing");
    expect_text(mon_command_list_files, "(UTIL),TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:UTILITY)BACKUP-SERV-I05:PROG;1\r\n"
                "FILE 1 : (PACK-ONE:UTILITY)BACKUP-SYS-I05:PROG;1\r\n"
                "FILE 2 : (PACK-ONE:UTILITY)LINKAGE-LOAD-H02:UTIL;1\r\n",
                "(UTIL),TERMINAL: UTILITY's files");
    expect_text(mon_command_list_files, "(RONNY),TERMINAL", MON_COMMAND_DONE, "",
                "(RONNY),TERMINAL: nothing LANE2 may read");
    expect_text(mon_command_list_files, "(NOUSER)X,TERMINAL", MON_COMMAND_DONE,
                "\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "(NOUSER)X,TERMINAL");
    expect_text(mon_command_list_files, "(NOUSER),TERMINAL", MON_COMMAND_DONE,
                "\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "(NOUSER),TERMINAL");
    expect_text(mon_command_list_files, "\"ABC\",TERMINAL", MON_COMMAND_DONE,
                "\r\nILLEGAL CHARACTER IN PARAMETER\r\n", "\"ABC\",TERMINAL");
    {
        /* ,, lists as ,TERMINAL: every file of the user (lane 2, nd-lang
         * docs/measurements/command-params-lane2-2026-12-09.md) */
        char all[8192];
        check(run(mon_command_list_files, ",TERMINAL", why, sizeof why) == MON_COMMAND_DONE && out_len > 0 &&
                  out_len < sizeof all, ",TERMINAL lists");
        memcpy(all, out, out_len);
        all[out_len < sizeof all ? out_len : sizeof all - 1u] = '\0';
        expect_text(mon_command_list_files, ",,", MON_COMMAND_DONE, all, ",, lists every file of the user");
    }
    check(run(mon_command_list_files, ",NOSUCHOUT", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
              out_len == 0 && why[0], "an output file other than TERMINAL stops by name");
}

static void test_copy_file(void) {
    char why[300], buf[64];
    printf("== COPY-FILE ==\n");
    check(run(mon_command_copy_file, "", why, sizeof why) == MON_COMMAND_ASK &&
              strcmp(why, "DESTINATION FILE: ") == 0, "COPY-FILE alone asks DESTINATION FILE: ");
    check(run(mon_command_copy_file, "\"NEWA:DATA\"", why, sizeof why) == MON_COMMAND_ASK &&
              strcmp(why, "SOURCE FILE: ") == 0, "one parameter asks SOURCE FILE: ");
    expect_text(mon_command_copy_file, "\"NEW1:DATA\",ONLY:DATA", MON_COMMAND_DONE, "",
                "\"NEW1:DATA\",ONLY:DATA makes NEW1:DATA, prints nothing");
    check(exists("LANE2", "NEW1.DATA"), "NEW1:DATA is there");
    expect_text(mon_command_copy_file, "NEW1:DATA,ABCXYZ", MON_COMMAND_DONE, "",
                "NEW1:DATA,ABCXYZ writes over NEW1:DATA");
    expect_text(mon_command_copy_file, "NEW1,ABCXYZ", MON_COMMAND_DONE,
                "\r\n\"NEW1\"\r\nNO SUCH FILE NAME\r\n", "NEW1,ABCXYZ: no NEW1:SYMB");
    expect_text(mon_command_copy_file, "\"NEW1:DATA\",ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"NEW1:DATA\"\r\nFILE ALREADY EXISTS\r\n", "a new file that is there");
    expect_text(mon_command_copy_file, "\"NEW3:DATA\",AB", MON_COMMAND_DONE, "",
                "AB is ABCXYZ:SYMB");
    content("LANE2", "NEW3.DATA", buf, sizeof buf);
    check(strcmp(buf, "hello\r\n") == 0, "NEW3:DATA holds the bytes of the source");
    expect_text(mon_command_copy_file, "\"NEW4:DATA\",XX:SYMB", MON_COMMAND_DONE,
                "\r\n\"XX:SYMB\"\r\nNO SUCH FILE NAME\r\n", "no source");
    expect_text(mon_command_copy_file, "\"NEW6\",ONLY", MON_COMMAND_DONE,
                "\r\n\"ONLY\"\r\nNO SUCH FILE NAME\r\n", "ONLY is ONLY:SYMB, not there");
    expect_text(mon_command_copy_file, "\"NEW7\",ABCDEF:DATA", MON_COMMAND_DONE, "",
                "\"NEW7\" makes NEW7:SYMB");
    check(exists("LANE2", "NEW7.SYMB"), "NEW7:SYMB is there");
    expect_text(mon_command_copy_file, "\"NEW3B:DATA\",(SYSTEM)HELLO:C", MON_COMMAND_DONE, "",
                "SYSTEM's file, public read");
    expect_text(mon_command_copy_file, "\"NEW4:DATA\",(RONNY)TEST:SYMB", MON_COMMAND_DONE,
                "\r\n\"(RONNY)TEST:SYMB\"\r\nNOT READ ACCESS\r\n", "RONNY's file, no read");
    check(!exists("LANE2", "NEW4.DATA"), "nothing made on a refusal");
    expect_text(mon_command_copy_file, "\"(SYSTEM)NEW5:DATA\",ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(SYSTEM)NEW5:DATA\"\r\nNOT DIRECTORY ACCESS\r\n", "a new file of SYSTEM");
    expect_text(mon_command_copy_file, "\"(LANE2)NEW6:DATA\",(SYSTEM)HELLO:C", MON_COMMAND_DONE, "",
                "(LANE2) named");
    expect_text(mon_command_copy_file, "\"NEW8:DATA\",(NOUSER)X:DATA", MON_COMMAND_DONE,
                "\r\n\"(NOUSER)X:DATA\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "no such user, source");
    expect_text(mon_command_copy_file, "\"(NOUSER)X:DATA\",ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(NOUSER)X:DATA\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n",
                "no such user, destination");
    expect_text(mon_command_copy_file, "NEW,ONLY:DATA", MON_COMMAND_DONE, "",
                "NEW is NEW7:SYMB, the one :SYMB");
    check(run(mon_command_copy_file, "\"NEW9\",NOSUCH", why, sizeof why) == MON_COMMAND_DONE,
          "one bad name is printed");
    /* BUGS.md M50: an empty file made by a program, flagged ndfs.parity at its close, as the
     * destination; and a raw destination of a flagged source. The flag goes with the bytes. */
    {
        char path[512], why2[200];
        int k, n;
        n = mon_file_open("\"EMPTYD\"", "DATA", ACCESS_SEQ_WRITE);
        check(n >= 64 && mon_file_close(n) == 0, "EMPTYD:DATA opened for writing and closed");
        snprintf(path, sizeof path, "%s/LANE2/EMPTYD.DATA", root);
        check(mon_xat_get_bool(path, MON_XAT_PARITY_KEY, why2, sizeof why2) == 1,
              "the empty file is flagged ndfs.parity at its close");
        file("LANE2", "EVEN.DATA", "AAA");
        for (k = 0; k < 2; k++) {
            /* the raw ONLY:DATA ("hello", odd parity bytes) over the flagged empty file, then the
             * flagged EVEN:DATA over the raw file that made */
            static const char* const line[2] = {"EMPTYD:DATA,ONLY:DATA", "EMPTYD:DATA,EVEN:DATA"};
            static const char* const text[2] = {"hello\r\n", "AAA"};
            if (k == 1) {
                char epath[512];
                snprintf(epath, sizeof epath, "%s/LANE2/EVEN.DATA", root);
                check(mon_xat_set_bool(epath, MON_XAT_PARITY_KEY, 1, why2, sizeof why2) == 0,
                      "EVEN:DATA flagged");
            }
            expect_text(mon_command_copy_file, line[k], MON_COMMAND_DONE, "", line[k]);
            content("LANE2", "EMPTYD.DATA", buf, sizeof buf);
            check(strcmp(buf, text[k]) == 0, "the bytes of the source");
            check(mon_xat_get_bool(path, MON_XAT_PARITY_KEY, why2, sizeof why2) == k,
                  "flagged as the source is");
        }
    }
    check(run(mon_command_copy_file, "NOPE,NOSUCH", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
              out_len == 0, "both names bad stops by name (not measured)");
    /* (DIRECTORY:USER) names, lane 2 as SYSTEM, command file CPD1 (nd-lang docs/measurements/
     * round19-lane2-2026-12-13.md section 3); here as LANE2 on LANE2's own files */
    expect_text(mon_command_copy_file, "\"DIR1:DATA\",(PACK-ONE:LANE2)ONLY:DATA", MON_COMMAND_DONE, "",
                "CPD1: a (PACK-ONE:USER) source is copied, nothing printed");
    check(exists("LANE2", "DIR1.DATA"), "CPD1: DIR1:DATA is there");
    expect_text(mon_command_copy_file, "\"(PACK-ONE:LANE2)DIR2:DATA\",DIR1:DATA", MON_COMMAND_DONE, "",
                "CPD1: a new (PACK-ONE:USER) destination in quotes");
    check(exists("LANE2", "DIR2.DATA"), "CPD1: DIR2:DATA is there");
    expect_text(mon_command_copy_file, "DIR1:DATA,(:LANE2)DIR2:DATA", MON_COMMAND_DONE, "",
                "CPD1: (:USER) printed nothing");
    expect_text(mon_command_copy_file, "DIR1:DATA,(NOSUCH:LANE2)DIR2:DATA", MON_COMMAND_DONE,
                "\r\n\"(NOSUCH:LANE2)DIR2:DATA\"\r\nDIRECTORY NOT ENTERED\r\n", "CPD1: a directory not entered, 026B");
    expect_text(mon_command_copy_file, "DIR1:DATA,(PACK-ONE:NOSUCH)DIR2:DATA", MON_COMMAND_DONE,
                "\r\n\"(PACK-ONE:NOSUCH)DIR2:DATA\"\r\nNO SUCH USER NAME\r\n", "CPD1: no such user after PACK-ONE, 046B");
    expect_text(mon_command_copy_file, "DIR1:DATA,(PACK-ONE)DIR2:DATA", MON_COMMAND_DONE,
                "\r\n\"(PACK-ONE)DIR2:DATA\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n",
                "CPD1: (PACK-ONE) alone is the user PACK-ONE, 047B");
}

/* Two entered directories: PACK-ONE, the main one, and a floppy 210518C02-EN-01D whose users are the
 * folders of FLOPPY under the root (as a host gives a mounted disc image a folder of its own). */
static char g_floppy_root[208];
static int two_dir_count(void* ctx) {
    (void)ctx;
    return 2;
}
static int two_dir_entry(void* ctx, int i, MonDirectoryInfo* d) {
    if (i == 0) return mon_host_files_builtin()->dir_entry(ctx, 0, d);
    if (i != 1) return -1;
    memset(d, 0, sizeof *d);
    (void)snprintf(d->name, sizeof d->name, "%s", "210518C02-EN-01D");
    d->index = 1;
    (void)snprintf(d->host_root, sizeof d->host_root, "%.200s", g_floppy_root);
    return 0;
}

/* Short directory, user and file names in COPY-FILE: lane 2, SYSTEM at the @ prompt (nd-lang
 * docs/measurements/short-names-lane2-2026-12-19.md, the users SYSTEM, FLOPPY-USER, UTILITY, BPUN-FILES,
 * SCRATCH, RT, DOMAIN-USER, RONNY, TEST). Here as LANE2 with this root's users (R is the start of RONNY and
 * RT) and as SYSTEM for the floppy. */
static void test_copy_short_names(void) {
    char why[300], buf[64];
    printf("== COPY-FILE with short directory, user and file names ==\n");
    expect_text(mon_command_copy_file, "\"SN1:DATA\",(PACK-ONE:SY)HELLO:C", MON_COMMAND_DONE, "",
                "(PACK-ONE:SY)HELLO:C (lane 2: (PACK-ONE:UT)...): a short user is the user");
    content("LANE2", "SN1.DATA", buf, sizeof buf);
    check(strcmp(buf, "main(){}\r\n") == 0, "SN1:DATA holds SYSTEM's HELLO:C");
    expect_text(mon_command_copy_file, "\"SN2:DATA\",(PACK:SYSTEM)HEL:C", MON_COMMAND_DONE, "",
                "(PACK:SYSTEM)HEL:C: a short directory and a short file name");
    expect_text(mon_command_copy_file, "\"SN3:DATA\",(P-O:SY)HELLO:C", MON_COMMAND_DONE, "",
                "(P-O:SY): a short directory with '-'");
    expect_text(mon_command_copy_file, "\"SN4:DATA\",(:SY)HELLO:C", MON_COMMAND_DONE, "",
                "(:SY): no directory, a short user");
    expect_text(mon_command_copy_file, "\"SN5:DATA\",(R)TEST:SYMB", MON_COMMAND_DONE,
                "\r\n\"(R)TEST:SYMB\"\r\nAMBIGUOUS USER NAME\r\n", "(R): RONNY and RT, AMBIGUOUS USER NAME");
    expect_text(mon_command_copy_file, "\"(R)SN6:DATA\",ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(R)SN6:DATA\"\r\nAMBIGUOUS USER NAME\r\n", "\"(R)SN6:DATA\": the same for a new destination (lane 2: \"(S)Q19:DATA\")");
    expect_text(mon_command_copy_file, "\"SN7:DATA\",(RO)TEST", MON_COMMAND_DONE,
                "\r\n\"(RO)TEST\"\r\nNOT READ ACCESS\r\n", "(RO)TEST is RONNY's TEST:SYMB: NOT READ ACCESS");
    expect_text(mon_command_copy_file, "\"SN8:DATA\",(PACK-T:SYSTEM)HELLO:C", MON_COMMAND_DONE,
                "\r\n\"(PACK-T:SYSTEM)HELLO:C\"\r\nDIRECTORY NOT ENTERED\r\n", "(PACK-T:...): DIRECTORY NOT ENTERED");
    {
        /* 321B function 7 after the refusal: 000026B 000003B, and the read clears it (0 0 the next time). Lane 2,
         * probe UE7 through 317B as SYSTEM (new-planc tools/image/nd100-probes/UE7.MAC, 2026-12-23): COPY-FILE with a
         * source on a directory not entered printed the name and DIRECTORY NOT ENTERED, then function 7 gave 26B 3;
         * a second function 7 with no command between gave 0 0. The instruction lane saw the same 26B 3 after
         * INSTALL-DS-D's failed COPY-FILE. */
        uint16_t w7[3] = {0, 0, 0};
        mon_last_error_set(0u);
        mon_last_error_program_exit();
        mon_last_error_program_start();
        expect_text(mon_command_copy_file, "\"SN8:DATA\",(PACK-T:SYSTEM)HELLO:C", MON_COMMAND_DONE,
                    "\r\n\"(PACK-T:SYSTEM)HELLO:C\"\r\nDIRECTORY NOT ENTERED\r\n",
                    "(PACK-T:...) again, for function 7");
        check(
            mon_last_error_take(w7) == 3u && w7[0] == 026u && w7[1] == 3u,
            "COPY-FILE DIRECTORY NOT ENTERED: 321B function 7 gives 000026B 000003B (UE7 case 4)");
        check(mon_last_error_take(w7) == 2u && w7[0] == 0u && w7[1] == 0u,
              "function 7 again: 0 0 (UE7 case 5)");
    }
    expect_text(mon_command_copy_file, "\"SN9:DATA\",(PACK-ONE-X:SYSTEM)HELLO:C", MON_COMMAND_DONE,
                "\r\n\"(PACK-ONE-X:SYSTEM)HELLO:C\"\r\nDIRECTORY NOT ENTERED\r\n",
                "(PACK-ONE-X:...): longer than the name, DIRECTORY NOT ENTERED");
    expect_text(mon_command_copy_file, "\"SN10:DATA\",(SYSTEM-X)HELLO:C", MON_COMMAND_DONE,
                "\r\n\"(SYSTEM-X)HELLO:C\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "(SYSTEM-X): 047B");
    expect_text(mon_command_copy_file, "\"SN11:DATA\",(U-T)LINK", MON_COMMAND_DONE,
                "\r\n\"(U-T)LINK\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "(U-T): no fit for UTILITY, 047B");
    expect_text(mon_command_copy_file, "\"(PACK-ONE:RO)SN12:DATA\",ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(PACK-ONE:RO)SN12:DATA\"\r\nNOT DIRECTORY ACCESS\r\n",
                "a new file of RONNY named short: NOT DIRECTORY ACCESS");
    expect_text(mon_command_copy_file, "(RO)TE,ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(RO)TE\"\r\nNOT WRITE ACCESS\r\n", "(RO)TE, RONNY's TEST:SYMB as destination: NOT WRITE ACCESS");
    content("RONNY", "TEST.SYMB", buf, sizeof buf);
    check(strcmp(buf, "secret") == 0, "RONNY's TEST:SYMB is unchanged");
    for (int k = 1; k <= 4; k++) {
        char name[16];
        (void)snprintf(name, sizeof name, "SN%d.DATA", k);
        check(exists("LANE2", name), name);
    }
    check(!exists("LANE2", "SN5.DATA") && !exists("LANE2", "SN7.DATA") && !exists("LANE2", "SN8.DATA"),
          "nothing made on a refusal");
    /* M170: a user with no pages reserved (FLOPPY-USER and RT on lane 2): a file of theirs that is not there is
     * NO SPACE IN DEFAULT DIRECTORIES in COPY-FILE (source and destination), DELETE-FILE and LIST-FILES; after
     * GIVE-USER-SPACE NO SUCH FILE NAME (nd-lang docs/measurements/short-names-lane2-2026-12-19.md section 5) */
    expect_text(mon_command_copy_file, "\"SN13:DATA\",(RT)X", MON_COMMAND_DONE,
                "\r\n\"(RT)X\"\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n", "M170: (RT)X as the source");
    expect_text(mon_command_copy_file, "(RT)X,ONLY:DATA", MON_COMMAND_DONE,
                "\r\n\"(RT)X\"\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n", "M170: (RT)X as the destination");
    expect_text(mon_command_delete_file, "(RT)X:DATA", MON_COMMAND_DONE,
                "\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n", "M170: DELETE-FILE (RT)X:DATA");
    expect_text(mon_command_list_files, "(RT),TERMINAL", MON_COMMAND_DONE,
                "\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n", "M170: LIST-FILES (RT),TERMINAL");
    expect_text(mon_command_copy_file, "\"SN14:DATA\",(TE)X", MON_COMMAND_DONE,
                "\r\n\"(TE)X\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "no user TEST here: 047B");
    /* LIST-FILES with the same names (section 2 of the page): whole names listed, the same refusals */
    expect_text(mon_command_list_files, "(UT)LIN,TERMINAL", MON_COMMAND_DONE,
                "FILE 2 : (PACK-ONE:UTILITY)LINKAGE-LOAD-H02:UTIL;1\r\n", "LIST-FILES (UT)LIN,TERMINAL");
    expect_text(mon_command_list_files, "(P:UT)LIN,TERMINAL", MON_COMMAND_DONE,
                "FILE 2 : (PACK-ONE:UTILITY)LINKAGE-LOAD-H02:UTIL;1\r\n", "LIST-FILES (P:UT)LIN,TERMINAL (lane 2: (P:D-U)CONV)");
    expect_text(mon_command_list_files, "(R)TEST,TERMINAL", MON_COMMAND_DONE, "\r\nAMBIGUOUS USER NAME\r\n",
                "LIST-FILES (R)TEST,TERMINAL: AMBIGUOUS USER NAME (lane 2: (S)HELLO)");
    expect_text(mon_command_list_files, "(PACK-T:SYSTEM)HELLO,TERMINAL", MON_COMMAND_DONE,
                "\r\nDIRECTORY NOT ENTERED\r\n", "LIST-FILES (PACK-T:SYSTEM)HELLO,TERMINAL");

    /* Lane B's S115 (sintranx BUGS): COPY-FILE UE-INSTALL-C:PROG (210518:FL-US)UE-INSTALL:PROG with the
     * floppy entered as a directory, a short directory, a short user and a short file name. That form on an
     * entered floppy was not measured here; its parts were, on PACK-ONE (above). */
    {
        static MonDirectoryHost two;
        MonHostServices hs = {0};
        char path[512];
        FILE* f;
        (void)snprintf(g_floppy_root, sizeof g_floppy_root, "%.190s/FLOPPY", root);
        mkdir(g_floppy_root, 0700);
        (void)snprintf(path, sizeof path, "%s/FLOPPY-USER", g_floppy_root);
        mkdir(path, 0700);
        (void)snprintf(path, sizeof path, "%s/FLOPPY-USER/UE-INSTALL-C01.PROG", g_floppy_root);
        f = fopen(path, "wb");
        if (f) {
            fputs("prog", f);
            fclose(f);
        }
        two = *mon_host_files_builtin();
        two.dir_count = two_dir_count;
        two.dir_entry = two_dir_entry;
        hs.directories = &two;
        mon_host_services_set(&hs);
        mon_config_set_current_user("SYSTEM");
        expect_text(mon_command_copy_file, "\"UE-INSTALL-C:PROG\",(210518:FL-US)UE-INSTALL:PROG", MON_COMMAND_DONE,
                    "", "(210518:FL-US)UE-INSTALL:PROG from the entered floppy");
        content("SYSTEM", "UE-INSTALL-C.PROG", buf, sizeof buf);
        check(strcmp(buf, "prog") == 0, "SYSTEM's UE-INSTALL-C:PROG holds the floppy's bytes");
        expect_text(mon_command_copy_file, "\"UE2:PROG\",(210518:FL-X)UE-INSTALL:PROG", MON_COMMAND_DONE,
                    "\r\n\"(210518:FL-X)UE-INSTALL:PROG\"\r\nNO SUCH USER NAME\r\n",
                    "a user the floppy does not have: NO SUCH USER NAME");
        expect_text(mon_command_copy_file, "\"UE3:PROG\",(2:FLOPPY-USER)UE-INSTALL:PROG", MON_COMMAND_DONE,
                    "", "2 is the start of 210518C02-EN-01D only");
        /* A program started as (short directory:short user)NAME: lane 2 boot 659 (MLB-ACCSHORT, SYSTEM, WSL
         * ~/mlow-keep/b659-transcript.txt): after ENTER-DIRECTORY ,FLOPPY-DISC-1,0 of 210185E02-XX-01D,
         * (210185:F-U)INST-ACC-100-E:PROG typed at @ ran the installer (its banner came). The short user is found among
         * the entered directory's users as every command finds it (mon_name_owner), not as a folder of that name. */
        {
            char ppath[512], pwhy[200] = "";
            const int pr = mon_file_find_program("(210518:FL-US)UE-INSTALL-C01:PROG", ppath, sizeof ppath, pwhy,
                                                 sizeof pwhy);
            check(pr == 0 && strstr(ppath, "FLOPPY-USER") != NULL && strstr(ppath, "UE-INSTALL-C01.PROG") != NULL,
                  "(210518:FL-US)UE-INSTALL-C01:PROG: a short directory and a short user start the floppy's program");
        }
        /* LIST-FILES of the entered floppy: lane 2, FLE2 (nd-lang docs/measurements/core-round29-2026-12-14.md,
         * SYSTEM): LIST-FILES (210518C03-SW-01D:FLOPPY-USER),TERMINAL listed FILE 0 : (210518C03-SW-01D:FLOPPY-USER)
         * UE-ERMSG-EN-D00:ERR;1 to FILE 16 : ...UE-ACTIV-SW-C02:RPRT;1, in the floppy's own file numbers (not in
         * name order). The host gives each disc file's number as ndfs.file_number (sintranx sx_discs.c). */
        {
            static const struct { const char* host; long number; } k_files[] = {
                {"UE-ERMSG-EN-D00.ERR", 0}, {"UE-CH-LAMU-C00.PROG", 5}, {"UE-INSTALL-C01.PROG", 16}};
            char fwhy[200];
            for (size_t i = 0; i < sizeof k_files / sizeof k_files[0]; i++) {
                (void)snprintf(path, sizeof path, "%s/FLOPPY-USER/%s", g_floppy_root, k_files[i].host);
                f = fopen(path, "ab");
                if (f) fclose(f);
                check(mon_xat_set_number(path, "ndfs.file_number", k_files[i].number, fwhy, sizeof fwhy) == 0,
                      "the floppy file's number is set");
            }
            expect_text(mon_command_list_files, "(210518C02-EN-01D:FLOPPY-USER),TERMINAL", MON_COMMAND_DONE,
                        "FILE 0 : (210518C02-EN-01D:FLOPPY-USER)UE-ERMSG-EN-D00:ERR;1\r\n"
                        "FILE 5 : (210518C02-EN-01D:FLOPPY-USER)UE-CH-LAMU-C00:PROG;1\r\n"
                        "FILE 16 : (210518C02-EN-01D:FLOPPY-USER)UE-INSTALL-C01:PROG;1\r\n",
                        "LIST-FILES of an entered floppy's user: the floppy's file numbers, in their order (FLE2)");
            expect_text(mon_command_list_files, "(210518C02-EN-01D:FLOPPY-USER)UE-I,TERMINAL", MON_COMMAND_DONE,
                        "FILE 16 : (210518C02-EN-01D:FLOPPY-USER)UE-INSTALL-C01:PROG;1\r\n",
                        "a name on the floppy: only the files it starts");
            (void)snprintf(path, sizeof path, "%s/FLOPPY-USER/NONUMBER.DATA", g_floppy_root);
            f = fopen(path, "wb");
            if (f) fclose(f);
            check(run(mon_command_list_files, "(210518C02-EN-01D:FLOPPY-USER),TERMINAL", fwhy, sizeof fwhy) ==
                          MON_COMMAND_NOT_SUPPORTED &&
                      strstr(fwhy, "file number") != NULL,
                  "a floppy file the host gives no number for: stopped by name, never numbered here");
            remove(path);
        }
        mon_config_set_current_user("LANE2");
        mon_host_services_set(NULL);
    }
    (void)why;
}

static int program(const char* line, char* path, size_t n, char* why, size_t wn) {
    const char* args = NULL;
    int r;
    out_len = 0;
    out[0] = '\0';
    mon_file_table_set_console(&console);
    r = mon_command_program(line, path, n, &args, why, wn);
    mon_file_table_set_console(NULL);
    return r;
}

static int ends_with(const char* s, const char* tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcmp(s + a - b, tail) == 0;
}

/* The host's program starter in the 70B check below: counts its calls. */
static int g_started;
static int count_start(const char* name, const char* args) {
    (void)name;
    (void)args;
    g_started++;
    return 0;
}

static void test_program_names(void) {
    char path[512], why[300];
    printf("== a program typed by name ==\n");
    check(program("MYPROG", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/MYPROG.PROG"), "MYPROG is the own MYPROG:PROG");
    check(program("ZZ", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZZ.PROG"), "ZZ is ZZ:PROG, not ZZ:BPUN");
    check(program("ZZ:BPUN", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZZ.BPUN"), "ZZ:BPUN with its type");
    check(program("FMAC", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/SYSTEM/FMAC-1408D.PROG"), "FMAC is SYSTEM's FMAC-1408D:PROG");
    check(program("FMAC-1408D", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/SYSTEM/FMAC-1408D.PROG"), "SYSTEM's :PROG before the own :BPUN");
    check(program("(SYSTEM)HELLO:C", path, sizeof path, why, sizeof why) ==
              MON_COMMAND_START_PROGRAM && ends_with(path, "/SYSTEM/HELLO.C"),
          "(SYSTEM)HELLO:C is loaded (and was refused as WRONG FORMAT IN FILE)");
    check(program("(LANE2)MYPROG A,B", path, sizeof path, why, sizeof why) ==
              MON_COMMAND_START_PROGRAM && ends_with(path, "/LANE2/MYPROG.PROG"), "(LANE2)MYPROG");
    check(program("MY", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"MY\"\r\nAMBIGUOUS FILE NAME\r\n\r\n") == 0, "MY: AMBIGUOUS FILE NAME");
    check(program("ONLY", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ONLY\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "ONLY:DATA is no program");
    check(program("HELLO", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"HELLO\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "SYSTEM's HELLO:DOM is not looked at");
    check(program("(RONNY)TEST", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"(RONNY)TEST\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "(RONNY)TEST");
    {
        /* A program name of a user with no pages reserved and no files: boot 177 (lane 2, base8, SYSTEM; WSL
         * ~/mlow-keep/b177-session.log): (FLOPPY-USER)IN-FORT-XX-K02 typed at @, PACK-ONE's FLOPPY-USER at 0 pages
         * with no files, printed "(FLOPPY-USER)IN-FORT-XX-K02" CR LF NO SPACE IN DEFAULT DIRECTORIES CR LF CR LF.
         * Here RT has 0 pages and no files. With a file of RT it was not measured (MLB-FLU0): stop by name. */
        char rp[512];
        check(program("(RT)IN-FORT-XX-K02", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
                  strcmp(out, "\"(RT)IN-FORT-XX-K02\"\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n\r\n") == 0,
              "(RT)IN-FORT-XX-K02, RT with no pages and no files: NO SPACE IN DEFAULT DIRECTORIES (boot 177)");
        file("RT", "OTHER.DATA", "x");
        check(program("(RT)IN-FORT-XX-K02", path, sizeof path, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
              "(RT)IN-FORT-XX-K02, RT with no pages and a file: stops by name (not measured)");
        (void)snprintf(rp, sizeof rp, "%s/RT/OTHER.DATA", root);
        (void)remove(rp);
    }
    {
        /* A shortened name that fits two :PROG of SYSTEM and none of the own user: nd-lang run
         * MB63 on lane 2 (docs/measurements/monb6-2026-12-14.md section 3), user
         * USER-ENVIRONMENT, SYSTEM with UE-RUN-C03:PROG and UE-RUN-NO-B02:PROG: UE-RUN typed at @
         * and through 70B (UE-MENU-C00) printed "UE-RUN", AMBIGUOUS FILE NAME; with UE-RUN-C03
         * alone, UE-RUN started it. */
        char p2[512];
        file("SYSTEM", "UE-RUN-C03.PROG", "x");
        file("SYSTEM", "UE-RUN-NO-B02.PROG", "x");
        check(program("UE-RUN", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
                  strcmp(out, "\"UE-RUN\"\r\nAMBIGUOUS FILE NAME\r\n\r\n") == 0,
              "UE-RUN with two SYSTEM :PROG it fits: AMBIGUOUS FILE NAME (MB63 run 1)");
        /* nd-lang runs MB64 and MB65 (section 5 of the same page): (SYSTEM)UE-RUN with the same two
         * files: AMBIGUOUS FILE NAME; with the own UE-RUN-X:PROG as well, UE-RUN ran the own one. */
        check(program("(SYSTEM)UE-RUN", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
                  strcmp(out, "\"(SYSTEM)UE-RUN\"\r\nAMBIGUOUS FILE NAME\r\n\r\n") == 0,
              "(SYSTEM)UE-RUN with two SYSTEM :PROG it fits: AMBIGUOUS FILE NAME (MB64)");
        file("LANE2", "UE-RUN-X.PROG", "x");
        check(program("UE-RUN", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
                  ends_with(path, "/LANE2/UE-RUN-X.PROG"),
              "UE-RUN with one own :PROG and two of SYSTEM: the own one (MB65)");
        snprintf(p2, sizeof p2, "%s/LANE2/UE-RUN-X.PROG", root);
        unlink(p2);
        snprintf(p2, sizeof p2, "%s/SYSTEM/UE-RUN-NO-B02.PROG", root);
        unlink(p2);
        check(program("UE-RUN", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
                  ends_with(path, "/SYSTEM/UE-RUN-C03.PROG"),
              "UE-RUN with one SYSTEM :PROG it fits: that program (MB63 run 2)");
        snprintf(p2, sizeof p2, "%s/SYSTEM/UE-RUN-C03.PROG", root);
        unlink(p2);
        /* The full name of a :PROG of the own user and of SYSTEM: the own one (instruction lane on lane 2,
         * 2026-12-23, user LANE2 with its own FILE-MAN-EN-C00:PROG and SYSTEM's: FILE-MAN-EN-C00 ran the
         * own; nd-lang docs/measurements/nd100-instruction-diffs-2026-12-23.md section 8; the order of
         * ND-60.128.5 p441). A shortened name that fits one of each was not measured and still stops. */
        file("LANE2", "FMBOTH-C00.PROG", "x");
        file("SYSTEM", "FMBOTH-C00.PROG", "x");
        check(program("FMBOTH-C00", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
                  ends_with(path, "/LANE2/FMBOTH-C00.PROG"),
              "the full name of an own :PROG and of SYSTEM's: the own one");
        check(program("FMBOTH", path, sizeof path, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
              "a shortened name of an own :PROG and of SYSTEM's: stops by name");
        snprintf(p2, sizeof p2, "%s/LANE2/FMBOTH-C00.PROG", root);
        unlink(p2);
        snprintf(p2, sizeof p2, "%s/SYSTEM/FMBOTH-C00.PROG", root);
        unlink(p2);
        /* Through 70B from an ND-100 program (UE-MENU-C00's "UE-RUN'"): nd-lang probe MPDC (lane 2, SYSTEM,
         * docs/measurements/lane-b-round11-2026-12-14.md section 3): with QQR-AA:PROG and QQR-BB:PROG, 70B "QQR"
         * printed "QQR" CR LF AMBIGUOUS FILE NAME CR LF, started nothing, P+1, and the program went on. Here LANE2
         * with the two of SYSTEM, as MB63 at @. The host's starter is not asked. */
        file("SYSTEM", "QQR-AA.PROG", "x");
        file("SYSTEM", "QQR-BB.PROG", "x");
        g_started = 0;
        mon_set_start_program(count_start);
        MonContext ctx;
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult rq = mon_command_line_nd100(&ctx, "QQR", 1, "CallCommand (70B)");
        mon_file_table_set_console(NULL);
        if (strcmp(out, "\"QQR\"\r\nAMBIGUOUS FILE NAME\r\n") != 0) printf("     got %d '%s'\n", (int)rq, out);
        check(rq == MON_SUCCESS && !ctx.halt_requested && !ctx.program_ended && g_started == 0 &&
                  strcmp(out, "\"QQR\"\r\nAMBIGUOUS FILE NAME\r\n") == 0,
              "70B QQR from an ND-100 program, two :PROG of SYSTEM: AMBIGUOUS FILE NAME, P+1, nothing started (MPDC 03)");
        mon_set_start_program(NULL);
        snprintf(p2, sizeof p2, "%s/SYSTEM/QQR-AA.PROG", root);
        unlink(p2);
        snprintf(p2, sizeof p2, "%s/SYSTEM/QQR-BB.PROG", root);
        unlink(p2);
        /* 321B function 7 in a program another program started (lane 2, nd-lang probes M2CS and MOZS,
         * lane2-commands/M2C.cmds, 2026-12-22): PMOZS run by PM2CS's 317B, with nothing set before, read 0 0, the
         * same as PMOZS typed at @. Here the caller starts, 317B starts QQS-A (the caller ends), QQS-A starts. */
        file("SYSTEM", "QQS-A.PROG", "x");
        g_started = 0;
        mon_set_start_program(count_start);
        /* nothing set before: the state the earlier checks left is not this one */
        mon_last_error_set(0u);
        mon_last_error_program_exit();
        mon_last_error_program_start();
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult rs = mon_command_line_nd100(&ctx, "QQS-A", 1, "ExecuteCommand (317B)");
        mon_file_table_set_console(NULL);
        mon_last_error_program_start();
        uint16_t le[3] = {7u, 7u, 7u};
        const uint32_t ln = mon_last_error_take(le);
        if (ln != 2u)
            printf("     got %d %u words\n", (int)rs, (unsigned)ln);
        check(rs == MON_SUCCESS && g_started == 1 && ln == 2u && le[0] == 0u && le[1] == 0u,
              "321B function 7 in a program started by 317B, nothing set before: 0 0 (M2CS, MOZS)");
        mon_set_start_program(NULL);
        snprintf(p2, sizeof p2, "%s/SYSTEM/QQS-A.PROG", root);
        unlink(p2);
        /* A program name with a user that is not there (ADA-INST-DD-A00's MODE file names (ADA-COMMON)...): lane 2 as
         * SYSTEM, nd-lang probe M2CU and lane2-commands/M2CU.cmds (2026-12-22). At @: the name in quotes, CR LF, NO SUCH
         * USER NAME IN MAIN DIRECTORY, CR LF, an empty line. Through 317B from an ND-100 program: the name in quotes,
         * CR LF, the text, CR LF, back at P+1, the program goes on, nothing started. */
        check(program("(QQNOUSER)ABC", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
                  strcmp(out, "\"(QQNOUSER)ABC\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n\r\n") ==
                      0,
              "(QQNOUSER)ABC at @: NO SUCH USER NAME IN MAIN DIRECTORY (M2CU)");
        g_started = 0;
        mon_set_start_program(count_start);
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult ru =
            mon_command_line_nd100(&ctx, "(QQNOUSER)ABC", 1, "ExecuteCommand (317B)");
        mon_file_table_set_console(NULL);
        if (strcmp(out, "\"(QQNOUSER)ABC\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n") != 0)
            printf("     got %d '%s'\n", (int)ru, out);
        check(ru == MON_SUCCESS && !ctx.halt_requested && !ctx.program_ended && g_started == 0 &&
                  strcmp(out, "\"(QQNOUSER)ABC\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n") == 0,
              "317B (QQNOUSER)ABC from an ND-100 program: the text, P+1, nothing started (M2CU)");
        mon_set_start_program(NULL);
        /* SET-FIL-ACC through 317B on a file of a user with no pages: nd-lang probe SFA317 on lane 2 (MON lane low's
         * boot 147, 2026-12-25, as SYSTEM, after CREATE-USER BPUN; new-planc tools/image/nd100-probes/SFA317.MAC): "SET-FIL-ACC
         * (BPUN)BACKUP-E:BPUN RWD,RWD,RWD", the line INST-BASY-I05 gives, printed CR LF, NO SPACE IN DEFAULT
         * DIRECTORIES, CR LF, and came back at P+1 with A D T X as loaded. Here RT has no pages (M170). */
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult rf = mon_command_line_nd100(&ctx, "SET-FIL-ACC (RT)BACKUP-E:BPUN RWD,RWD,RWD", 1,
                                                    "ExecuteCommand (317B)");
        mon_file_table_set_console(NULL);
        if (strcmp(out, "\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n") != 0 || ctx.halt_requested)
            printf("     got %d '%s' %s\n", (int)rf, out, ctx.halt_requested ? ctx.halt_reason : "");
        check(rf == MON_SUCCESS && !ctx.halt_requested && strcmp(out, "\r\nNO SPACE IN DEFAULT DIRECTORIES\r\n") == 0,
              "317B SET-FIL-ACC (RT)... from an ND-100 program, RT with no pages: the text, P+1 (SFA317, boot 147)");
        /* 317B of an empty :PROG (BUGS M42; nd-lang probe M2CE, lane2-commands/M2C.cmds, lane 2 as SYSTEM, rerun
         * 2026-12-22, session log): "EMPTYP", made by CREATE-FILE EMPTYP:PROG,0, printed CR LF, NO SUCH PAGE, CR LF;
         * 317B came back at P+1 and the caller went on; the next program after its MON 0 read 0 0 with 321B function
         * 7. The host's starter is not asked: a file of no pages is not started. */
        file("SYSTEM", "QQS-E.PROG", "");
        g_started = 0;
        mon_set_start_program(count_start);
        mon_last_error_set(0u);
        mon_last_error_program_exit();
        mon_last_error_program_start();
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult re = mon_command_line_nd100(&ctx, "QQS-E", 1, "ExecuteCommand (317B)");
        mon_file_table_set_console(NULL);
        if (strcmp(out, "\r\nNO SUCH PAGE\r\n") != 0 || g_started != 0) printf("     got %d '%s' started %d\n", (int)re, out, g_started);
        check(re == MON_SUCCESS && !ctx.halt_requested && !ctx.program_ended && g_started == 0 &&
                  strcmp(out, "\r\nNO SUCH PAGE\r\n") == 0,
              "317B of an empty :PROG: CR LF NO SUCH PAGE CR LF, P+1, the caller goes on, nothing started (M2CE)");
        mon_last_error_program_exit();
        mon_last_error_program_start();
        {
            uint16_t le2[3] = {7u, 7u, 7u};
            const uint32_t ln2 = mon_last_error_take(le2);
            check(ln2 == 2u && le2[0] == 0u && le2[1] == 0u,
                  "the program after the caller's end reads 0 0 with 321B function 7 (M2CE, MOZS)");
        }
        /* 70B of the same empty file on its own (nd-lang probe M70E, M2CE with MON 70, lane 2 as SYSTEM, 2026-12-22,
         * session log): the same CR LF NO SUCH PAGE CR LF, back at P+1, the caller went on, the next program read 0 0. */
        g_started = 0;
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult r7 = mon_command_line_nd100(&ctx, "QQS-E", 1, "CallCommand (70B)");
        mon_file_table_set_console(NULL);
        check(r7 == MON_SUCCESS && !ctx.halt_requested && !ctx.program_ended && g_started == 0 &&
                  strcmp(out, "\r\nNO SUCH PAGE\r\n") == 0,
              "70B of an empty :PROG: CR LF NO SUCH PAGE CR LF, P+1, nothing started (M70E)");
        mon_set_start_program(NULL);
        snprintf(p2, sizeof p2, "%s/SYSTEM/QQS-E.PROG", root);
        unlink(p2);
    }
    /* Lane 2 at @ (sintranx core round 16, 2026-12-13): LIST-REMOTE-NAMES (17), 21 and 25
     * characters, each "NAME", CR LF, TOO LONG PARAMETER, an empty line, @; EXIT is no command
     * and no file: NO SUCH FILE NAME. */
    check(program("LIST-REMOTE-NAMES", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"LIST-REMOTE-NAMES\"\r\nTOO LONG PARAMETER\r\n\r\n") == 0,
          "a name of 17 characters: TOO LONG PARAMETER");
    check(program("ABCDEFGHIJKLMNOPQRSTU", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ABCDEFGHIJKLMNOPQRSTU\"\r\nTOO LONG PARAMETER\r\n\r\n") == 0,
          "a name of 21 characters: TOO LONG PARAMETER");
    check(program("EXIT", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"EXIT\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "EXIT: NO SUCH FILE NAME");
    file("LANE2", "ONLYB.BPUN", "x");
    /* ZC with ZC:BPUN gave NO SUCH FILE NAME (nd-lang docs/measurements/bare-name-dom-2026-12-09.md) */
    check(program("ONLYB", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ONLYB\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          "a :BPUN is not found without its type");
}

/* A bare name with no type: :PROG first, then :SNX, in the same folders and the same order of
 * folders. A sintranx addition (owner, 2026-12-04), not SINTRAN III's own behaviour: where
 * SINTRAN would say NO SUCH FILE NAME, an existing NAME:SNX runs. :DOM still needs its type. */
/* A program load is an open for read (nd-lang docs/measurements/program-load-object-entry-2026-12-09.md,
 * lane 2 as SYSTEM, probes MONWI and MONWK): PMONWJ:PROG started by its name went from 0 to 1 time and
 * got a last-read date, then 2 and 3 by PLACE-PROGRAM and PMONWJ:PROG; DMAC-1915G:BPUN from 3 to 4. The
 * created and last-written dates stayed. */
static void test_program_load_counts(void) {
    MonFileInfo fi;
    char path[512], why[300];
    uint32_t created = 0, written = 0;
    printf("== a program load counts as an open for read ==\n");
    check(mon_file_info("LANE2", "MYPRO2:PROG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 0 &&
              fi.last_read.state == MON_FACT_NEVER,
          "MYPRO2:PROG before any load: opened 0 times, never read");
    created = fi.created.value;
    written = fi.last_written.value;
    check(program("MYPRO2", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/MYPRO2.PROG"), "MYPRO2 starts MYPRO2:PROG");
    check(mon_file_info("LANE2", "MYPRO2:PROG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1,
          "started by its name: opened 1 time");
    check(fi.last_read.state == MON_FACT_KNOWN && fi.last_read.value != 0u, "and a last-read date");
    check(fi.created.value == created && fi.last_written.value == written,
          "the created and last-written dates as they were");
    check(program("MYPRO2:PROG", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              mon_file_info("LANE2", "MYPRO2:PROG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 2,
          "started as MYPRO2:PROG: 2 times");
    check(mon_file_info("LANE2", "ZZ:BPUN", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN, "a :BPUN's count is known");
    {
        const uint32_t before = fi.times_opened.value;
        check(program("ZZ:BPUN", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
                  mon_file_info("LANE2", "ZZ:BPUN", &fi, why, sizeof why) == 0 &&
                  fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == before + 1u &&
                  fi.last_read.state == MON_FACT_KNOWN,
              "ZZ:BPUN started: 1 time more and a last-read date");
    }
}


/* A domain placed on the ND-500 counts its files as opened for read (nd-lang
 * docs/measurements/domain-load-object-entry-2026-12-09.md, lane 2 as SYSTEM, probes MONWL and
 * MONWM): ND PHELLO, ND HELLO and ND AUTOMAKE-500-C00 each added 1 to their :DOM's open count, set
 * its last-read date and set bit 0 of word 0 (110000B to 110001B, 100000B to 100001B), which stayed
 * set after other domains ran. The old-format LED-B03 added 1 to DESCRIPTION-FILE:DESC (word 0 as it
 * was) and to LED-B03:PSEG and :DSEG (word 0 bit 0 set), each with a last-read date. */
static void test_domain_load_counts(void) {
    MonFileInfo fi;
    MonDomainInfo d;
    uint8_t w[64];
    char why[300];
    printf("== a domain placed on the ND-500 counts as an open for read ==\n");
    file("LANE2", "PH.DOM", "hello\r\n");
    file("SYSTEM", "DESCRIPTION-FILE.DESC", "hello\r\n");
    file("SYSTEM", "LEDX.PSEG", "hello\r\n");
    file("SYSTEM", "LEDX.DSEG", "hello\r\n");
    file("SYSTEM", "LEDX.LINK", "hello\r\n");
    check(mon_file_info("LANE2", "PH:DOM", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 0,
          "PH:DOM before any load: its count is known, 0");
    check(mon_file_walk_entry("LANE2", "PH:DOM", w, why, sizeof why) == 0 && (w[1] & 1u) == 0u,
          "PH:DOM before any load: word 0 bit 0 clear");
    memset(&d, 0, sizeof d);
    snprintf(d.owner, sizeof d.owner, "LANE2");
    snprintf(d.name, sizeof d.name, "PH");
    d.known = 1;
    mon_config_set_domain(&d);
    check(mon_file_info("LANE2", "PH:DOM", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1 &&
              fi.last_read.state == MON_FACT_KNOWN && fi.last_read.value != 0u,
          "PH placed: PH:DOM opened 1 time, a last-read date");
    check(mon_file_walk_entry("LANE2", "PH:DOM", w, why, sizeof why) == 0 && (w[1] & 1u) == 1u,
          "PH placed: word 0 bit 0 set");
    mon_config_set_domain(NULL);
    check(mon_file_walk_entry("LANE2", "PH:DOM", w, why, sizeof why) == 0 && (w[1] & 1u) == 1u,
          "after the run: word 0 bit 0 still set");
    memset(&d, 0, sizeof d);
    snprintf(d.owner, sizeof d.owner, "SYSTEM");
    snprintf(d.name, sizeof d.name, "LEDX");
    snprintf(d.segment_owner, sizeof d.segment_owner, "SYSTEM");
    snprintf(d.segment_name, sizeof d.segment_name, "LEDX");
    d.old_format = 1;
    d.known = 1;
    mon_config_set_domain(&d);
    mon_config_set_domain(NULL);
    check(mon_file_info("SYSTEM", "DESCRIPTION-FILE:DESC", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1 &&
              fi.last_read.state == MON_FACT_KNOWN,
          "old-format LEDX placed: DESCRIPTION-FILE:DESC opened 1 time, a last-read date");
    check(mon_file_walk_entry("SYSTEM", "DESCRIPTION-FILE:DESC", w, why, sizeof why) == 0 && (w[1] & 1u) == 0u,
          "DESCRIPTION-FILE:DESC: word 0 bit 0 clear");
    check(mon_file_info("SYSTEM", "LEDX:PSEG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1 &&
              mon_file_walk_entry("SYSTEM", "LEDX:PSEG", w, why, sizeof why) == 0 && (w[1] & 1u) == 1u,
          "LEDX:PSEG opened 1 time, word 0 bit 0 set");
    check(mon_file_info("SYSTEM", "LEDX:DSEG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1 &&
              mon_file_walk_entry("SYSTEM", "LEDX:DSEG", w, why, sizeof why) == 0 && (w[1] & 1u) == 1u,
          "LEDX:DSEG opened 1 time, word 0 bit 0 set");
    /* A :LINK is not opened by placing or running its domain (MON lane high, lane-2 boot 458, row MHR29B, the pack
     * saved after LOGOUT, entries read with the ndfs library: COBOL-85-K01:LINK and HI-B:LINK kept 1 open and the
     * dates of their making after ND COBOL-85-K01 and ND HI-B ran, while their :PSEG and :DSEG went 1 up with later
     * read dates; BUGS M48). Its count is its real opens, as for any file. */
    check(mon_file_info("SYSTEM", "LEDX:LINK", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 0 &&
              fi.last_read.state != MON_FACT_UNKNOWN,
          "LEDX:LINK after LEDX was placed: its count is known, still 0");
}

/* A domain whose files cannot be counted makes only that load's files unknown (MON lane high, 2026-12-28).
 * Before, the reason was kept for the life of the process and every later :DOM, :PSEG, :DSEG and :DESC
 * count was unknown: sintranx m37 run sys-t13-m37 placed LINKAGE-LOADER (a :PSEG/:DSEG standard domain,
 * owner the logged-in SYSTEM) while (SYSTEM)DESCRIPTION-FILE:DESC was not there yet, and later the 215B
 * walk of INST-BASY-I04 stopped at (SYSTEM)AUTOMAKE-500-C00:DOM, a file that load never named (BUGS M258). */
static void test_domain_count_failure_is_local(void) {
    MonFileInfo fi;
    MonDomainInfo d;
    uint8_t w[64];
    char why[300];
    printf("== a domain count that fails makes only its own files unknown ==\n");
    check(!exists("LANE2", "DESCRIPTION-FILE.DESC"), "set-up: LANE2 has no DESCRIPTION-FILE:DESC");
    file("LANE2", "NODX.PSEG", "hello\r\n");
    file("LANE2", "NODX.DSEG", "hello\r\n");
    file("LANE2", "OTHX.DOM", "hello\r\n");
    memset(&d, 0, sizeof d);
    snprintf(d.owner, sizeof d.owner, "LANE2");
    snprintf(d.name, sizeof d.name, "NODX");
    snprintf(d.segment_owner, sizeof d.segment_owner, "LANE2");
    snprintf(d.segment_name, sizeof d.segment_name, "NODX");
    d.old_format = 1;
    d.known = 1;
    mon_config_set_domain(&d);
    mon_config_set_domain(NULL);
    check(mon_file_info("LANE2", "NODX:PSEG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_UNKNOWN,
          "NODX placed with no DESCRIPTION-FILE:DESC: NODX:PSEG's count is unknown");
    check(mon_file_info("LANE2", "NODX:DSEG", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_UNKNOWN,
          "and NODX:DSEG's");
    check(mon_file_info("LANE2", "OTHX:DOM", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 0,
          "OTHX:DOM, which that load did not name: its count is known, 0");
    check(mon_file_walk_entry("LANE2", "OTHX:DOM", w, why, sizeof why) == 0,
          "OTHX:DOM's walk entry is given");
    memset(&d, 0, sizeof d);
    snprintf(d.owner, sizeof d.owner, "LANE2");
    snprintf(d.name, sizeof d.name, "OTHX");
    d.known = 1;
    mon_config_set_domain(&d);
    mon_config_set_domain(NULL);
    check(mon_file_info("LANE2", "OTHX:DOM", &fi, why, sizeof why) == 0 &&
              fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1,
          "OTHX placed after it: OTHX:DOM opened 1 time");
}

static void test_program_snx(void) {
    char path[512], why[300];
    printf("== a bare name finds NAME:SNX after :PROG (sintranx addition) ==\n");
    file("LANE2", "GAME.SNX", "x");
    file("SYSTEM", "SYSSNX.SNX", "x");
    file("LANE2", "MYPROG.SNX", "x");
    check(program("GAME", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/GAME.SNX"), "GAME is the own GAME:SNX");
    check(program("GA A,B", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/GAME.SNX"), "GA, shortened, is GAME:SNX");
    check(program("SYSSNX", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/SYSTEM/SYSSNX.SNX"), "SYSSNX is SYSTEM's SYSSNX:SNX");
    check(program("MYPROG", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/MYPROG.PROG"), ":PROG before :SNX");
    check(program("HELLO", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"HELLO\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          ":DOM is still not looked at without its type");
    file("LANE2", "GAMMA.SNX", "x");
    check(program("GA", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"GA\"\r\nAMBIGUOUS FILE NAME\r\n\r\n") == 0,
          "GA with GAME:SNX and GAMMA:SNX: AMBIGUOUS FILE NAME");
    check(program("(LANE2)GAME:SNX", path, sizeof path, why, sizeof why) ==
              MON_COMMAND_START_PROGRAM && ends_with(path, "/LANE2/GAME.SNX"), "with its type");
}

/* A bare name finds NAME:DOM where SINTRAN III would say NO SUCH FILE NAME: the owner's extension
 * (2026-12-09), not SINTRAN III's behaviour, on only when the host asks (mon_file_set_program_dom).
 * :PROG and :SNX come first, the folders and their order and the shortening are :PROG's, and a
 * command name never gets that far (mon_command_begin answers it before any file is looked at). */
static void test_program_dom(void) {
    char path[512], why[300];
    MonCommandStep step;
    printf("== a bare name finds NAME:DOM after :PROG and :SNX (owner extension) ==\n");
    file("LANE2", "DGAME.DOM", "x");
    file("LANE2", "ZBOTH.PROG", "x");
    file("LANE2", "ZBOTH.DOM", "x");
    file("LANE2", "FMAC-1408D.DOM", "x");
    file("LANE2", "WHO.DOM", "x");
    file("LANE2", "LI.DOM", "x");
    file("SYSTEM", "TWICE.DOM", "x");
    file("LANE2", "TWICE.DOM", "x");
    check(program("DGAME", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"DGAME\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          "off by default: DGAME:DOM is not looked at");
    mon_file_set_program_dom(1);
    check(program("HELLO", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/SYSTEM/HELLO.DOM"), "HELLO is SYSTEM's HELLO:DOM");
    check(program("DGAME A,B", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/DGAME.DOM"), "DGAME is the own DGAME:DOM");
    check(program("DGA", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/DGAME.DOM"), "DGA, shortened, is DGAME:DOM");
    check(program("ZBOTH", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZBOTH.PROG"), ":PROG before :DOM");
    check(program("FMAC-1408D", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/SYSTEM/FMAC-1408D.PROG"), "SYSTEM's :PROG before the own :DOM");
    check(program("GAME", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/GAME.SNX"), ":SNX before :DOM");
    check(program("TWICE", path, sizeof path, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
              out_len == 0, "a :DOM of the own user and of SYSTEM stops by name, as for :PROG");
    file("LANE2", "DGAMMA.DOM", "x");
    check(program("DGA", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"DGA\"\r\nAMBIGUOUS FILE NAME\r\n\r\n") == 0,
          "DGA with DGAME:DOM and DGAMMA:DOM: AMBIGUOUS FILE NAME");
    check(program("NODOMHERE", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"NODOMHERE\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          "no file at all: NO SUCH FILE NAME");
    mon_file_table_set_console(&console);
    out_len = 0;
    out[0] = '\0';
    check(mon_command_begin("WHO", NULL, 0, &step) != MON_COMMAND_NO_SUCH,
          "WHO (WHO-IS-ON) is the command, not LANE2's WHO:DOM");
    out_len = 0;
    out[0] = '\0';
    check(mon_command_begin("LI", NULL, 0, &step) != MON_COMMAND_NO_SUCH,
          "LI (an ambiguous command) is not LANE2's LI:DOM");
    mon_file_table_set_console(NULL);
    /* :BPUN (the same owner extension, its own switch): after :PROG, before :SNX and :DOM */
    file("LANE2", "ZCB.BPUN", "x");
    file("LANE2", "ZCB.DOM", "x");
    file("LANE2", "ZBOTH.BPUN", "x");
    file("LANE2", "GAME.BPUN", "x");
    check(program("ZCB", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZCB.DOM"), "bpun off: ZCB is ZCB:DOM");
    mon_file_set_program_bpun(1);
    check(program("ONLYB", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ONLYB.BPUN"), "ONLYB is the own ONLYB:BPUN");
    check(program("ZCB", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZCB.BPUN"), ":BPUN before :DOM");
    check(program("ZBOTH", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/ZBOTH.PROG"), ":PROG before :BPUN");
    check(program("GAME", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/GAME.BPUN"), ":BPUN before :SNX");
    mon_file_set_program_bpun(0);
    mon_file_set_program_dom(0);
}

/* Capitals (sintranx BUGS S35), lane 2 2026-12-04 as LANE2 (sintranx
 * src/docs/measurements-command-class-and-case.md section 2): file names in parameters and in
 * answers are taken in capitals, a word that is no command is quoted whole in capitals with its
 * type and directory, a missing file in a refusal likewise. The echo is the shell's, not here. */
static void test_capitals(void) {
    char path[512], why[300];
    printf("== capitals in names (S35) ==\n");
    check(program("xyzzy", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"XYZZY\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "xyzzy quoted as XYZZY");
    check(program("Zork", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ZORK\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "Zork quoted as ZORK");
    check(program("abc:prog", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ABC:PROG\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "abc:prog as ABC:PROG");
    check(program("(lane2)abc", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"(LANE2)ABC\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          "(lane2)abc as (LANE2)ABC");
    check(program("myprog", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/MYPROG.PROG"), "myprog finds MYPROG:PROG");
    expect_text(mon_command_list_files, "abcdef:data,terminal", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n", "abcdef:data,terminal");
    expect_text(mon_command_create_file, "new1x:symb,0", MON_COMMAND_DONE, "", "cr-fi new1x:symb,0");
    check(exists("LANE2", "NEW1X.SYMB"), "NEW1X:SYMB made");
    expect_text(mon_command_create_file, "MixEd:Symb,0", MON_COMMAND_DONE, "", "MixEd:Symb,0");
    check(exists("LANE2", "MIXED.SYMB"), "MIXED:SYMB made");
    /* CREATE-FILE XMSG-IN-L:OUTP 0 through 70B (XMSG-IN-L03, sintranx BUGS S85): a space before the page count
     * as a comma; made the file and printed nothing, again FILE ALREADY EXISTS (nd-lang probe MOYD on lane 2,
     * docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md). */
    expect_text(mon_command_create_file, " xmsg-in-l:outp 0", MON_COMMAND_DONE, "", "cr-fi xmsg-in-l:outp 0");
    check(exists("LANE2", "XMSG-IN-L.OUTP"), "XMSG-IN-L:OUTP made");
    /* RENAME-FILE through 70B from an ND-100 program (the UE installer, lines 963 and 1011: RENAME-FILE <a> <b>).
     * nd-lang probe MUE1 case 13 on lane 2, SYSTEM (docs/measurements/ue-installer-commands-lane2-2026-12-21.md
     * section 1): MUE1A:DATA MUE1B:DATA renamed it, printed nothing, P+1. No error answer was measured through 70B:
     * each stops by name (BUGS M177). */
    {
        const MonCommandFn rn = mon_command_at_door("RENAME-FILE", MON_DOOR_70B_ND100);
        check(rn != NULL, "MUE1 13: RENAME-FILE has a 70B door");
        if (rn)
        {
            char why2[200];
            file("LANE2", "QQRA.DATA", "");
            expect_text(rn, " QQRA:DATA QQRB:DATA", MON_COMMAND_DONE, "",
                        "MUE1 13: 70B RENAME-FILE a b");
            check(!exists("LANE2", "QQRA.DATA") && exists("LANE2", "QQRB.DATA"),
                  "MUE1 13: renamed");
            check(run(rn, " QQRA:DATA QQRC:DATA", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED &&
                      out_len == 0,
                  "70B RENAME-FILE of a file not there: no error answer measured through 70B, "
                  "stops by name");
        }
    }
    /* ENABLE-TERM-HAND B,,U through 70B (CASTLE; nd-lang probe MOZW case 3 on lane 2,
     * docs/measurements/round19-lane2-2026-12-13.md section 9) */
    {
        const MonCommandFn et = mon_command_at_door("ENABLE-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        check(et != NULL, "MOZW: ENABLE-TERMINATION-HANDLING has a 70B door");
        if (et) {
            expect_text(et, " B,,U", MON_COMMAND_DONE, "\r\n\r\nNO TERMINATION DEFINED!\r\n",
                        "MOZW 3: 70B ENABLE-TERM-HAND B,,U");
            char why2[200];
            check(run(et, " RT,1", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "70B ENABLE-TERM-HAND RT,1: not measured, stops by name");
            /* The comma right after the command name (210733C00-IN's line ENABLE-TERMINATION-HANDLING,B,,,) is a
             * separator, as DISABLE's ,B,,, (M2DTH); with nothing defined ,B,,,, printed NO TERMINATION DEFINED!
             * through 70B (lane B, probe METH, 2026-12-22). */
            expect_text(et, ",B,,,", MON_COMMAND_DONE, "\r\n\r\nNO TERMINATION DEFINED!\r\n",
                        "70B ENABLE-TERM-HAND ,B,,,: the comma after the name is a separator");
            expect_text(et, ",B,,,,", MON_COMMAND_DONE, "\r\n\r\nNO TERMINATION DEFINED!\r\n",
                        "70B ENABLE-TERM-HAND ,B,,,, with nothing defined (METH)");
            check(run(et, ",B,,,X", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "70B ENABLE-TERM-HAND ,B,,,X: a fourth parameter not empty, stops by name");
        }
    }
    /* OPERATOR, HOLD and SET-TEMPORARY-FILE through 70B from an ND-100 program (nd-lang probes MPAF and MPAE on
     * lane 2, docs/measurements/round22-lane2-2026-12-13.md sections 1 and 2) */
    {
        const MonCommandFn op = mon_command_at_door("OPERATOR", MON_DOOR_70B_ND100);
        check(op != NULL, "MPAF: OPERATOR has a 70B door");
        if (op) {
            char why2[200];
            const int r = run(op, " HELLO FROM MPAF", why2, sizeof why2);
            const char* tail = ":\r\nHELLO FROM MPAF\r\n";
            check(r == MON_COMMAND_DONE && out_len > strlen(tail) && strncmp(out, "\r\n***", 5) == 0 &&
                      strstr(out, " TERMINAL      1:\r\n") != NULL && strcmp(out + out_len - strlen(tail), tail) == 0,
                  "MPAF 1: 70B OPERATOR HELLO FROM MPAF, one CR LF after the text");
            check(run(op, "", why2, sizeof why2) == MON_COMMAND_ASK && out_len == 0 && strcmp(why2, "MESSAGE: ") == 0,
                  "MPAP 1: 70B OPERATOR with no text asks MESSAGE: (lane 2)");
        }
        const MonCommandFn hd = mon_command_at_door("HOLD", MON_DOOR_70B_ND100);
        check(hd != NULL, "MPAF: HOLD has a 70B door");
        if (hd) {
            char why2[200];
            check(run(hd, " 1,1", why2, sizeof why2) == MON_COMMAND_WAIT && out_len == 0 &&
                      mon_command_hold_wait_ms() == mon_clock_hold_ms(1, 1),
                  "MPAF 2: 70B HOLD 1,1 prints nothing and waits one basic time unit");
            check(run(hd, " 2,2", why2, sizeof why2) == MON_COMMAND_WAIT && out_len == 0 &&
                      mon_command_hold_wait_ms() == mon_clock_hold_ms(2, 2),
                  "MPAF 3: 70B HOLD 2,2 prints nothing and waits two seconds");
            /* M317H on lane 2 (MON lane low's boot 33, SYSTEM, WSL ~/mlow-keep/b33-emulator.err): 317B "HOLD 0,2"
             * went to 104B with 0 and 2, both back at P+1 with A D T X as loaded, nothing printed, 1 basic time
             * unit gone */
            check(run(hd, " 0,2", why2, sizeof why2) == MON_COMMAND_DONE && out_len == 0,
                  "M317H: 317B HOLD 0,2 prints nothing and comes back at once (lane 2, boot 33)");
            check(run(hd, " 0,1", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "70B HOLD 0,1: not measured from a program, stops by name");
            check(run(hd, " 1", why2, sizeof why2) == MON_COMMAND_ASK && strcmp(why2, "TIME UNIT: ") == 0,
                  "MPAP 2: 70B HOLD 1 asks TIME UNIT: (lane 2)");
            check(run(hd, "", why2, sizeof why2) == MON_COMMAND_ASK && strcmp(why2, "NO. OF UNITS: ") == 0,
                  "MPAP 3: 70B HOLD alone asks NO. OF UNITS: (lane 2)");
        }
        const MonCommandFn st = mon_command_at_door("SET-TEMPORARY-FILE", MON_DOOR_70B_ND100);
        check(st != NULL, "MPAE: SET-TEMPORARY-FILE has a 70B door");
        if (st) {
            char why2[200];
            expect_text(st, " \"(LANE2)TMPNEW:TEMP\"", MON_COMMAND_DONE, "", "MPAE 3: a new file in quotes, nothing printed");
            check(exists("LANE2", "TMPNEW.TEMP"), "MPAE 3: TMPNEW:TEMP made");
            expect_text(st, " tmpnew:temp", MON_COMMAND_DONE, "\r\nFILE TYPE ALREADY DEFINED\r\n",
                        "the new file is marked: not in quotes, FILE TYPE ALREADY DEFINED (MPAE 4's answer)");
            expect_text(st, " \"(LANE2)TMPNEW:TEMP\"", MON_COMMAND_DONE, "\r\nFILE ALREADY EXISTS\r\n",
                        "MPAE 1: a file that is there, in quotes: FILE ALREADY EXISTS");
            expect_text(st, " \"TMPNEW:TEMP\"", MON_COMMAND_DONE, "\r\nFILE ALREADY EXISTS\r\n",
                        "MPAE 2: the same with no user part");
            /* nd-lang probe MPBR case 03 (ADA-INST-DD-A00's line, docs/measurements/lane-b-round7-2026-12-14.md
             * section 4): SET-TEMPORARY-FILE,"(SYSTEM)INSTALL-ADA:TEMP", a comma after the command word, no such
             * file: nothing printed, P+1, A D T X as loaded, and the file was on the pack afterwards */
            expect_text(st, ",\"(LANE2)TMPCOM:TEMP\"", MON_COMMAND_DONE, "",
                        "MPBR 03: a comma, then a new file in quotes: nothing printed");
            check(exists("LANE2", "TMPCOM.TEMP"), "MPBR 03: TMPCOM:TEMP made");
            expect_text(st, " mozw1:data", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MOZW 2: not in quotes, no such file: NO SUCH FILE NAME");
            file("LANE2", "TMPOLD.DATA", "");
            check(run(st, " tmpold:data", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "70B SET-TEMPORARY-FILE of a file that can be marked, not in quotes: not measured, stops by name");
            check(run(st, " \"NOTYPE\"", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
                      !exists("LANE2", "NOTYPE.DATA") && !exists("LANE2", "NOTYPE.SYMB"),
                  "70B SET-TEMPORARY-FILE of a new file with no type: not measured, nothing made");
        }
    }
    /* COPY-FILE through 70B from an ND-100 program (nd-lang probes MOYA cases 05 and 06, MOYJ, on lane 2,
     * docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md): a new destination in quotes and a space
     * between the names copied and printed nothing, onto the file now there the same; a source not there
     * printed it quoted and NO SUCH FILE NAME. */
    {
        const MonCommandFn cf = mon_command_at_door("COPY-FILE", MON_DOOR_70B_ND100);
        check(cf != NULL, "COPY-FILE has a 70B door");
        if (cf) {
            expect_text(cf, " \"cpyb:symb\" abcdef:data", MON_COMMAND_DONE, "", "70B COPY-FILE \"CPYB:SYMB\" ABCDEF:DATA");
            check(exists("LANE2", "CPYB.SYMB"), "CPYB:SYMB made");
            expect_text(cf, " cpyb:symb abcdef:data", MON_COMMAND_DONE, "", "70B COPY-FILE onto CPYB:SYMB");
            expect_text(cf, " cpyb:symb nosuch:data", MON_COMMAND_DONE,
                        "\r\n\"NOSUCH:DATA\"\r\nNO SUCH FILE NAME\r\n", "70B COPY-FILE from a file not there");
        }
    }
    /* APPEND-SPOOLING-FILE through 70B from an ND-100 program (nd-lang probe MPBT, lane 2, SYSTEM,
     * docs/measurements/lane-b-round8-2026-12-14.md section 1): the peripheral file is looked up first (S3FS
     * 165161B: GFILI, then the object's peripheral bit), with :SYMB the type when none is given. Only QQT2:SYMB
     * there: NOT PERIPHERAL FILE; only QQT3:DATA there, no file at all, or HELP:PROG not there: NO SUCH FILE NAME;
     * each printed between CR LF and CR LF, P+1. */
    {
        const MonCommandFn ap = mon_command_at_door("APPEND-SPOOLING-FILE", MON_DOOR_70B_ND100);
        check(ap != NULL, "APPEND-SPOOLING-FILE has a 70B door");
        if (ap) {
            char why2[200];
            file("LANE2", "QQT1.DATA", "");
            file("LANE2", "QQT2.SYMB", "");
            file("LANE2", "QQT3.DATA", "");
            expect_text(ap, " QQT2 QQT1:DATA,1,", MON_COMMAND_DONE, "\r\nNOT PERIPHERAL FILE\r\n",
                        "MPBT 03: no type given, only QQT2:SYMB there: NOT PERIPHERAL FILE");
            expect_text(ap, " QQT3 QQT1:DATA,1,", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MPBT 06: no type given, only QQT3:DATA there: NO SUCH FILE NAME");
            expect_text(ap, " QQTX QQT1:DATA,1,", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MPBT 07: no such file: NO SUCH FILE NAME");
            expect_text(ap, " qqt3:data QQT1:DATA,1,", MON_COMMAND_DONE, "\r\nNOT PERIPHERAL FILE\r\n",
                        "the type given: QQT3:DATA found, NOT PERIPHERAL FILE");
            check(run(ap, " LINE-PRINTER QQT1:DATA,1,", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "MPBL 06: LINE-PRINTER (it asks for the text): not built, stops by name");
        }
    }
    /* DISABLE-TERMINATION-HANDLING,B,,, through 317B (one body with 70B) from an ND-100 program, the UE installer's line
     * (nd-lang probe M2DTH with tools/image/lane2-commands/M2DTH.cmds, lane 2, SYSTEM, 2026-12-22): with no termination
     * defined CR LF CR LF NO TERMINATION DEFINED! CR LF; after DEFINE-TERMINATION-HANDLING B,@DATCL and ENABLE B,, CR LF
     * USER-BREAK TERMINATION DISABLED CR LF CR LF FATAL-ERROR TERMINATION DISABLED CR LF; P+1, A D T X as loaded. */
    {
        const MonCommandFn dt =
            mon_command_at_door("DISABLE-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        check(dt != NULL, "M2DTH: DISABLE-TERMINATION-HANDLING has a 70B door");
        check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "M2DTH: SYSTEM");
        mon_config_set_current_user("SYSTEM");
        if (dt)
        {
            expect_text(dt, ",B,,,", MON_COMMAND_DONE, "\r\n\r\nNO TERMINATION DEFINED!\r\n",
                        "M2DTH 1: DISABLE ,B,,, with nothing defined");
            mon_system()->term_count = 1;
            mon_session()->bg_term = 3;
            expect_text(
                dt, ",B,,,", MON_COMMAND_DONE,
                "\r\nUSER-BREAK TERMINATION DISABLED\r\n\r\nFATAL-ERROR TERMINATION DISABLED\r\n",
                "M2DTH 1 after DEFINE and ENABLE: both DISABLED lines");
            check(mon_session()->bg_term == 0,
                  "M2DTH: DISABLE ,B,,, clears both flags (DITRM puts 0 where ENTRM puts 1)");
            char why2[200];
            check(run(dt, ",B,,U", why2, sizeof why2) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
                  "70B DISABLE ,B,,U: not measured, stops by name");
            mon_system()->term_count = 0;
            mon_session()->bg_term = 0;
        }
    }
    /* With a termination defined, through 317B (one body with 70B) from an ND-100 program (nd-lang probe M317T, the
     * installers 210733C00-IN, 210636C00-IN-EN and COS-BAS-IN-E04; lane 2 base8, SYSTEM, MON lane low boot 18
     * 2026-12-25, the bytes from ND100X_INPUT_TRACE): after DEFINE-TERMINATION-HANDLING BACKGROUND
     * (SYSTEM)BRF-LINKER-C01:PROG ?/CONT, ENABLE BACKGROUND,,, and ,B,,, and ,B,,,, each printed CR LF USER-BREAK
     * TERMINATION ENABLED CR LF CR LF FATAL-ERROR TERMINATION ENABLED CR LF; LIST ,B,TERMINAL printed CR LF CR LF and
     * the command with no line end after it; P+1, A D T X as loaded each time. */
    {
        const MonCommandFn et = mon_command_at_door("ENABLE-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        const MonCommandFn lt = mon_command_at_door("LIST-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        static const char enabled[] =
            "\r\nUSER-BREAK TERMINATION ENABLED\r\n\r\nFATAL-ERROR TERMINATION ENABLED\r\n";
        check(et != NULL && lt != NULL, "M317T: ENABLE and LIST have a 70B door");
        check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "M317T: SYSTEM");
        mon_config_set_current_user("SYSTEM");
        if (et && lt)
        {
            snprintf(mon_system()->term_commands[0], sizeof mon_system()->term_commands[0], "%s",
                     "(SYSTEM)BRF-LINKER-C01:PROG ?/CONT");
            mon_system()->term_count = 1;
            mon_session()->bg_term = 0;
            expect_text(et, " BACKGROUND,,,", MON_COMMAND_DONE, enabled, "M317T 2: ENABLE BACKGROUND,,, defined");
            check(mon_session()->bg_term == 3, "M317T 2: ENABLE sets both flags (ENTRM puts 1 where DITRM puts 0)");
            expect_text(et, ",B,,,", MON_COMMAND_DONE, enabled, "M317T 3: ENABLE ,B,,, defined");
            expect_text(et, ",B,,,,", MON_COMMAND_DONE, enabled, "M317T 4: ENABLE ,B,,,, defined");
            expect_text(lt, ",B,TERMINAL", MON_COMMAND_DONE, "\r\n\r\n(SYSTEM)BRF-LINKER-C01:PROG ?/CONT",
                        "M317T 6: LIST ,B,TERMINAL defined: no line end after the command");
            char why3[200];
            check(run(lt, " BACKGROUND (SYSTEM)TEMP-FILE-1D:TEMP", why3, sizeof why3) == MON_COMMAND_NOT_SUPPORTED,
                  "M317T 5: LIST to a file with a termination defined: the bytes not read, stops by name");
            mon_system()->term_count = 0;
            mon_session()->bg_term = 0;
        }
    }
    /* LIST-TERMINATION-HANDLING through 70B from an ND-100 program (nd-lang probe MSLT, lane 2, SYSTEM,
     * docs/measurements/list-termination-70b-lane2-2026-12-20.md; sintranx BUGS S117, the UE installer's
     * 'LIST-TERMINATION-HANDLING,B,(SYSTEM)TEMP-FILE-36D:TEMP'): no termination defined. To the terminal (B,TERMINAL,
     * RT,TERMINAL, BACKGROUND,TERMINAL and B, with no file) CR LF CR LF NO TERMINATION DEFINED! CR LF; to a file the
     * same 29 bytes with even parity and nothing printed; a file not there: CR LF NO SUCH FILE NAME CR LF. */
    {
        const MonCommandFn lt = mon_command_at_door("LIST-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        static const char none[] = "\r\n\r\nNO TERMINATION DEFINED!\r\n";
        check(lt != NULL, "LIST-TERMINATION-HANDLING has a 70B door");
        check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "MSLT: SYSTEM");
        mon_config_set_current_user("SYSTEM");
        if (lt) {
            expect_text(lt, ",B,TERMINAL", MON_COMMAND_DONE, none, "MSLT 01: B,TERMINAL");
            expect_text(lt, ",RT,TERMINAL", MON_COMMAND_DONE, none, "MSLT 06: RT,TERMINAL");
            expect_text(lt, ",BACKGROUND,TERMINAL", MON_COMMAND_DONE, none, "MSLT 07: BACKGROUND,TERMINAL");
            expect_text(lt, ",B,", MON_COMMAND_DONE, none, "MSLT 11: B, with no output file");
            expect_text(lt, ",B,(SYSTEM)NOSUCH:DATA", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MSLT 05: a file not there: NO SUCH FILE NAME");
            expect_text(lt, ",B,\"MSLT1:DATA\"", MON_COMMAND_DONE, "", "MSLT 02: a new file: nothing printed");
            file("SYSTEM", "TEMP-FILE-36D.TEMP", "OLD TEXT THAT IS LONGER THAN THE LIST IS, TO BE CUT");
            expect_text(lt, ",B,(SYSTEM)TEMP-FILE-36D:TEMP", MON_COMMAND_DONE, "", "MSLT 04: the file there: nothing printed");
            for (int q = 0; q < 2; q++) {
                char host[512];
                unsigned char u[80];
                (void)snprintf(host, sizeof host, "%s/SYSTEM/%s", root, q ? "TEMP-FILE-36D.TEMP" : "MSLT1.DATA");
                FILE* fp = fopen(host, "rb");
                const size_t got = fp ? fread(u, 1, sizeof u, fp) : 0;
                if (fp) fclose(fp);
                /* a file the host keeps 7-bit (ndfs.parity set, as a new file is made) holds the bytes without the
                 * parity bit; the guest reads them with it (mon_xat.h) */
                char xwhy[200];
                const int kept7 = mon_xat_get_bool(host, MON_XAT_PARITY_KEY, xwhy, sizeof xwhy) == 1;
                int same = got == sizeof none - 1u;
                for (size_t i = 0; same && i < got; i++)
                    same = (u[i] & 0177) == (unsigned char)none[i] &&
                           (kept7 ? (u[i] & 0200) == 0 : !(__builtin_parity(u[i] & 0377) & 1));
                check(same, q ? "MSLT 04: TEMP-FILE-36D:TEMP holds the 29 bytes, even parity"
                              : "MSLT 02: MSLT1:DATA holds the 29 bytes, even parity");
            }
            /* SIBAS's installer INST-SIB-100-F02 through 317B: spaces between the parameters (nd-lang probe MSLU, lane 2,
             * SYSTEM, MON lane low 2026-12-23, WSL ~/laneB-keep/qmslu): BACKGROUND to a file there and B to a new file
             * printed nothing and each file held the same 29 bytes; BACKGROUND TERMINAL the terminal text; a file not
             * there and, with commas, MSLU2:DATA not there: NO SUCH FILE NAME. BACKGROUND alone asked OUTPUT FILE: */
            file("SYSTEM", "TEMP-FILE-36D.TEMP", "OLD TEXT THAT IS LONGER THAN THE LIST IS, TO BE CUT");
            expect_text(lt, " BACKGROUND (SYSTEM)TEMP-FILE-36D:TEMP", MON_COMMAND_DONE, "",
                        "MSLU 02: BACKGROUND (SYSTEM)TEMP-FILE-36D:TEMP with spaces: nothing printed");
            expect_text(lt, " BACKGROUND TERMINAL", MON_COMMAND_DONE, none, "MSLU 03: BACKGROUND TERMINAL with spaces");
            expect_text(lt, " B \"MSLU1:DATA\"", MON_COMMAND_DONE, "", "MSLU 04: B and a new file with spaces");
            expect_text(lt, " BACKGROUND (SYSTEM)NOSUCH:DATA", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MSLU 05: BACKGROUND and a file not there: NO SUCH FILE NAME");
            expect_text(lt, ",BACKGROUND,MSLU2:DATA", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MSLU 06: ,BACKGROUND, and a file not there: NO SUCH FILE NAME");
            for (int q = 0; q < 2; q++) {
                char host[512];
                unsigned char u[80];
                (void)snprintf(host, sizeof host, "%s/SYSTEM/%s", root, q ? "TEMP-FILE-36D.TEMP" : "MSLU1.DATA");
                FILE* fp = fopen(host, "rb");
                const size_t got = fp ? fread(u, 1, sizeof u, fp) : 0;
                if (fp) fclose(fp);
                int same = got == sizeof none - 1u;
                for (size_t i = 0; same && i < got; i++) same = (u[i] & 0177) == (unsigned char)none[i];
                check(same, q ? "MSLU 02: TEMP-FILE-36D:TEMP holds the 29 bytes"
                              : "MSLU 04: MSLU1:DATA holds the 29 bytes");
            }
            /* The asking forms through 317B (nd-lang probes MSLV and MSLW, lane 2, SYSTEM, 2026-12-23, WSL
             * ~/laneB-keep/qmslv and qmslw): BACKGROUND alone asked OUTPUT FILE: ; answered with a file there: nothing
             * printed and the 29 bytes in it; answered empty: the terminal text. command_ask gives the door the
             * parameters with ",<answer>" after them (mon_command_ask_params_nd100). */
            {
                char w[300], given[200];
                check(run(lt, " BACKGROUND", w, sizeof w) == MON_COMMAND_ASK && strcmp(w, "OUTPUT FILE: ") == 0,
                      "MSLW 05: BACKGROUND alone asks OUTPUT FILE: ");
                check(mon_command_empty_answer_is_parameter_nd100("LIST-TERMINATION-HANDLING"),
                      "MSLV 04: an empty answer to OUTPUT FILE: is a parameter");
                mon_command_ask_params_nd100("LIST-TERMINATION-HANDLING", "BACKGROUND", given, sizeof given);
                char p2[240];
                file("SYSTEM", "MSLW1.DATA", "OLD TEXT THAT IS LONGER THAN THE LIST IS, TO BE CUT");
                (void)snprintf(p2, sizeof p2, "%s,MSLW1:DATA", given);
                expect_text(lt, p2, MON_COMMAND_DONE, "", "MSLW 05: answered MSLW1:DATA: nothing printed");
                (void)snprintf(p2, sizeof p2, "%s,", given);
                expect_text(lt, p2, MON_COMMAND_DONE, none, "MSLV 04: answered empty: the terminal text");
                char host[512];
                unsigned char u[80];
                (void)snprintf(host, sizeof host, "%s/SYSTEM/MSLW1.DATA", root);
                FILE* fp = fopen(host, "rb");
                const size_t got = fp ? fread(u, 1, sizeof u, fp) : 0;
                if (fp) fclose(fp);
                int same = got == sizeof none - 1u;
                for (size_t i = 0; same && i < got; i++) same = (u[i] & 0177) == (unsigned char)none[i];
                check(same, "MSLW 05: MSLW1:DATA holds the 29 bytes");
                check(run(lt, " RT", w, sizeof w) == MON_COMMAND_NOT_SUPPORTED,
                      "RT alone through 317B: not measured, stops by name");
            }
        }
        mon_config_set_current_user("LANE2");
        check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "MSLT: LANE2 again");
    }
    /* CREATE-FILE NAME, with one comma through 317B (nd-lang probes MSLW and MSLV, lane 2, SYSTEM, 2026-12-23):
     * NUMBER OF PAGES: asked; 3 made a file of 3 pages and an empty answer one of 0 pages, nothing printed; X NOT
     * DECIMAL NUMBER; a file there FILE ALREADY EXISTS; the name in quotes asked too, then ILLEGAL CHARACTER IN
     * PARAMETER and nothing made. Each back at P+1 with D T X as loaded. */
    {
        const MonCommandFn cf = mon_command_at_door("CREATE-FILE", MON_DOOR_70B_ND100);
        check(cf != NULL, "CREATE-FILE has a 70B door");
        if (cf) {
            static const struct { const char* given; const char* answer; const char* printed; const char* what; } g[] = {
                {"MSW1:DATA,", "3", "", "MSLW 01: NAME, answered 3: nothing printed"},
                {"MSW2:DATA,", "", "", "MSLW 02: NAME, answered empty: nothing printed"},
                {"MSW3:DATA,", "X", "\r\nNOT DECIMAL NUMBER\r\n", "MSLW 03: answered X: NOT DECIMAL NUMBER"},
                {"MSW1:DATA,", "2", "\r\nFILE ALREADY EXISTS\r\n", "MSLW 04: a file there: FILE ALREADY EXISTS"},
                {"\"MSW4:DATA\",", "3", "\r\nILLEGAL CHARACTER IN PARAMETER\r\n",
                 "MSLV 01: the name in quotes: ILLEGAL CHARACTER IN PARAMETER after the answer"},
            };
            check(mon_command_empty_answer_is_parameter_nd100("CREATE-FILE"),
                  "MSLW 02: an empty answer to NUMBER OF PAGES: is a parameter");
            for (size_t k = 0; k < sizeof g / sizeof g[0]; k++) {
                char w[300], given[200], p2[240];
                const int asked = run(cf, g[k].given, w, sizeof w);
                check(asked == MON_COMMAND_ASK && strcmp(w, "NUMBER OF PAGES: ") == 0 && out[0] == '\0',
                      "MSLW: NAME, asks NUMBER OF PAGES: ");
                mon_command_ask_params_nd100("CREATE-FILE", g[k].given, given, sizeof given);
                (void)snprintf(p2, sizeof p2, "%s,%s", given, g[k].answer);
                expect_text(cf, p2, MON_COMMAND_DONE, g[k].printed, g[k].what);
            }
            char host[512];
            /* a file of 0 pages keeps no page count (mon_file_create_pages) */
            (void)snprintf(host, sizeof host, "%s/LANE2/MSW2.DATA", root);
            check(pages_of("LANE2", "MSW1.DATA") == 3 && access(host, F_OK) == 0 && pages_of("LANE2", "MSW2.DATA") == -1,
                  "MSLW 01, 02: MSW1:DATA of 3 pages and MSW2:DATA of 0");
            (void)snprintf(host, sizeof host, "%s/LANE2/MSW3.DATA", root);
            check(access(host, F_OK) != 0, "MSLW 03: nothing made");
            (void)snprintf(host, sizeof host, "%s/LANE2/MSW4.DATA", root);
            check(access(host, F_OK) != 0, "MSLV 01: nothing made");
        }
    }
    /* LIST-DIRECTORIES-ENTERED through 70B from an ND-100 program (nd-lang probes MPBR case 02 and MPBT case 09,
     * lane 2, SYSTEM): no directory 210337 entered; the output file not there: NO SUCH FILE NAME; there: nothing
     * printed, and the file holds CR LF CR LF with even parity */
    {
        const MonCommandFn ld = mon_command_at_door("LIST-DIRECTORIES-ENTERED", MON_DOOR_70B_ND100);
        check(ld != NULL, "LIST-DIRECTORIES-ENTERED has a 70B door");
        if (ld) {
            expect_text(ld, " 210337,QQT4:TEMP", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MPBR 02: the output file not there: NO SUCH FILE NAME");
            file("LANE2", "QQT4.TEMP", "OLD TEXT");
            expect_text(ld, " 210337,QQT4:TEMP", MON_COMMAND_DONE, "", "MPBT 09: the file there: nothing printed");
            char host[512];
            (void)snprintf(host, sizeof host, "%s/LANE2/QQT4.TEMP", root);
            FILE* fp = fopen(host, "rb");
            unsigned char b[16];
            const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
            if (fp) fclose(fp);
            check(got == 4 && b[0] == 0215 && b[1] == 012 && b[2] == 0215 && b[3] == 012,
                  "MPBT 09: the file holds CR LF CR LF, even parity");
            /* UE-INST-C07's form, an empty directory name (nd-lang probe MPBU, lane B round 8, SYSTEM):
             * LIST-DIRECTORIES-ENTERED,,QQU1:TEMP. The file not there: NO SUCH FILE NAME; there: nothing printed,
             * and the file holds CR LF CR LF, "DIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE", CR LF, even parity,
             * 49 bytes. The device comes from the host; the built-in gives none, so it stops by name (BUGS M153). */
            expect_text(ld, ",,QQU1:TEMP", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                        "MPBU: an empty directory name, the output file not there: NO SUCH FILE NAME");
            file("LANE2", "QQU1.TEMP", "OLD TEXT");
            {
                char why3[300];
                check(run(ld, ",,QQU1:TEMP", why3, sizeof why3) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
                          strstr(why3, "device") != NULL,
                      "MPBU: the built-in host gives no device name: stops by name");
            }
            static MonDirectoryHost with_disc;
            with_disc = *mon_host_files_builtin();
            with_disc.dir_entry = disc_dir_entry;
            MonHostServices hs = {0};
            hs.directories = &with_disc;
            mon_host_services_set(&hs);
            expect_text(ld, ",,QQU1:TEMP", MON_COMMAND_DONE, "", "MPBU: the file there: nothing printed");
            (void)snprintf(host, sizeof host, "%s/LANE2/QQU1.TEMP", root);
            fp = fopen(host, "rb");
            unsigned char u[80];
            const size_t ugot = fp ? fread(u, 1, sizeof u, fp) : 0;
            if (fp) fclose(fp);
            static const char want[] = "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n";
            int same = ugot == sizeof want - 1u;
            for (size_t i = 0; same && i < ugot; i++) same = (u[i] & 0177) == (unsigned char)want[i] &&
                                                             !(__builtin_parity(u[i] & 0377) & 1);
            check(same, "MPBU: the file holds CR LF CR LF, the directory's line, CR LF, even parity, 49 bytes");
            /* The same with a space after the command word: LIST-DIRECTORIES ,<file> (the NOTIS DS installer's
             * "LIST-DIRECTORIES ,(SYSTEM)TEMP-FILE-1D:TEMP"). The space ends the command word, so the comma is the
             * field separator: an empty directory name, then the file. Lane 2, the NOTIS lane's run l2/nfr1 at @
             * (new-planc docs/measurements/notis-lane-2026-12-23.md, the DS friend and directory section): "LIST-DIRECTORIES
             * ,(SYSTEM)NOTIS-LD2:TEMP" wrote the same lines as ",TERMINAL" printed, one per entered directory,
             * CR LF CR LF first, even parity. */
            file("LANE2", "QQU2.TEMP", "OLD TEXT");
            expect_text(ld, " ,QQU2:TEMP", MON_COMMAND_DONE, "", "nfr1: a space, then ,<file>: nothing printed");
            (void)snprintf(host, sizeof host, "%s/LANE2/QQU2.TEMP", root);
            fp = fopen(host, "rb");
            const size_t u2got = fp ? fread(u, 1, sizeof u, fp) : 0;
            if (fp) fclose(fp);
            int same2 = u2got == sizeof want - 1u;
            for (size_t i = 0; same2 && i < u2got; i++) same2 = (u[i] & 0177) == (unsigned char)want[i] &&
                                                                !(__builtin_parity(u[i] & 0377) & 1);
            check(same2, "nfr1: a space, then ,<file>: the file holds the list as ,,<file> gives it");
            /* INSTALL-UNIQ's line LIST-DIRECTORIES-ENTERED,,,, - an empty name and an empty output file - and
             * LIST-DIRECTORIES-ENTERED,,TERMINAL (nd-lang probe MPEJ cases 01 and 03, lane 2, SYSTEM,
             * docs/measurements/317b-lane2-2026-12-17.md): the list on the terminal, CR LF CR LF, the directory's
             * line, CR LF, back at P+1. LIST-DIRECTORIES-ENTERED,, asked OUTPUT FILE: (case 02): not built. */
            static const char list[] = "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n";
            expect_text(ld, ",,,,", MON_COMMAND_DONE, list, "MPEJ 01: ,,,, (INSTALL-UNIQ): the list on the terminal");
            expect_text(ld, ",,TERMINAL", MON_COMMAND_DONE, list, "MPEJ 03: ,,TERMINAL: the list on the terminal");
            {
                char why4[300];
                check(run(ld, ",,", why4, sizeof why4) == MON_COMMAND_NOT_SUPPORTED && why4[0],
                      "MPEJ 02: ,, (OUTPUT FILE: asked): not built, stops by name");
            }
            /* LIST-MASS-STORAGE-UNITS <output file> through 70B/317B, COS-BAS-IN-E04's line
             * "LIST-MASS-STORAGE-UNITS (SYSTEM)TEMP-FILE-1D:TEMP" (MON lane low boot 71, lane 2, SYSTEM, the main pack
             * only): nothing on the terminal, the file holds CR LF CR LF, "DIR INDEX 0 : DISC-75MB-1 UNIT 0", CR LF,
             * even parity, 38 bytes; a second run gives the same 38 bytes (the file is written again, not added to).
             * No parameter asked OUTPUT FILE: (not built). The L07 carve (006-S3FS 142614B) prints no directory name. */
            {
                const MonCommandFn lm = mon_command_at_door("LIST-MASS-STORAGE-UNITS", MON_DOOR_70B_ND100);
                check(lm != NULL, "LIST-MASS-STORAGE-UNITS has a 70B form");
                if (lm != NULL) {
                    file("LANE2", "QQMS.TEMP", "OLD TEXT THAT IS LONGER THAN THE LIST ITSELF, SO A REWRITE SHOWS");
                    static const char mwant[] = "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0\r\n";
                    int msame = 1;
                    for (int k = 0; k < 2; k++) {
                        expect_text(lm, "QQMS:TEMP", MON_COMMAND_DONE, "", "boot 71: LIST-MASS-STORAGE-UNITS to a file: nothing printed");
                        (void)snprintf(host, sizeof host, "%s/LANE2/QQMS.TEMP", root);
                        fp = fopen(host, "rb");
                        unsigned char mb[128];
                        const size_t mgot = fp ? fread(mb, 1, sizeof mb, fp) : 0;
                        if (fp) fclose(fp);
                        msame = msame && mgot == sizeof mwant - 1u;
                        for (size_t i = 0; msame && i < mgot; i++)
                            msame = (mb[i] & 0177) == (unsigned char)mwant[i] && !(__builtin_parity(mb[i] & 0377) & 1);
                    }
                    check(msame, "boot 71: the file holds CR LF CR LF, DIR INDEX 0 : DISC-75MB-1 UNIT 0, CR LF, even "
                                 "parity, 38 bytes, the same after a second run");
                    char why5[300];
                    check(run(lm, "", why5, sizeof why5) == MON_COMMAND_NOT_SUPPORTED && why5[0],
                          "boot 71: LIST-MASS-STORAGE-UNITS with no parameter (OUTPUT FILE: asked): not built, stops by name");
                }
            }
            /* The UE installer's FIND_DIR: LIST-DIRECTORIES <directory start>,<file> through 70B, LIST-DIRECTORIES
             * being the short form of LIST-DIRECTORIES-ENTERED (no other command starts so). nd-lang probe MUE1 on
             * lane 2, SYSTEM, the UE floppy entered at index 40 (docs/measurements/
             * ue-installer-commands-lane2-2026-12-21.md section 1, cases 04 06 07; section 2 for ,,TERMINAL):
             * the start of the name finds the directory and its full name is printed; not entered: CR LF CR LF only,
             * no error; to a file the same bytes and nothing on the terminal; an empty name lists every one. */
            {
                static MonDirectoryHost two_ld;
                two_ld = *mon_host_files_builtin();
                two_ld.dir_count = ust_dir_count;
                two_ld.dir_entry = ust_dir_entry;
                MonHostServices hs3 = {0};
                hs3.directories = &two_ld;
                mon_host_services_set(&hs3);
                static const char floppy_line[] =
                    "\r\n\r\nDIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n";
                expect_text(
                    ld, " 210518C03-SW,TERMINAL", MON_COMMAND_DONE, floppy_line,
                    "MUE1 06: the start of an entered directory's name: its line, the full name");
                expect_text(ld, " 210518C02-EN,TERMINAL", MON_COMMAND_DONE, "\r\n\r\n",
                            "MUE1 04: a directory not entered: CR LF CR LF, no error");
                {
                    /* the installer's own word, LIST-DIRECTORIES, through the 70B line path (MUE1 06) */
                    MonContext lctx;
                    memset(&lctx, 0, sizeof lctx);
                    out_len = 0;
                    out[0] = '\0';
                    mon_file_table_set_console(&console);
                    const MonResult lr = mon_command_line_nd100(
                        &lctx, "LIST-DIRECTORIES 210518C03-SW,TERMINAL", 1, "CallCommand (70B)");
                    mon_file_table_set_console(NULL);
                    check(lr == MON_SUCCESS && strcmp(out, floppy_line) == 0,
                          "MUE1 06: LIST-DIRECTORIES (the short form) through 70B: the floppy's "
                          "line");
                }
                expect_text(ld, ",,TERMINAL", MON_COMMAND_DONE,
                            "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
                            "DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n",
                            "MUE1T: ,,TERMINAL with two entered: both lines, in index order");
                expect_text(ld, " 210518C03-SW,\"QQLD:DATA\"", MON_COMMAND_DONE, "",
                            "MUE1 07: to a quoted new file: nothing on the terminal");
                (void)snprintf(host, sizeof host, "%s/LANE2/QQLD.DATA", root);
                fp = fopen(host, "rb");
                unsigned char l7[80];
                const size_t lgot = fp ? fread(l7, 1, sizeof l7, fp) : 0;
                if (fp)
                    fclose(fp);
                /* A new file is kept on the host with bit 7 clear and its parity flag set (file_put); SINTRAN's
                 * even parity comes back on a read. Lane 2's file: 8d 0a 8d 0a 44 c9 d2 a0 ... (60 bytes). */
                char whyp[200];
                check(lgot == sizeof floppy_line - 1u && memcmp(l7, floppy_line, lgot) == 0 &&
                          mon_xat_get_bool(host, MON_XAT_PARITY_KEY, whyp, sizeof whyp) == 1,
                      "MUE1 07: the file holds the terminal's 60 bytes, flagged even parity");
            }
            mon_host_services_set(NULL);
            {
                char why5[300];
                check(run(ld, ",,,,", why5, sizeof why5) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
                          strstr(why5, "device") != NULL,
                      "MPEJ 01 with the built-in host: no device name, stops by name (BUGS M153)");
            }
        }
    }
    /* MODE through 70B after 241B NewUser, an output file named without a user that only SYSTEM has (the UE
     * installer's "MODE (SYSTEM)X-COM-036:MODE,UE-TEMP:SYMB" after 241B to USER-ENVIRONMENT). nd-lang probes MR70U and
     * MR70V, lane 2, SYSTEM then 241B NewUser RONNY, 2026-12-23 (WSL ~/laneB-keep/qmr70u, qmr70v): with
     * (SYSTEM)Q70U:SYMB given public RWA, "MODE (SYSTEM)Q70M:MODE,Q70U:SYMB" wrote SYSTEM's file (20 bytes before, 131
     * after) and RONNY got no Q70U; with SYSTEM's default access (public R) it answered NOT WRITE ACCESS. */
    {
        const MonCommandFn mo = mon_command_at_door("MODE", MON_DOOR_70B_ND100);
        char why[300], buf[256], path[512], rwhy[200];
        if (mo) {
            file("SYSTEM", "Q70M.MODE", "@WHO-IS-ON\r\n");
            file("SYSTEM", "Q70U.SYMB", "OLD\r\n");
            snprintf(path, sizeof path, "%s/SYSTEM/Q70U.SYMB", root);
            check(mon_rights_set(path, MON_RIGHTS_WORD(MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A,
                                                       MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A, 0x1Fu),
                                 rwhy, sizeof rwhy) == 0, "MR70V: Q70U:SYMB public RWA");
            mon_config_set_current_user("RONNY");
            mon_file_table_set_console(&console);
            out_len = 0;
            out[0] = '\0';
            why[0] = '\0';
            const int r = mo(" (SYSTEM)Q70M:MODE,Q70U:SYMB", why, sizeof why);
            if (r != MON_COMMAND_DONE) printf("     got %d: %s\n", r, why);
            check(r == MON_COMMAND_DONE && out_len == 0 && mon_mode_running(),
                  "MR70V 02: MODE to SYSTEM's Q70U:SYMB from RONNY: nothing printed, the job is set up");
            if (r == MON_COMMAND_DONE) {
                ConsoleIO* job = mon_file_table_get_console();
                for (const char* p = " N\r\n"; *p; p++) job->write_char(job->context, *p);
                mon_mode_escape();   /* closes the job's files */
                content("SYSTEM", "Q70U.SYMB", buf, sizeof buf);
                for (char* p = buf; *p; p++) *p = (char)(*p & 0177);
                check(strncmp(buf, " N\r\n", 4) == 0, "MR70V: the output went into SYSTEM's Q70U:SYMB");
                snprintf(path, sizeof path, "%s/RONNY/Q70U.SYMB", root);
                check(access(path, F_OK) != 0, "MR70V: RONNY got no Q70U:SYMB");
            }
            mon_file_table_set_console(&console);
            mon_config_set_current_user("SYSTEM");
        }
    }
    /* MODE through 70B from an ND-100 program (nd-lang probes MPDA, MPDB, lane 2, SYSTEM, lane-b-round11-2026-12-14.md
     * section 1): nothing printed, P+1; the program's file 1 is the job's from then on (MPDA: its text went into
     * QMO1:TEMP, which began with it), and the job's lines are carried out after the program's end. TERMINAL as the
     * output: the program's text stays on the terminal. A parameter left out stops by name. */
    {
        const MonCommandFn mo = mon_command_at_door("MODE", MON_DOOR_70B_ND100);
        char why[300], line[200], buf[256];
        check(mo != NULL, "MODE has a 70B door");
        if (mo) {
            char sys[512];
            (void)snprintf(sys, sizeof sys, "%s/SYSTEM", root);
            mkdir(sys, 0700);
            mon_config_set_current_user("SYSTEM");
            file("SYSTEM", "QMD1.MODE", "@CC QMD1 A\r\n@CREATE-FILE QMDX:TEMP,0\r\n");
            file("SYSTEM", "QMO1.TEMP", "");
            out_len = 0;
            out[0] = '\0';
            why[0] = '\0';
            mon_file_table_set_console(&console);
            int r = mo(" QMD1:MODE,QMO1:TEMP", why, sizeof why);
            check(r == MON_COMMAND_DONE && out_len == 0 && mon_mode_running() &&
                      mon_file_table_get_console() == mon_mode_console(),
                  "MPDA 02: MODE QMD1:MODE,QMO1:TEMP: nothing printed, the program's file 1 is the job's");
            if (r == MON_COMMAND_DONE) {
                ConsoleIO* job = mon_file_table_get_console();
                for (const char* p = " N\r\n"; *p; p++) job->write_char(job->context, *p);
                const MonModeNext k = mon_mode_next(line, sizeof line, why, sizeof why);
                check(k == MON_MODE_RUN && strstr(line, "CC QMD1 A") != NULL,
                      "MPDA: after the program the job's first line is carried out");
                mon_mode_escape();   /* closes the job's files */
                content("SYSTEM", "QMO1.TEMP", buf, sizeof buf);
                for (char* p = buf; *p; p++) *p = (char)(*p & 0177);
                if (strncmp(buf, " N\r\n", 4) != 0) printf("     QMO1:TEMP holds '%s'\n", buf);
                check(strncmp(buf, " N\r\n", 4) == 0 && strstr(buf, "@CC QMD1 A") != NULL,
                      "MPDA 02: QMO1:TEMP begins with the program's text (no empty line first), then the job's echo");
            }
            mon_file_table_set_console(&console);
            out_len = 0;
            out[0] = '\0';
            r = mo(" QMD1:MODE,TERMINAL", why, sizeof why);
            check(r == MON_COMMAND_DONE && out_len == 0 && mon_mode_running(), "MPDB 01: MODE QMD1:MODE,TERMINAL: nothing printed");
            if (r == MON_COMMAND_DONE) {
                ConsoleIO* job = mon_file_table_get_console();
                for (const char* p = " N\r\n"; *p; p++) job->write_char(job->context, *p);
                check(strcmp(out, " N\r\n") == 0, "MPDB 01: the program's text stays on the terminal");
                mon_mode_escape();
            }
            mon_file_table_set_console(&console);
            check(mo(" QMD1:MODE", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && !mon_mode_running(),
                  "MODE through 70B without an output file, no job set up: stops by name (not measured)");
            /* MODE through 317B from an ND-500 program, the line NC-A06 gives with its own scratch file (nd-lang probe
             * G317M, lane 2, SYSTEM's LANE2 user): "MODE,G317MD:MODE,," printed nothing and gave the normal return,
             * ERRCODE 0; the program went on (its next text came out on the terminal) and after its end the job's lines
             * ran, echoed on the terminal ("@CC G317M JOB LINE", "@CREATE-FILE G317MX:DATA,0"). So the empty output
             * field is the terminal, as with MODE at the @ prompt, and 317B carries MODE out as 70B does (one body,
             * COMSB and UECOM, see mon_317B_ExecuteCommand.c). */
            {
                char dom[64];
                const char *args = NULL;
                mon_file_table_set_console(&console);
                out_len = 0;
                out[0] = '\0';
                r = mon_command_execute_317("MODE,QMD1:MODE,,", dom, sizeof dom, &args, why,
                                            sizeof why);
                if (r != MON_COMMAND_DONE)
                    printf("     317B MODE: %s\n", why);
                check(r == MON_COMMAND_DONE && out_len == 0 && mon_mode_running(),
                      "G317M: 317B MODE,QMD1:MODE,,: nothing printed, the job set up");
                if (r == MON_COMMAND_DONE)
                {
                    ConsoleIO *job = mon_file_table_get_console();
                    for (const char *p = "END\r\n"; *p; p++)
                        job->write_char(job->context, *p);
                    check(strcmp(out, "END\r\n") == 0,
                          "G317M: the program's text stays on the terminal");
                    const MonModeNext k = mon_mode_next(line, sizeof line, why, sizeof why);
                    check(k == MON_MODE_RUN && strstr(line, "CC QMD1 A") != NULL,
                          "G317M: after the program the job's first line is carried out");
                    mon_mode_escape();
                }
                mon_file_table_set_console(&console);
            }
            /* MPDB 03: inside the job a program has set up with TERMINAL as the output, "MODE QMD2:MODE" switched the
             * input to QMD2:MODE, asked OUTPUT FILE: and took QMD2's first line as the answer, NO SUCH FILE NAME,
             * the job was aborted and the program ended (no case 04). Lane 2 bytes (session.log of run
             * ~/lb11-work/pr-MPDB): "OUTPUT FILE: @CC QMD2 A\r\r\n\r\nNO SUCH FILE NAME\r\n\r\n
             * *** BATCH JOB ABORTED ***\r\n\r\n", then the command loop's CR LF and @. */
            file("SYSTEM", "QMD2.MODE", "@CC QMD2 A\r\n@CREATE-FILE QMDY:TEMP,0\r\n");
            mon_file_table_set_console(&console);
            r = mo(" QMD1:MODE,TERMINAL", why, sizeof why);
            check(r == MON_COMMAND_DONE && mon_mode_running(), "MPDB 01 again: the first job is set up");
            out_len = 0;
            out[0] = '\0';
            why[0] = '\0';
            r = mo(" QMD2:MODE", why, sizeof why);
            static const char mpdb3[] = "OUTPUT FILE: @CC QMD2 A\r\r\n\r\nNO SUCH FILE NAME\r\n\r\n"
                                        " *** BATCH JOB ABORTED ***\r\n\r\n";
            if (r != MON_COMMAND_END_PROGRAM || strcmp(out, mpdb3) != 0)
                printf("     MPDB 03: r %d why '%s' out '%s'\n", r, why, out);
            check(r == MON_COMMAND_END_PROGRAM, "MPDB 03: MODE QMD2:MODE in the job: the program ends");
            check(strcmp(out, mpdb3) == 0, "MPDB 03: OUTPUT FILE: answered from QMD2's first line, the job aborted");
            check(!mon_mode_running(), "MPDB 03: no job is left (neither job runs)");
            if (mon_mode_running()) mon_mode_escape();
            /* The same through the 70B call itself: the program ends (no case 04 on lane 2). */
            {
                MonContext ctx;
                memset(&ctx, 0, sizeof ctx);
                mon_file_table_set_console(&console);   /* a program starts with the terminal as its file 1 */
                MonResult m = mon_command_line_nd100(&ctx, "MODE QMD1:MODE,TERMINAL", 1, "CallCommand (70B)");
                check(m == MON_SUCCESS && !ctx.program_ended && mon_mode_running(), "MPDB 01 through 70B: P+1");
                memset(&ctx, 0, sizeof ctx);
                m = mon_command_line_nd100(&ctx, "MODE QMD2:MODE", 1, "CallCommand (70B)");
                check(m == MON_SUCCESS && ctx.program_ended && !mon_mode_running(),
                      "MPDB 03 through 70B: the program ends, no job left");
                if (mon_mode_running()) mon_mode_escape();
            }
            /* BUGS S105 of sintranx: a 70B stop's reason reaches the halt text whole. ndmonlib kept only its first 60
             * characters ("%.60s"), so "(not measured)" was cut from the screen. */
            {
                MonContext ctx;
                memset(&ctx, 0, sizeof ctx);
                mon_file_table_set_console(&console);
                (void)mon_command_line_nd100(&ctx, "MODE NOSUCH:MODE,QMO1:TEMP", 1, "CallCommand (70B)");
                const char* want = "MODE through 70B with an input file that does not open (not measured)";
                const bool whole = ctx.halt_reason != NULL && strstr(ctx.halt_reason, want) != NULL;
                if (!whole) printf("     halt reason: '%s'\n", ctx.halt_reason ? ctx.halt_reason : "(none)");
                check(ctx.halt_requested && whole, "70B stop: the whole reason is in the halt text (sintranx S105)");
            }
            mon_file_table_set_console(NULL);
        }
    }
    /* TERMINAL-STATUS through 70B from an ND-100 program (nd-lang probe MPEB, lane 2, SYSTEM at terminal 1,
     * docs/measurements/lane-b-round12-2026-12-14.md section 2): the header and the own row; for a terminal nobody
     * uses the header alone; another logged-in terminal in the list stops by name. */
    {
        const MonCommandFn ts = mon_command_at_door("TERMINAL-STATUS", MON_DOOR_70B_ND100);
        char why[300];
        check(ts != NULL, "TERMINAL-STATUS has a 70B door");
        if (ts) {
            static const char head[] = "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n";
            MonSession* me = mon_session();
            const bool was_in = me->logged_in;
            const uint16_t was_no = me->terminal_no;
            mon_config_set_current_user("SYSTEM");
            (void)snprintf(me->user, sizeof me->user, "%s", "SYSTEM");
            me->logged_in = true;
            me->terminal_no = 1u;
            (void)snprintf(me->last_command, sizeof me->last_command, "%s", "TERM-STAT,,,,");
            expect_text(ts, ",,,,", MON_COMMAND_DONE,
                        "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                        "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n",
                        "MPEB 01: TERM-STAT,,,,: the header and the own row");
            (void)snprintf(me->last_command, sizeof me->last_command, "%s", "TERM-STAT 1,,,");
            expect_text(ts, " 1,,,", MON_COMMAND_DONE,
                        "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                        "      1 SYSTEM           COMMAND      0     0  TERM-STAT 1,,,\r\n",
                        "MPEB 02: TERM-STAT 1,,,: the own row");
            expect_text(ts, " 46,,,", MON_COMMAND_DONE, head, "MPEB 04: TERM-STAT 46,,, (nobody there): the header");
            check(run(ts, " 46,5", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                  "an interval (periodic output): stops by name");
            /* Typed at the @ prompt (MON lane high's MHR15, MON lane low's boot 185, lane 2, SYSTEM at terminal 1, WSL
             * ~/mlow-keep/b185-transcript.txt lines 125-191): the same header and rows as through 70B, then one more
             * CR LF before the @; an error the same, with that CR LF after it. With no parameters TERMINAL NUMBER: and
             * INTERVAL(SEC.): are asked; two empty answers list every terminal, the own LAST COMMAND the last line
             * typed, the empty answer. An interval lists again every so many seconds until ESCAPE (",5": three lists
             * in 12 s): not built, it stops by name. */
            expect_typed("TERMINAL-STATUS 1,", NULL, NULL, MON_COMMAND_DONE,
                         "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                         "      1 SYSTEM           COMMAND      0     0  TERMINAL-STATUS 1,\r\n\r\n",
                         "MHR15: TERMINAL-STATUS 1, at @: the own row, then an empty line");
            expect_typed("TERMINAL-STATUS 46,", NULL, NULL, MON_COMMAND_DONE,
                         "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n\r\n",
                         "MHR15: TERMINAL-STATUS 46, at @ (nobody there): the header, then an empty line");
            expect_typed("TERMINAL-STATUS X,", NULL, NULL, MON_COMMAND_DONE, "\r\nILLEGAL PARAMETER\r\n\r\n",
                         "MHR15: TERMINAL-STATUS X, at @: ILLEGAL PARAMETER, then an empty line");
            expect_typed("TERMINAL-STATUS", "", "", MON_COMMAND_DONE,
                         "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                         "      1 SYSTEM           COMMAND      0     0  \r\n\r\n",
                         "MHR15: TERMINAL-STATUS, two empty answers: every terminal, the own last line the empty answer");
            {
                const int r = typed_at("TERMINAL-STATUS", NULL, NULL);
                check(r == MON_COMMAND_ASK, "MHR15: TERMINAL-STATUS at @ with no parameters asks");
            }
            /* An interval (boot 185, ",5"): the list, then a wait of 5 s (MON_COMMAND_WAIT); at the wait's end the list
             * again and the next wait, until an ESCAPE ends it: CR LF, then the @ (three lists in 12 s). The bytes, from
             * the console byte log (WSL ~/mlow-keep/b185-session.log, offset 4780): each list is the header with its
             * leading CR LF and the rows, the next list straight after the last row; the CR LF before the @ comes once,
             * at the end. */
            {
                static const char list[] = "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                                           "      1 SYSTEM           COMMAND      0     0  TERMINAL-STATUS ,5\r\n";
                MonCommandStep step;
                out_len = 0;
                out[0] = '\0';
                mon_file_table_set_console(&console);
                int r = mon_command_begin("TERMINAL-STATUS ,5", NULL, 0, &step);
                check(r == MON_COMMAND_WAIT && step.wait_ms == 5000 && strcmp(out, list) == 0,
                      "boot 185: TERMINAL-STATUS ,5: the first list, then a wait of 5 s");
                out_len = 0;
                out[0] = '\0';
                r = mon_command_wait_end(false, &step);
                check(r == MON_COMMAND_WAIT && step.wait_ms == 5000 && strcmp(out, list) == 0,
                      "boot 185: at 5 s the list again and another wait (a host that only checks once stops here)");
                out_len = 0;
                out[0] = '\0';
                r = mon_command_wait_end(false, &step);
                check(r == MON_COMMAND_WAIT && strcmp(out, list) == 0, "boot 185: at 10 s the third list");
                out_len = 0;
                out[0] = '\0';
                r = mon_command_wait_end(true, &step);
                check(r == MON_COMMAND_DONE && strcmp(out, "\r\n") == 0,
                      "boot 185: ESCAPE: no more lists, CR LF, the @");
                mon_file_table_set_console(NULL);
            }
            {
                /* HOLD's wait is as before: its end prints nothing, an ESCAPE CR LF */
                MonCommandStep step;
                out_len = 0;
                out[0] = '\0';
                mon_file_table_set_console(&console);
                int r = mon_command_begin("HOLD 2,2", NULL, 0, &step);
                const bool waited = r == MON_COMMAND_WAIT && step.wait_ms == 2000;
                out_len = 0;
                out[0] = '\0';
                r = mon_command_wait_end(false, &step);
                check(waited && r == MON_COMMAND_DONE && out_len == 0, "HOLD 2,2 after a TERMINAL-STATUS interval: as before");
                mon_file_table_set_console(NULL);
            }
            {
                MonSession other;
                memset(&other, 0, sizeof other);
                mon_session_init(&other);
                check(mon_session_add(&other, 0u) != 0u, "a second terminal");
                (void)snprintf(other.user, sizeof other.user, "%s", "SYSTEM");
                other.logged_in = true;
                mon_session_set_terminal(&other, 047u);
                (void)clock_gettime(CLOCK_MONOTONIC, &other.clock_start);
                other.clock_started = true;
                (void)snprintf(other.last_command, sizeof other.last_command, "%s", "WHO-IS-ON");
                (void)snprintf(me->last_command, sizeof me->last_command, "%s", "TERM-STAT,,,,");
                /* nd-lang probe TSTA with command file TST2 (lane 2, SYSTEM at terminal 1, SYSTEM logged in at
                 * terminal 39 (47B) having typed WHO-IS-ON; docs/measurements/test-system-layout-2026-12-13.md round
                 * 28): its row after the own one, in the order of the terminal numbers, mode COMMAND, the line it
                 * typed last */
                expect_text(
                    ts, ",,,,", MON_COMMAND_DONE,
                    "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                    "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                    "     39 SYSTEM           COMMAND      0     0  WHO-IS-ON\r\n",
                    "TST2: another terminal at @ that typed WHO-IS-ON: its row after the own one");
                /* nd-lang probe MTS1 (docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.17 (1)).
                 * c: terminal 39 after CREATE-FILE's two questions answered QQT:DATA and 0: MODE COMMAND, LAST COMMAND
                 * 0, the line typed last (the answer stored by mon_command_answer, tested in test_command_line) */
                other.last_command_answered = true;
                (void)snprintf(other.last_command, sizeof other.last_command, "%s", "0");
                expect_text(
                    ts, ",,,,", MON_COMMAND_DONE,
                    "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                    "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                    "     39 SYSTEM           COMMAND      0     0  0\r\n",
                    "MTS1 c: another terminal whose last line answered a question: that answer");
                other.last_command_answered = false;
                /* a: terminal 39 inside FMAC-1408D, waiting at IMAGE-FILE: MODE USER, LAST COMMAND FMAC-1408D. TERMS
                 * (L07 S3CP 115100B-115117B): RT description word 13B (WLINK) not 0 and the terminal's word 22B 2 give
                 * " USER" */
                (void)snprintf(other.last_command, sizeof other.last_command, "%s", "FMAC-1408D");
                other.program.loaded = true;
                other.tin_reader_waits = true;
                expect_text(
                    ts, ",,,,", MON_COMMAND_DONE,
                    "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                    "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                    "     39 SYSTEM           USER         0     0  FMAC-1408D\r\n",
                    "MTS1 a: another terminal whose program waits for terminal input: USER");
                other.tin_reader_waits = false;
                /* nd-lang lane B (D) b (2026-12-22): terminal 39 inside PMHLD's MON 104 HOLD of 60 seconds showed
                 * "39 SYSTEM HOLD 2 5 PMHLD"; its RT description had word 0 (TLNK) 014465B and word 13B (WLINK) 0.
                 * TERMS: WLINK 0 and TLNK not 0 give " HOLD". In ndmonlib the program's wait is in the time queue. */
                (void)snprintf(other.last_command, sizeof other.last_command, "%s", "PMHLD");
                mon_timeq_hold_begin(&other, NULL, 3000);
                expect_text(ts, ",,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                            "     39 SYSTEM           HOLD         0     0  PMHLD\r\n",
                            "lane B (D) b: another terminal whose program is in a 104B HOLD: HOLD");
                mon_timeq_hold_end(&other);
                /* lane B (D) a (2026-12-22): terminal 39's program in a CPU loop showed USER (word 13B 030505B).
                 * Ronny's answer to question 30: running and not inside a monitor call that waits is USER. */
                expect_text(ts, ",,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                            "     39 SYSTEM           USER         0     0  PMHLD\r\n",
                            "lane B (D) a: another terminal whose program runs: USER");
                /* lane B PQWB (2026-12-22): a program waiting in 122B ReserveResource shows USER */
                other.mon_call_waits = true;
                other.mon_call_waits_number = 0122u;
                expect_text(ts, ",,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                            "     39 SYSTEM           USER         0     0  PMHLD\r\n",
                            "lane B PQWB: another terminal whose program waits in 122B: USER");
                other.mon_call_waits_number = 0135u;
                check(run(ts, ",,,,", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                      "another terminal whose program is inside a monitor call that waits (not "
                      "measured): stops by name");
                other.mon_call_waits = false;
                other.mon_call_waits_number = 0u;
                other.program.loaded = false;
                /* nd-lang lane B (2026-12-22): terminal 39 ran PGTPD (no input read, MON 0) and, again, PECHB answered
                 * with Q; back at @ each time, TERMINAL-STATUS showed "     39 SYSTEM           COMMAND      0     0  ",
                 * the LAST COMMAND empty. A program that ends at MON 0 empties it. */
                {
                    (void)snprintf(other.last_command, sizeof other.last_command, "%s", "PGTPD");
                    MonContext ectx;
                    memset(&ectx, 0, sizeof ectx);
                    MonSession *was = mon_session_serve(&other);
                    mon_end_program(&ectx, "MON 0");
                    (void)mon_session_serve(was);
                    expect_text(
                        ts, ",,,,", MON_COMMAND_DONE,
                        "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                        "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                        "     39 SYSTEM           COMMAND      0     0  \r\n",
                        "lane B: after a program started by name ends at MON 0, LAST COMMAND is "
                        "empty");
                }
                /* d: 2 min 2 s of CPU and 3 min 21 s logged on printed CPU-MIN 2, OUT OF 3: whole minutes, rounded
                 * down (TERMS divides with RDIV, 115126B-115135B and 115156B-115161B) */
                {
                    MonSystem *msys = mon_system();
                    const bool was_pinned = msys->clock_pinned;
                    const uint64_t was_rate = msys->cpu_per_second[MON_CPU_ND100];
                    msys->clock_pinned = false;
                    msys->cpu_per_second[MON_CPU_ND100] = 1000u;
                    other.cpu_instructions[MON_CPU_ND100] = 122u * 1000u;
                    other.clock_start.tv_sec -= 201;
                    (void)snprintf(other.last_command, sizeof other.last_command, "%s",
                                   "WHO-IS-ON");
                    expect_text(
                        ts, " 39,,,", MON_COMMAND_DONE,
                        "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                        "     39 SYSTEM           COMMAND      2     3  WHO-IS-ON\r\n",
                        "MTS1 d: 2 min 2 s of CPU, 3 min 21 s logged on: CPU-MIN 2, OUT OF 3");
                    other.cpu_instructions[MON_CPU_ND100] = 0u;
                    other.clock_start.tv_sec += 201;
                    msys->cpu_per_second[MON_CPU_ND100] = was_rate;
                    msys->clock_pinned = was_pinned;
                }
                mon_session_end(&other);
                mon_session_remove(&other);
            }
            /* A batch process's row (nd-lang docs/measurements/test-system-layout-2026-12-13.md rounds 29 to 35; the
             * L07 carve, NDInsight command-processor/TERMINAL-STATUS-ROW.md). TERMS tests the process's INLOG word:
             * 0 prints 0 for OUT OF and ends the row; not 0 prints OUT OF = whole minutes since TIMON, two blanks
             * and the last command. A process the boot's initial commands started has INLOG set, even when its job
             * file is missing (TSB4: "    670 SYSTEM           COMMAND      0     1  "); one started by a typed
             * BATCH has not (TSB5 to TSB8: "    672 SYSTEM           COMMAND      0     0"); ABORT-BATCH and a
             * typed BATCH keep the word and the count (TSB2). */
            {
                MonSystem *sys = mon_system();
                const bool pinned = sys->clock_pinned;
                char bwhy[200];
                sys->clock_pinned = false;
                (void)snprintf(me->last_command, sizeof me->last_command, "%s", "TERM-STAT,,,,");
                mon_initial_commands_set_running(true);
                check(mon_batch_start(bwhy, sizeof bwhy) == 1u,
                      "the initial commands start batch process 1");
                mon_initial_commands_set_running(false);
                check(mon_batch_start(bwhy, sizeof bwhy) == 2u,
                      "a typed BATCH starts batch process 2");
                expect_text(ts, ",,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,\r\n"
                            "    670 SYSTEM           COMMAND      0     0  \r\n"
                            "    672 SYSTEM           COMMAND      0     0\r\n",
                            "TSB4, TSB5: process 1 from the initial commands has the blanks, a "
                            "typed BATCH's not");
                sys->batch_timon[0].tv_sec -= 125; /* TIMON 125 s back: 2 whole minutes */
                expect_text(ts, " 670,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "    670 SYSTEM           COMMAND      0     2  \r\n",
                            "round 29: OUT OF counts whole minutes since TIMON");
                check(mon_batch_abort(1u) == 0 && mon_batch_start(bwhy, sizeof bwhy) == 1u,
                      "ABORT-BATCH 1, then a typed BATCH starts process 1 again");
                expect_text(
                    ts, " 670,,,", MON_COMMAND_DONE,
                    "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                    "    670 SYSTEM           COMMAND      0     2  \r\n",
                    "TSB2: after ABORT-BATCH and BATCH the process keeps its INLOG and its count");
                sys->clock_pinned = true;
                expect_text(ts, " 670,,,", MON_COMMAND_DONE,
                            "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n"
                            "    670 SYSTEM           COMMAND      0     0  \r\n",
                            "a pinned clock: OUT OF 0, as every time in a pinned run");
                sys->clock_pinned = false;
                (void)mon_batch_abort(1u);
                (void)mon_batch_abort(2u);
                sys->batch_inlog[0] = false;
                sys->clock_pinned = pinned;
            }
            me->logged_in = was_in;
            me->terminal_no = was_no;
        }
    }
    /* DELETE-USER-FILES through 70B from an ND-100 program (nd-lang probe MPBV, lane 2, SYSTEM,
     * docs/measurements/lane-b-round9-2026-12-14.md section 3): QQVX,N with no file starting QQVX printed nothing
     * and came back at P+1. QQV1,N with QQV1:TEMP and QQV12:TEMP there asked about each file (SYSTEM: the check is
     * compulsory, ,N answered the first question): not built, stops by name. As RONNY (probes MPBY, MPBZ,
     * section 5): QQY1,N with QQY1:TEMP and QQY12:TEMP deleted both, QQZ,N deleted QQZ1:TEMP and QQZ2:TEMP,
     * QQNONE,N deleted nothing; nothing printed, P+1; SYSTEM's files of those names stayed. */
    {
        const MonCommandFn du = mon_command_at_door("DELETE-USERS-FILES", MON_DOOR_70B_ND100);
        char why[300];
        check(du != NULL, "DELETE-USER-FILES has a 70B door");
        if (du) {
            char sys[512];
            (void)snprintf(sys, sizeof sys, "%s/SYSTEM", root);
            mkdir(sys, 0700);
            mon_config_set_current_user("SYSTEM");
            expect_text(du, " QQVX,N", MON_COMMAND_DONE, "", "MPBV 05: no file starts QQVX: nothing printed");
            expect_text(du, " !22D,N", MON_COMMAND_DONE, "\r\nILLEGAL CHARACTER IN PARAMETER\r\n",
                        "MPCA 01: INSTALL-UNIQ's !22D,N as SYSTEM: ILLEGAL CHARACTER IN PARAMETER");
            file("SYSTEM", "QQV1.TEMP", "");
            file("SYSTEM", "QQV12.TEMP", "");
            /* SYSTEM with Y on the line (probe MPCD, section 5): the first file's line, deleted, the rest asked */
            {
                file("SYSTEM", "QQD1.TEMP", "");
                file("SYSTEM", "QQD2.TEMP", "");
                MonFileListEntry le[4];
                size_t lc = 0;
                char lwhy[200], line[200], want[200];
                check(mon_file_list("SYSTEM", "QQD", "", le, 4, &lc, lwhy, sizeof lwhy) == 0 && lc == 2 &&
                          strcmp(le[0].name_type, "QQD1:TEMP") == 0,
                      "QQD1 and QQD2 of SYSTEM listed in that order");
                (void)snprintf(line, sizeof line, "FILE %u : (PACK-ONE:SYSTEM)QQD1:TEMP;1", le[0].object_index);
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQD2:TEMP;1? ", le[1].object_index);
                const int r = run(du, " QQD,Y", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(out, line) == 0 && strcmp(why, want) == 0 &&
                          !exists("SYSTEM", "QQD1.TEMP"),
                      "MPCD 04 as SYSTEM: QQD1's line, deleted by the line's Y, QQD2 asked");
                check(run(du, " QQD,Y,N", why, sizeof why) == MON_COMMAND_DONE && exists("SYSTEM", "QQD2.TEMP"),
                      "MPCD 04 as SYSTEM: N kept QQD2, done");
            }
            /* SYSTEM with the answers on the line, separated by spaces, as NEW-SYSTEM gives them (nd-lang probe
             * M317D through 317B, MON lane low's boot 21, 2026-12-25, ~/mlow-keep/b21-transcript.txt): QQF:PROG Y Y Y
             * printed each file's line "FILE n : (PACK-ONE:SYSTEM)QQF1:PROG;1" with no "? " and no line end, one
             * after the other, and deleted all three; QQH:PROG Y N Y deleted QQH1 and QQH3 and kept QQH2; QQJ:PROG
             * Y Y Y Y Y with two files deleted both, the extra answers with no message; P+1 each time. Fewer
             * answers than files was not measured and stops by name. */
            {
                file("SYSTEM", "QQK1.PROG", "");
                file("SYSTEM", "QQK2.PROG", "");
                file("SYSTEM", "QQK3.PROG", "");
                file("SYSTEM", "QQK1.TEMP", "");
                MonFileListEntry le[4];
                size_t lc = 0;
                char lwhy[200], want[400];
                check(mon_file_list("SYSTEM", "QQK", "PROG", le, 4, &lc, lwhy, sizeof lwhy) == 0 && lc == 3,
                      "QQK1-3:PROG of SYSTEM listed");
                (void)snprintf(want, sizeof want,
                               "FILE %u : (PACK-ONE:SYSTEM)QQK1:PROG;1FILE %u : (PACK-ONE:SYSTEM)QQK2:PROG;1"
                               "FILE %u : (PACK-ONE:SYSTEM)QQK3:PROG;1",
                               le[0].object_index, le[1].object_index, le[2].object_index);
                check(run(du, " QQK:PROG Y N Y", why, sizeof why) == MON_COMMAND_DONE && strcmp(out, want) == 0 &&
                          !exists("SYSTEM", "QQK1.PROG") && exists("SYSTEM", "QQK2.PROG") &&
                          !exists("SYSTEM", "QQK3.PROG") && exists("SYSTEM", "QQK1.TEMP"),
                      "M317D 11: QQK:PROG Y N Y as SYSTEM: three lines, no question, 1 and 3 deleted, 2 kept");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQK2:PROG;1", le[1].object_index);
                check(run(du, " QQK:PROG Y Y Y Y Y", why, sizeof why) == MON_COMMAND_DONE && strcmp(out, want) == 0 &&
                          !exists("SYSTEM", "QQK2.PROG"),
                      "M317D 14: more answers than files: the extra answers taken with no message");
                file("SYSTEM", "QQK4.PROG", "");
                file("SYSTEM", "QQK5.PROG", "");
                file("SYSTEM", "QQK6.PROG", "");
                check(run(du, " QQK:PROG Y N", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                      "fewer answers than files on the line: not measured, stops by name");
                check(run(du, " QQK:PROG Y Q", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                      "an answer on the line other than Y or N: not measured, stops by name");
            }
            /* SYSTEM, NAME:TYPE and a line with no manual-check field (nd-lang probe MPEC, lane B round 12,
             * docs/measurements/lane-b-round12-2026-12-14.md section 3): QQE1:TEMP,N printed QQE1's line with no
             * "? " and kept it, P+1; QQE alone asked every file, the first one too ("FILE 99 : ...QQE1:TEMP;1? "),
             * N and N kept both; QQNONE,Y printed nothing. */
            {
                file("SYSTEM", "QQE1.TEMP", "");
                file("SYSTEM", "QQE2.TEMP", "");
                MonFileListEntry le[4];
                size_t lc = 0;
                char lwhy[200], line[200], want[200], kept[64];
                check(mon_file_list("SYSTEM", "QQE", "", le, 4, &lc, lwhy, sizeof lwhy) == 0 && lc == 2 &&
                          strcmp(le[0].name_type, "QQE1:TEMP") == 0,
                      "QQE1 and QQE2 of SYSTEM listed in that order");
                expect_text(du, " QQNONE,Y", MON_COMMAND_DONE, "", "MPEC 03: QQNONE,Y as SYSTEM: nothing printed");
                (void)snprintf(line, sizeof line, "FILE %u : (PACK-ONE:SYSTEM)QQE1:TEMP;1", le[0].object_index);
                check(run(du, " QQE1:TEMP,N", why, sizeof why) == MON_COMMAND_DONE && strcmp(out, line) == 0 &&
                          exists("SYSTEM", "QQE1.TEMP"),
                      "MPEC 04: QQE1:TEMP,N: QQE1's line, no question, kept, done");
                mon_command_ask_params_nd100("DELETE-USERS-FILES", "QQE", kept, sizeof kept);
                check(strcmp(kept, "QQE,") == 0, "MPEC 05: a line with only a name is kept with an empty field");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQE1:TEMP;1? ", le[0].object_index);
                int r = run(du, " QQE", why, sizeof why);
                check(r == MON_COMMAND_ASK && out_len == 0 && strcmp(why, want) == 0,
                      "MPEC 05: QQE alone: the first file asked");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQE2:TEMP;1? ", le[1].object_index);
                r = run(du, " QQE,,N", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, want) == 0 && exists("SYSTEM", "QQE1.TEMP"),
                      "MPEC 05: N kept QQE1, QQE2 asked");
                r = run(du, " QQE,,N,N", why, sizeof why);
                check(r == MON_COMMAND_DONE && exists("SYSTEM", "QQE2.TEMP"), "MPEC 05: N kept QQE2, done");
                check(run(du, " QQE,", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                      "an empty manual-check field after a comma: not measured, stops by name");
            }
            /* SYSTEM with files matching (nd-lang probes MPCC, MPCC2, lane B round 10,
             * docs/measurements/lane-b-round10-2026-12-14.md section 2): the first file's line with no "? " (the
             * line's N its answer: kept), then each further file asked "FILE n : ...;1? " on the terminal. The 70B
             * door is called again with each answer added (command_ask). Y, YES, y, " Y" delete; N, NO and RETURN
             * alone keep; X is asked again with CR LF "? ". */
            {
                char nm[32];
                unsigned num[7];
                for (int i = 1; i <= 6; i++) {
                    (void)snprintf(nm, sizeof nm, "QQC%d.TEMP", i);
                    file("SYSTEM", nm, "");
                }
                char want[200], line[200];
                MonFileListEntry le[16];
                size_t lc = 0;
                char lwhy[200];
                check(mon_file_list("SYSTEM", "QQC", "", le, 16, &lc, lwhy, sizeof lwhy) == 0 && lc == 6,
                      "six QQC files of SYSTEM listed");
                for (size_t i = 0; i < lc && i < 6; i++) num[i + 1] = le[i].object_index;
                (void)snprintf(line, sizeof line, "FILE %u : (PACK-ONE:SYSTEM)QQC1:TEMP;1", num[1]);
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQC2:TEMP;1? ", num[2]);
                int r = run(du, " QQC,N", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(out, line) == 0 && strcmp(why, want) == 0,
                      "MPCC 07: the first file printed with no question (kept), the second asked");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQC3:TEMP;1? ", num[3]);
                r = run(du, " QQC,N,Y", why, sizeof why);
                check(r == MON_COMMAND_ASK && out_len == 0 && strcmp(why, want) == 0 && !exists("SYSTEM", "QQC2.TEMP"),
                      "MPCC 07: Y deleted QQC2:TEMP, QQC3:TEMP asked");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQC4:TEMP;1? ", num[4]);
                r = run(du, " QQC,N,Y,N", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, want) == 0 && exists("SYSTEM", "QQC3.TEMP"),
                      "MPCC 07: N kept QQC3:TEMP, QQC4:TEMP asked");
                r = run(du, " QQC,N,Y,N,X", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, "\r\n? ") == 0 && exists("SYSTEM", "QQC4.TEMP"),
                      "MPCC 07: X asked again with CR LF and \"? \"");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQC5:TEMP;1? ", num[5]);
                r = run(du, " QQC,N,Y,N,X,y", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, want) == 0 && !exists("SYSTEM", "QQC4.TEMP"),
                      "MPCC 07: y after X deleted QQC4:TEMP, QQC5:TEMP asked");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:SYSTEM)QQC6:TEMP;1? ", num[6]);
                r = run(du, " QQC,N,Y,N,X,y,", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, want) == 0 && exists("SYSTEM", "QQC5.TEMP"),
                      "MPCC2 07: RETURN alone kept the file, the next asked");
                r = run(du, " QQC,N,Y,N,X,y,, YES", why, sizeof why);
                check(r == MON_COMMAND_DONE && out_len == 0 && !exists("SYSTEM", "QQC6.TEMP"),
                      "MPCC2 07: YES (a space before it) deleted the last file; nothing more printed");
                check(exists("SYSTEM", "QQC1.TEMP") && exists("SYSTEM", "QQC3.TEMP") && exists("SYSTEM", "QQC5.TEMP"),
                      "QQC1, QQC3 and QQC5 kept");
                r = run(du, " QQC,N,NOPE", why, sizeof why);
                check(r == MON_COMMAND_NOT_SUPPORTED, "an answer of more than one word that is no YES/NO: stops by name");
                check(mon_command_empty_answer_is_parameter_nd100("DELETE-USERS-FILES") &&
                          !mon_command_empty_answer_is_parameter_nd100("OPERATOR"),
                      "RETURN alone is DELETE-USERS-FILES's answer, not OPERATOR's");
            }
            /* round 9 MPBV 04: one file left matching, the line's N its answer: its line, no question, P+1 */
            {
                MonFileListEntry le[4];
                size_t lc = 0;
                char lwhy[200], line[200];
                check(mon_file_list("SYSTEM", "QQV1", "", le, 4, &lc, lwhy, sizeof lwhy) == 0 && lc == 2,
                      "QQV1 and QQV12 of SYSTEM listed");
                char dt[200];
                check(mon_file_delete("QQV12:TEMP", dt, sizeof dt) == 0, "QQV12:TEMP deleted for the next case");
                const unsigned qqv1 = strcmp(le[0].name_type, "QQV1:TEMP") == 0 ? le[0].object_index : le[1].object_index;
                (void)snprintf(line, sizeof line, "FILE %u : (PACK-ONE:SYSTEM)QQV1:TEMP;1", qqv1);
                expect_text(du, " QQV1,N", MON_COMMAND_DONE, line, "MPBV 04: one file, its line, kept, no question");
                check(exists("SYSTEM", "QQV1.TEMP"), "MPBV 04: QQV1:TEMP kept");
            }
            mon_config_set_current_user("LANE2");
            file("LANE2", "QQY1.TEMP", "");
            file("LANE2", "QQY12.TEMP", "");
            file("LANE2", "QQZ1.TEMP", "");
            file("LANE2", "QQZ2.DATA", "");
            file("LANE2", "QQW.TEMP", "");
            expect_text(du, " QQNONE,N", MON_COMMAND_DONE, "", "MPBZ 05: no file matches: nothing printed");
            expect_text(du, " QQY1,N", MON_COMMAND_DONE, "", "MPBY 05: QQY1,N: nothing printed");
            check(!exists("LANE2", "QQY1.TEMP") && !exists("LANE2", "QQY12.TEMP"),
                  "MPBY 05: the exact name and the longer one both deleted");
            expect_text(du, " qqz,n", MON_COMMAND_DONE, "", "MPBZ 06: QQZ,N: nothing printed");
            check(!exists("LANE2", "QQZ1.TEMP") && !exists("LANE2", "QQZ2.DATA") && exists("LANE2", "QQW.TEMP"),
                  "MPBZ 06: both QQZ files deleted, any type; QQW kept");
            check(exists("SYSTEM", "QQV1.TEMP"), "SYSTEM's files untouched");
            /* NAME:TYPE by a user other than SYSTEM (lane 2, MON lane low 2026-12-22, WSL ~/laneB-keep/qdel2, as
             * USER-ENVIRONMENT, the UE installer's line DELETE-USERS-FILES NDP-COMPILER:PROG N): QQE1:TEMP N deleted
             * QQE1:TEMP and printed nothing, QQE2:TEMP kept; NDP-COMPILER:PROG N with no such file printed nothing. */
            file("LANE2", "QQT1.TEMP", "");
            file("LANE2", "QQT1.DATA", "");
            file("LANE2", "QQT2.TEMP", "");
            expect_text(du, " QQT1:TEMP N", MON_COMMAND_DONE, "", "qdel2: QQT1:TEMP N: nothing printed");
            check(!exists("LANE2", "QQT1.TEMP") && exists("LANE2", "QQT1.DATA") && exists("LANE2", "QQT2.TEMP"),
                  "qdel2: only QQT1:TEMP deleted; the other type and the other name kept");
            expect_text(du, " NDP-COMPILER:PROG N", MON_COMMAND_DONE, "", "qdel2: no file of that name: nothing printed");
            /* another user with Y on the line (probe MPCD as RONNY, section 5): every file asked, the first too */
            {
                file("LANE2", "QQE1.TEMP", "");
                file("LANE2", "QQE2.TEMP", "");
                MonFileListEntry le[4];
                size_t lc = 0;
                char lwhy[200], want[200];
                check(mon_file_list("LANE2", "QQE", "", le, 4, &lc, lwhy, sizeof lwhy) == 0 && lc == 2 &&
                          strcmp(le[0].name_type, "QQE1:TEMP") == 0,
                      "QQE1 and QQE2 of LANE2 listed in that order");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:LANE2)QQE1:TEMP;1? ", le[0].object_index);
                int r = run(du, " QQE,Y", why, sizeof why);
                check(r == MON_COMMAND_ASK && out_len == 0 && strcmp(why, want) == 0,
                      "MPCD 04 as RONNY: the first file asked, nothing printed before");
                (void)snprintf(want, sizeof want, "FILE %u : (PACK-ONE:LANE2)QQE2:TEMP;1? ", le[1].object_index);
                r = run(du, " QQE,Y,N", why, sizeof why);
                check(r == MON_COMMAND_ASK && strcmp(why, want) == 0 && exists("LANE2", "QQE1.TEMP"),
                      "MPCD 04 as RONNY: N kept the first, the second asked");
                r = run(du, " QQE,Y,N,Y", why, sizeof why);
                check(r == MON_COMMAND_DONE && !exists("LANE2", "QQE2.TEMP") && exists("LANE2", "QQW.TEMP"),
                      "MPCD 04 as RONNY: Y deleted the second, done; QQW untouched");
            }
        }
    }
    /* LIST-FILES through 70B from an ND-100 program (nd-lang probe MOYP on lane 2, SYSTEM,
     * docs/measurements/set-temporary-file-lane2-2026-12-13.md section 5): LIST-FILES MOY,TERMINAL listed the
     * files that start MOY, one line each with CR LF and nothing before the first, and came back at P+1.
     * Without an output file (MOYL, MOYN) SINTRAN III waited for the terminal: that stops by name. */
    {
        const MonCommandFn lf = mon_command_at_door("LIST-FILES", MON_DOOR_70B_ND100);
        char why[300];
        check(lf != NULL, "LIST-FILES has a 70B door");
        if (lf) {
            expect_text(lf, " abcdef,terminal", MON_COMMAND_DONE, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n",
                        "70B LIST-FILES ABCDEF,TERMINAL");
            check(run(lf, " abcdef", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED, "70B LIST-FILES ABCDEF stops by name");
            check(run(lf, " abcdef,", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED, "70B LIST-FILES ABCDEF, stops by name");
            /* FIND-FILE's line (sintranx call log: 70B 'LIST-FILE ()GREP,,'), nd-lang probe M70LF on lane 2, SYSTEM,
             * docs/measurements/moncall-70b-list-files-find-file-lane2-2026-12-22.md: three fields with the output
             * file and the third left empty listed to the terminal at once, the same lines as MOYP, and came back at
             * P+1; a name no file fits printed nothing. */
            expect_text(lf, " ()abcdef,,", MON_COMMAND_DONE, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n",
                        "70B LIST-FILES ()ABCDEF,, (M70LF case 04)");
            expect_text(lf, " ()nosuchqx,,", MON_COMMAND_DONE, "", "70B LIST-FILES ()NOSUCHQX,, prints nothing (M70LF case 02)");
            /* To an output file from an ND-100 program (nd-lang probe M70L, lane 2, SYSTEM, MON lane low 2026-12-24):
             * 'LIST-FILES,DES-FIL:DESC,DESCRIPTION-FILE:DESC' came back at P+1 with A D T X as loaded and the file held
             * only the listing line, with even parity, as at the @ prompt. */
            {
                char got[256];
                file("LANE2", "LFQO.DESC", "old bytes that the listing replaces");
                expect_text(lf, "abcdef,lfqo:desc", MON_COMMAND_DONE, "", "70B (ND-100) LIST-FILES ABCDEF,LFQO:DESC (M70L)");
                content("LANE2", "LFQO.DESC", got, sizeof got);
                for (size_t k = 0; got[k]; k++) got[k] = (char)(got[k] & 0177);
                check(strcmp(got, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n") == 0,
                      "70B (ND-100) LIST-FILES to a file: the file holds the listing line only");
            }
        }
    }
    /* LIST-FILES through 70B from an ND-500 program (nd-lang probe nd500-probes/M70LG.PLNC on lane 2, user LANE2,
     * MON lane low 2026-12-24; the line ND LINKAGE-LOADER H02 gives at SET-DOMAIN). Every case came back with no
     * error: to the terminal with no file fitting, nothing; to DESCRIPTION-FILE:DESC while LANE2 had none and
     * (SYSTEM)DESCRIPTION-FILE:DESC was there, CR LF NOT WRITE ACCESS CR LF (as the @ prompt's (SYSTEM)OUT9:DATA);
     * after CREATE-FILE, to the file: it held "FILE 1 : (PACK-ONE:LANE2)DESCRIPTION-FILE:DESC;1" CR LF with even
     * parity; to the terminal, that line. */
    {
        const MonCommandFn l5 = mon_command_at_door("LIST-FILES", MON_DOOR_70B_ND500);
        check(l5 != NULL, "LIST-FILES may be given by an ND-500 program (M70LG)");
        if (l5) {
            char got[256];
            expect_text(l5, "nosuchqx:desc,terminal", MON_COMMAND_DONE, "", "70B (ND-500) LIST-FILES to the terminal, no file fits");
            file("SYSTEM", "LFQS.DESC", "x");
            expect_text(l5, "abcdef,lfqs:desc", MON_COMMAND_DONE, "\r\nNOT WRITE ACCESS\r\n",
                        "70B (ND-500) LIST-FILES to SYSTEM's file the user has none of: NOT WRITE ACCESS (M70LG case 2)");
            file("LANE2", "LFQP.DESC", "");
            expect_text(l5, "abcdef,lfqp:desc", MON_COMMAND_DONE, "", "70B (ND-500) LIST-FILES to the user's file (M70LG case 3)");
            content("LANE2", "LFQP.DESC", got, sizeof got);
            for (size_t k = 0; got[k]; k++) got[k] = (char)(got[k] & 0177);
            check(strcmp(got, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n") == 0,
                  "70B (ND-500) LIST-FILES to a file: the file holds the listing line only");
            expect_text(l5, "abcdef,terminal", MON_COMMAND_DONE, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n",
                        "70B (ND-500) LIST-FILES to the terminal (M70LG case 4)");
        }
    }
    /* LIST-FILES through 317B from an ND-500 program (nd-lang probe nd500-probes/M317L.PLNC, MON lane low's lane-2
     * boot 143, SYSTEM, 2026-12-26; BUGS.md M221): "LIST-FILES M317L,," printed its FILE line and gave the normal
     * return, ERRCODE 0; "LIST-FILES ZQNONE,," (no file fits) printed nothing, the normal return, ERRCODE 0. Only
     * that form (the name, then two empty fields) was measured through 317B: an output file stops by name. */
    {
        char dom[64];
        const char *args = NULL;
        int r;
        mon_file_table_set_console(&console);
        out_len = 0;
        out[0] = '\0';
        r = mon_command_execute_317("LIST-FILES ABCDEF,,", dom, sizeof dom, &args, why, sizeof why);
        if (r != MON_COMMAND_DONE) printf("     317B LIST-FILES: %d %s\n", r, why);
        check(r == MON_COMMAND_DONE && strcmp(out, "FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1\r\n") == 0,
              "M317L case 1: 317B LIST-FILES ABCDEF,,: the FILE line, the normal return");
        out_len = 0;
        out[0] = '\0';
        r = mon_command_execute_317("LIST-FILES ZQNONE,,", dom, sizeof dom, &args, why, sizeof why);
        check(r == MON_COMMAND_DONE && out_len == 0, "M317L case 2: 317B LIST-FILES ZQNONE,,: nothing printed");
        out_len = 0;
        out[0] = '\0';
        r = mon_command_execute_317("LIST-FILES ABCDEF,TERMINAL", dom, sizeof dom, &args, why, sizeof why);
        check(r == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
              "317B LIST-FILES with an output file: not measured, stops by name");
        mon_file_table_set_console(NULL);
    }
    expect_text(mon_command_copy_file, "lowc:symb,abcdef:data", MON_COMMAND_DONE,
                "\r\n\"LOWC:SYMB\"\r\nNO SUCH FILE NAME\r\n", "copy-file lowc:symb: LOWC:SYMB quoted");
    expect_text(mon_command_delete_file, "mixed:symb", MON_COMMAND_DONE, "", "del-fi mixed:symb");
    check(!exists("LANE2", "MIXED.SYMB"), "MIXED:SYMB gone");
}

static void test_prompt_ambiguous(void) {
    printf("== AMBIGUOUS COMMAND at the prompt ==\n");
    out_len = 0;
    out[0] = '\0';
    mon_file_table_set_console(&console);
    mon_command_prompt_ambiguous();
    mon_file_table_set_console(NULL);
    check(strcmp(out, "\r\nAMBIGUOUS COMMAND\r\n\r\n") == 0, "CR LF, the text, CR LF, CR LF");
}

/* The host's program starter for a name that is no program: 1, as the hosts answer NO SUCH FILE NAME. */
static int none_start(const char *name, const char *args)
{
    (void)name;
    (void)args;
    return 1;
}

/* UEFLG bit 2 (321B function 3 with the word 000004B) and the refusals that print a name or a command (ndmonlib BUGS
 * M192). Lane 2 as SYSTEM, nd-lang probe M2UF7 and lane2-commands/M2UF7.cmds, 2026-12-23, the bytes in the session
 * log. SINTRAN's error lister (ERLIS, S3ERRP 060033B) prints CR LF, the text, CR LF, and nothing when the bit is set;
 * what the command prints around it stays:
 *   at @, bit clear: LI   CR LF AMBIGUOUS COMMAND CR LF CR LF;  COPY-FILE "M2UFQ:DATA",QQNOSUCH:DATA   CR LF
 *         "QQNOSUCH:DATA" CR LF NO SUCH FILE NAME CR LF;  QQNOSUCH   "QQNOSUCH" CR LF NO SUCH FILE NAME CR LF CR LF
 *   at @, bit set:   CR LF;  CR LF "QQNOSUCH:DATA";  "QQNOSUCH" CR LF
 *   317B, bit clear: CR LF "QQNOSUCH:DATA" CR LF NO SUCH FILE NAME CR LF;  "QQNOSUCH" CR LF NO SUCH FILE NAME CR LF
 *   317B, bit set:   CR LF "QQNOSUCH:DATA";  "QQNOSUCH"
 * (317B LI is in test_mon_handlers, test_ueflg_bit2_keeps_error_M192.) */
static void test_ueflg_bit2_refusals(void)
{
    char path[600], why[300];
    MonContext ctx;
    printf("== UEFLG bit 2: the refusals print what is around the error text only (M2UF7) ==\n");
    mon_session()->ue_flags = 04u;
    out_len = 0;
    out[0] = '\0';
    mon_file_table_set_console(&console);
    mon_command_prompt_ambiguous();
    mon_file_table_set_console(NULL);
    check(strcmp(out, "\r\n") == 0, "@ LI, bit 2: CR LF only");
    expect_text(mon_command_copy_file, "\"M2UFQ:DATA\",QQNOSUCH:DATA", MON_COMMAND_DONE,
                "\r\n\"QQNOSUCH:DATA\"",
                "@ COPY-FILE from a missing file, bit 2: CR LF and the name in quotes");
    check(!exists("LANE2", "M2UFQ.DATA"), "no M2UFQ:DATA made");
    check(program("QQNOSUCH", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"QQNOSUCH\"\r\n") == 0,
          "@ QQNOSUCH, bit 2: the name in quotes, CR LF");
    if (strcmp(out, "\"QQNOSUCH\"\r\n") != 0)
        printf("     got '%s' (%s)\n", out, why);
    mon_set_start_program(none_start);
    static const char *const cmd317[2] = {"COPY-FILE \"M2UFQ:DATA\",QQNOSUCH:DATA", "QQNOSUCH"};
    static const char *const want[2][2] = {
        {"\r\n\"QQNOSUCH:DATA\"\r\nNO SUCH FILE NAME\r\n", "\"QQNOSUCH\"\r\nNO SUCH FILE NAME\r\n"},
        {"\r\n\"QQNOSUCH:DATA\"", "\"QQNOSUCH\""}};
    for (int bit = 0; bit < 2; bit++)
    {
        for (int k = 0; k < 2; k++)
        {
            char what[120];
            mon_session()->ue_flags = bit ? 04u : 0u;
            memset(&ctx, 0, sizeof ctx);
            out_len = 0;
            out[0] = '\0';
            mon_file_table_set_console(&console);
            const MonResult r = mon_command_line_nd100(&ctx, cmd317[k], 1, "ExecuteCommand (317B)");
            mon_file_table_set_console(NULL);
            snprintf(what, sizeof what, "317B %s, bit 2 %s (M2UF7)", cmd317[k],
                     bit ? "set" : "clear");
            if (strcmp(out, want[bit][k]) != 0)
                printf("     got %d '%s' %s\n", (int)r, out,
                       ctx.halt_reason ? ctx.halt_reason : "");
            check(r == MON_SUCCESS && !ctx.halt_requested && strcmp(out, want[bit][k]) == 0, what);
        }
    }
    mon_set_start_program(NULL);
    mon_session()->ue_flags = 0u;
}

/* UE-RUN-C03 (lane 2, WSL ~/laneB-keep/querun2/emulator.err near line 10495): with UEFLG bit 2 set, 317B
 * "CONNECT-FILE (USER-ENVIRONMENT)NEW-MENU-SW:NDPF  90D R" on a missing file of another user printed nothing and
 * came back at P+1; inside it SINTRAN went through ERLIS (261B at 060070B, before the bit-2 test at 060071B). The
 * same command without the bit (typed at @, ~/laneB-keep/qcfue; through 70B, MPBJ 05) printed NO SUCH FILE NAME.
 * Here another user's missing file stands in for it: (RONNY)QQNOSUCH:NDPF, number 90D. */
static void test_ueflg_bit2_connect_file_M192(void)
{
    MonContext ctx;
    printf("== UEFLG bit 2: 317B CONNECT-FILE of another user's missing file prints nothing (UE-RUN-C03) ==\n");
    for (int bit = 0; bit < 2; bit++)
    {
        mon_session()->ue_flags = bit ? 04u : 0u;
        memset(&ctx, 0, sizeof ctx);
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const MonResult r = mon_command_line_nd100(&ctx, "CONNECT-FILE (RONNY)QQNOSUCH:NDPF  90D R", 1,
                                                   "ExecuteCommand (317B)");
        mon_file_table_set_console(NULL);
        const bool ok = bit ? out[0] == '\0' : strstr(out, "NO SUCH FILE NAME") != NULL;
        if (!ok || r != MON_SUCCESS || ctx.halt_requested)
            printf("     got %d '%s' %s\n", (int)r, out, ctx.halt_reason ? ctx.halt_reason : "");
        check(r == MON_SUCCESS && !ctx.halt_requested && ok,
              bit ? "bit 2 set: nothing printed, P+1" : "bit 2 clear: NO SUCH FILE NAME");
    }
    mon_session()->ue_flags = 0u;
}

/* The FILE numbers LIST-FILES prints, measured on lane 2 (sintranx
 * src/docs/measurements-command-class-and-case.md section 4, user LANE2 with one start file
 * A:SYMB; here user NUMB): a new file gets the lowest free number of the user at its create (0
 * too, and a number a delete just freed), a delete frees its number and renumbers nothing, the
 * listing is in number order, E:SYMB and E:DATA are two files, and COPY-FILE to a name that is
 * not there prints NO SUCH FILE NAME and makes nothing. */
static void step(int (*fn)(const char*, char*, size_t), const char* params) {
    char why[300];
    int r = run(fn, params, why, sizeof why);
    if (r != MON_COMMAND_DONE || out_len != 0) {
        printf("     %s: got %d '%s' (%s)\n", params, r, out, why);
        failures++;
    }
}

static void test_file_numbers(void) {
    printf("== FILE numbers ==\n");
    mon_config_set_current_user("NUMB");
    file("NUMB", "A.SYMB", "HELLO\r\n");
    step(mon_command_create_file, "B:SYMB,0");
    step(mon_command_create_file, "C:SYMB,0");
    step(mon_command_create_file, "D:SYMB,0");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)A:SYMB;1\r\nFILE 1 : (PACK-ONE:NUMB)B:SYMB;1\r\n"
                "FILE 2 : (PACK-ONE:NUMB)C:SYMB;1\r\nFILE 3 : (PACK-ONE:NUMB)D:SYMB;1\r\n",
                "B C D made: 0 A, 1 B, 2 C, 3 D");
    step(mon_command_delete_file, "C:SYMB");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)A:SYMB;1\r\nFILE 1 : (PACK-ONE:NUMB)B:SYMB;1\r\n"
                "FILE 3 : (PACK-ONE:NUMB)D:SYMB;1\r\n",
                "C deleted: 0 A, 1 B, 3 D (no renumbering)");
    step(mon_command_create_file, "E:SYMB,0");
    step(mon_command_delete_file, "B:SYMB");
    step(mon_command_delete_file, "D:SYMB");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)A:SYMB;1\r\nFILE 2 : (PACK-ONE:NUMB)E:SYMB;1\r\n",
                "E took the freed 2; B and D deleted: 0 A, 2 E");
    /* F made before anything lists it: it still gets 1, the lowest free, at its create. Made
     * from a name that sorts after E, so a number handed out at the listing would differ. */
    step(mon_command_create_file, "F:SYMB,0");
    step(mon_command_create_file, "G:SYMB,0");
    step(mon_command_delete_file, "G:SYMB");
    step(mon_command_create_file, "H:SYMB,0");
    expect_text(mon_command_copy_file, "I:SYMB,A:SYMB", MON_COMMAND_DONE,
                "\r\n\"I:SYMB\"\r\nNO SUCH FILE NAME\r\n",
                "COPY-FILE I:SYMB,A:SYMB: NO SUCH FILE NAME");
    check(!exists("NUMB", "I.SYMB"), "COPY-FILE made no I:SYMB");
    step(mon_command_create_file, "J:DATA,0");
    step(mon_command_create_file, "E:DATA,0");
    step(mon_command_delete_file, "A:SYMB");
    step(mon_command_create_file, "K:SYMB,0");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)K:SYMB;1\r\nFILE 1 : (PACK-ONE:NUMB)F:SYMB;1\r\n"
                "FILE 2 : (PACK-ONE:NUMB)E:SYMB;1\r\nFILE 3 : (PACK-ONE:NUMB)H:SYMB;1\r\n"
                "FILE 4 : (PACK-ONE:NUMB)J:DATA;1\r\nFILE 5 : (PACK-ONE:NUMB)E:DATA;1\r\n",
                "the end of the lane-2 run: 0 K, 1 F, 2 E, 3 H, 4 J:DATA, 5 E:DATA");
    mon_config_set_current_user("LANE2");
}

/* seventh.corpus (sintranx tests/bak-corpus) lines 10 and 18: NEW1 made, MixEd made, QANS made
 * by the answers; listed with MIXED 2 and QANS 3 (A:SYMB 0, NEW1 1), and after QANS is deleted
 * MIXED keeps 2. Here in a user of its own so the numbers start at 0. */
static void test_file_numbers_seventh(void) {
    printf("== FILE numbers, seventh.corpus ==\n");
    char path[512];
    snprintf(path, sizeof path, "%s/NUMB", root);
    (void)nftw(path, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    mkdir(path, 0700);
    mon_config_set_current_user("NUMB");
    {
        /* the numbers the first test left in USERS.JSON go with its files */
        static const char* const gone[] = {"K:SYMB", "F:SYMB", "E:SYMB", "H:SYMB", "J:DATA",
                                           "E:DATA"};
        for (size_t i = 0; i < 6; i++) (void)mon_config_forget_object_index("NUMB", gone[i]);
    }
    file("NUMB", "A.SYMB", "HELLO\r\n");
    step(mon_command_create_file, "NEW1:SYMB,0");
    step(mon_command_create_file, "MIXED:SYMB,0");
    step(mon_command_create_file, "QANS:SYMB,0");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)A:SYMB;1\r\nFILE 1 : (PACK-ONE:NUMB)NEW1:SYMB;1\r\n"
                "FILE 2 : (PACK-ONE:NUMB)MIXED:SYMB;1\r\nFILE 3 : (PACK-ONE:NUMB)QANS:SYMB;1\r\n",
                "MIXED 2, QANS 3 as made");
    step(mon_command_delete_file, "QANS:SYMB");
    expect_text(mon_command_list_files, ",TERMINAL", MON_COMMAND_DONE,
                "FILE 0 : (PACK-ONE:NUMB)A:SYMB;1\r\nFILE 1 : (PACK-ONE:NUMB)NEW1:SYMB;1\r\n"
                "FILE 2 : (PACK-ONE:NUMB)MIXED:SYMB;1\r\n",
                "QANS deleted: MIXED keeps 2");
    mon_config_set_current_user("LANE2");
}

/* A word at @ that names a reentrant subsystem: RECOVER looks in the reentrant table before it opens a file (S3CP
 * 070150B-070310B; nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md, lane 2). */
static int found_is(const char* name, unsigned segment) {
    const MonReentrant* r = mon_command_reentrant_found();
    return r && strcmp(r->name, name) == 0 && r->segment == segment && r->start == 0u;
}

static void test_reentrant_subsystems(void) {
    char path[512], why[300];
    FILE* f;
    printf("== a reentrant subsystem typed by name ==\n");
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", root);
    f = fopen(path, "w");
    fputs("{\"first_free\": 90, \"segments\": [], \"reentrant\": ["
          "{\"name\": \"FILE-RESTORE-A\", \"start\": 0, \"restart\": 1, \"segment\": 90},"
          "{\"name\": \"BATCH-PG\", \"start\": 0, \"restart\": 1, \"segment\": 92},"
          "{\"name\": \"NOTIS-DS\", \"start\": 0, \"restart\": 1, \"segment\": 94},"
          "{\"name\": \"NOTIS-WP-NO-M\", \"start\": 0, \"restart\": 1, \"segment\": 95},"
          "{\"name\": \"NOTIS-CALC-SW-D03\", \"start\": 0, \"restart\": 1, \"segment\": 96}]}\n", f);
    fclose(f);
    mon_segments_forget();
    /* MYPRO-x and ZZ are files only: the file path as before */
    check(program("MYPROG", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM &&
              ends_with(path, "/LANE2/MYPROG.PROG"), "MYPROG, no subsystem: the file");
    check(program("XYZZY-QQ", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"XYZZY-QQ\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0, "no subsystem, no file");
    /* Two subsystems start with NOTIS: AMBIGUOUS SUBSYSTEM, no file opened */
    check(program("NOTIS", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\r\nAMBIGUOUS SUBSYSTEM\r\n\r\n") == 0, "NOTIS: AMBIGUOUS SUBSYSTEM");
    /* Found, as LANE2 too: lane 2 started a subsystem DUMP-PROGRAM-REENTRANT made for user RONNY (nd-lang
     * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5), nothing printed, no file opened */
    check(program("N-W", path, sizeof path, why, sizeof why) == MON_COMMAND_START_REENTRANT && out_len == 0 &&
              found_is("NOTIS-WP-NO-M", 95), "N-W shortens NOTIS-WP-NO-M only: started as LANE2");
    check(program("NOTIS-DS", path, sizeof path, why, sizeof why) == MON_COMMAND_START_REENTRANT &&
              out_len == 0 && found_is("NOTIS-DS", 94) && strstr(why, "NOTIS-DS") != NULL,
          "NOTIS-DS as LANE2: the subsystem, why names it for a caller that cannot start one");
    /* A whole subsystem name of 17 characters in the table is looked up and started: lane 2 boots 585 and 629
     * (new-planc tools/image/lane2-commands/NOTIS-UE1C.cmds and NOTIS-UE1D.cmds, 2026-12-27) started
     * NOTIS-CALC-SW-D03, listed by LIST-REENTRANT, as SYSTEM and, in 629, after a log-in as NOTIS; the
     * not-listed QQQQQ-CALC-SW-D03 gave TOO LONG PARAMETER each time (test_command_line.c, two_piece_bank).
     * An earlier note here (application lane, 2026-12-23, ~/app-l2/nclseg, no longer on disc) said TOO LONG
     * PARAMETER for NOTIS-CALC-SW-D03 after a NOTIS log-in; the two boots with the table shown did not repeat it. */
    check(program("NOTIS-CALC-SW-D03", path, sizeof path, why, sizeof why) == MON_COMMAND_START_REENTRANT &&
              out_len == 0,
          "a subsystem name of 17 characters in the table: started (lane 2 boots 585, 629)");
    /* A name of 16 characters still goes to the look-up: NO SUCH FILE NAME (lane 2, ~/laneB-keep/qlen) */
    check(program("ABCDEFGHIJKLMNOP", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ABCDEFGHIJKLMNOP\"\r\nNO SUCH FILE NAME\r\n\r\n") == 0,
          "16 characters: NO SUCH FILE NAME");
    /* A name part of 17 characters with a user part or a type: TOO LONG PARAMETER too (lane 2, SYSTEM,
     * MON lane low 2026-12-23, ~/laneB-keep/qlen) */
    check(program("(UTILITY)ABCDEFGHIJKLMNOPQ", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"(UTILITY)ABCDEFGHIJKLMNOPQ\"\r\nTOO LONG PARAMETER\r\n\r\n") == 0,
          "(UTILITY) and 17 characters: TOO LONG PARAMETER");
    check(program("ABCDEFGHIJKLMNOPQ:PROG", path, sizeof path, why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(out, "\"ABCDEFGHIJKLMNOPQ:PROG\"\r\nTOO LONG PARAMETER\r\n\r\n") == 0,
          "17 characters and :PROG: TOO LONG PARAMETER");
    /* A name with a left bracket is a file name only */
    check(program("(LANE2)MYPROG", path, sizeof path, why, sizeof why) == MON_COMMAND_START_PROGRAM,
          "(LANE2)MYPROG: no table look-up");
    mon_config_set_current_user("SYSTEM");
    check(program("NOTIS-D", path, sizeof path, why, sizeof why) == MON_COMMAND_START_REENTRANT && out_len == 0 &&
              found_is("NOTIS-DS", 94), "NOTIS-D shortens NOTIS-DS: the subsystem");
    check(program("FILE-R", path, sizeof path, why, sizeof why) == MON_COMMAND_START_REENTRANT &&
              found_is("FILE-RESTORE-A", 90), "FILE-R shortens FILE-RESTORE-A");
    {
        const char* args = NULL;
        check(mon_command_program("BATCH-PG ABC,DEF", path, sizeof path, &args, why, sizeof why) ==
                      MON_COMMAND_START_REENTRANT &&
                  found_is("BATCH-PG", 92) && args && strcmp(args, " ABC,DEF") == 0,
              "BATCH-PG ABC,DEF: the subsystem, the rest of the line for the program");
    }
    mon_config_set_current_user("LANE2");
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", root);
    remove(path);
    mon_segments_forget();
}

/* mon_nd100_reentrant_enter: every page of the segment into page tables 1 and 2 as 323B enters an area page. */
static unsigned ent_count, ent_pit[256], ent_page[256], ent_prot[256], ent_phys[256], ent_mem_pages;
static uint16_t ent_word_101;
static int ent_in_memory(void* cpu, unsigned segment, const uint16_t* words, unsigned pages, uint32_t* first_page,
                         char* why, size_t why_max) {
    (void)cpu; (void)segment; (void)why; (void)why_max;
    ent_mem_pages = pages;
    ent_word_101 = words[0101u * 1024u];
    *first_page = 0200u;
    return 0;
}
static void ent_pit_write(void* cpu, unsigned pit, unsigned page, uint16_t protect, uint32_t phys) {
    (void)cpu;
    if (ent_count < 256u) {
        ent_pit[ent_count] = pit; ent_page[ent_count] = page; ent_prot[ent_count] = protect;
        ent_phys[ent_count] = (unsigned)phys;
    }
    ent_count++;
}

static void test_reentrant_enter(void) {
    char path[512], why[300];
    FILE* f;
    MonContext ctx;
    printf("== a reentrant subsystem's pages entered ==\n");
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", root);
    f = fopen(path, "w");
    fputs("{\"first_free\": 90, \"segments\": [{\"name\": \"REGSG\", \"number\": 90, \"file\": \"(SYSTEM)PREGSA\","
          " \"pages\": 66, \"logad\": 64, \"sgsta\": 57344}],"
          " \"reentrant\": [{\"name\": \"REGSUB\", \"start\": 0, \"restart\": 0, \"segment\": 90}]}\n", f);
    fclose(f);
    snprintf(path, sizeof path, "%s/SEGMENTS", root);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/SEGMENTS/132.SEG", root);
    f = fopen(path, "wb");
    for (unsigned pg = 0; pg < 66u; pg++)
        for (unsigned w = 0; w < 1024u; w++) {
            const unsigned v = w == 0u ? pg : 0u;
            fputc((int)(v >> 8), f);
            fputc((int)(v & 0377u), f);
        }
    fclose(f);
    mon_segments_forget();
    memset(&ctx, 0, sizeof ctx);
    ctx.nd100_segment_in_memory = ent_in_memory;
    ctx.nd100_pit_write = ent_pit_write;
    ent_count = 0;
    /* REENT keeps RSEGM's high byte (J source 12-EX-MRES-SINA.NPL, OUT: RTREF.RSEGM/\177400+D0=:X.RSEGM) */
    mon_session_rt(mon_session())->w[MON_RT_RSEGM] = 0012345u;
    check(mon_nd100_reentrant_enter(&ctx, 0132u, why, sizeof why) == 0, "segment 132B entered");
    check(mon_session_rt(mon_session())->w[MON_RT_RSEGM] == 0012132u, "RSEGM: high byte kept, low byte 132B");
    mon_session_rt(mon_session())->w[MON_RT_RSEGM] = 0u;
    ent_count = 0;
    check(mon_nd100_reentrant_enter(&ctx, 0132u, why, sizeof why) == 0, "segment 132B entered again");
    check(ent_mem_pages == 66u && ent_word_101 == 0101u, "the segment's 66 pages, as SEGMENTS/132.SEG holds them");
    check(ent_count == 66u && ent_pit[0] == 1u && ent_page[0] == 0u && ent_phys[0] == 0200u &&
              ent_pit[077] == 1u && ent_page[077] == 077u && ent_pit[0100] == 2u && ent_page[0100] == 0u &&
              ent_phys[0101] == 0301u && ent_prot[0101] == 060000u,
          "pages 0-77B in table 1, 100B on in table 2, protect SGSTA AND 073777B, the segment's own pages");
    check(mon_session_rt(mon_session())->w[MON_RT_RSEGM] == 0132u && mon_program()->subsystem_segment == 0132u,
          "RSEGM and the program's subsystem segment are 132B");
    ctx.nd100_pit_write = NULL;
    check(mon_nd100_reentrant_enter(&ctx, 0132u, why, sizeof why) == -1 && strstr(why, "no ND-100 page tables"),
          "a host without page-table hooks: refused with why");
    check(mon_nd100_reentrant_enter(&(MonContext){.nd100_segment_in_memory = ent_in_memory,
                                                  .nd100_pit_write = ent_pit_write}, 0133u, why, sizeof why) == -1,
          "no segment 133B: refused");
    snprintf(path, sizeof path, "%s/SEGMENTS/132.SEG", root);
    remove(path);
    snprintf(path, sizeof path, "%s/SEGMENTS", root);
    rmdir(path);
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", root);
    remove(path);
    mon_segments_forget();
}

/* The registers a program starts with: what the program before had at its MON 0 (lane 2, probe REGSA: nd-lang
 * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5). */
static void test_start_registers(void) {
    MonContext ctx;
    MonArgs_0B a;
    uint16_t r[6] = {0};
    printf("== the registers a program starts with ==\n");
    memset(&ctx, 0, sizeof ctx);
    memset(&a, 0, sizeof a);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    check(mon_nd100_start_registers(r) == 0, "after a log-in: none left by a program");
    mon_program_load(MON_CPU_ND100, "(SYSTEM)PREGSA:PROG", 0u);
    /* REGSA's end: X 11 T 22 D 33 A 44 B 55, L 64 as lane 2 printed it in the next start */
    mon_program_note_nd100_call(0131u, 044u, 033u, 022u, 011u, 064u, 055u);
    (void)mon_work_0B_ExitFromProgram(&ctx, &a);
    check(mon_nd100_start_registers(r) == 1 && r[0] == 011u && r[1] == 022u && r[2] == 044u && r[3] == 033u &&
              r[4] == 064u && r[5] == 055u,
          "after MON 0: X 11 T 22 A 44 D 33 L 64 B 55, as the next program and subsystem started on lane 2");
    /* A log-out and a new log-in leave the block as it is: lane 2 (SINTRAN III VSX/500 L), LANE2 ran PTMT and
     * TAILT, logged out and in again, and TAILT started with X 002000, the X of the last MON 0; SYSTEM the same
     * (nd-lang docs/measurements/lane-c-round6-2026-12-14.md section 1). Measured with the same user only. */
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
    check(mon_nd100_start_registers(r) == 1 && r[0] == 011u && r[1] == 022u && r[2] == 044u && r[3] == 033u &&
              r[4] == 064u && r[5] == 055u,
          "a new log-in: the block of the last MON 0 is kept");
    /* ESCAPE stops REGSW in its loop with X 11 T 22 A 44 D 33 L 64 B 55: lane 2 started the next
     * program with those (ndmonlib BUGS M99; L07 ESCOP 002170B, SRB 10 into the start block 144330B) */
    {
        const uint16_t stopped[8] = {01234u, 011u, 022u, 044u, 033u, 064u, 0u, 055u};
        mon_nd100_escape_registers(stopped);
    }
    check(mon_nd100_start_registers(r) == 1 && r[0] == 011u && r[1] == 022u && r[2] == 044u && r[3] == 033u &&
              r[4] == 064u && r[5] == 055u,
          "after an ESCAPE stop: the stopped program's X T A D L B, as lane 2 (REGSW)");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
}

/* USER-STATISTICS through 70B from an ND-100 program (the UE installer: USER-STATISTICS,<<P1>>:<P0>,<TEMPFILE>, and
 * XMSG-IN-L03: USER-STATISTICS,<P0>,<TEMPFILE>). Text and forms from lane 2 (nd-lang
 * tools/image/lane2-commands/UST1.cmds, 2026-12-21, docs/measurements/test-system-layout-2026-12-13.md round 39); the
 * users' entry values are the lane-2 pack's (users_json_from_pack.py). */
static const char ust_system[] =
    "USER 0 : PACK-ONE:SYSTEM\r\n"
    "              CREATED 13.09.05  JULY 6, 1998\r\n"
    "              LAST DATE ENTERED 09.34.38  DECEMBER 16, 1988\r\n"
    "              DEFAULT PUBLIC ACCESS : READ\r\n"
    "              DEFAULT FRIEND ACCESS : READ, WRITE, APPEND\r\n"
    "              DEFAULT OWN ACCESS : READ, WRITE, APPEND, DIRECTORY\r\n"
    "              17092 PAGES USED OUT OF 24750 PAGES\r\n"
    "              MAXIMUM NUMBER OF FILES : 256\r\n";
static const char ust_floppy[] =
    "USER 1 : PACK-ONE:FLOPPY-USER\r\n"
    "              CREATED 13.10.10  JULY 6, 1998\r\n"
    "              DEFAULT PUBLIC ACCESS : READ\r\n"
    "              DEFAULT FRIEND ACCESS : READ, WRITE, APPEND\r\n"
    "              DEFAULT OWN ACCESS : READ, WRITE, APPEND, DIRECTORY\r\n"
    "              0 PAGES USED OUT OF 0 PAGES\r\n"
    "              MAXIMUM NUMBER OF FILES : 256\r\n";
static const char ust_ronny[] =
    "USER 7 : PACK-ONE:RONNY\r\n"
    "              CREATED 20.07.27  SEPTEMBER 19, 1998\r\n"
    "              LAST DATE ENTERED 09.55.29  DECEMBER 16, 1988\r\n"
    "              DEFAULT PUBLIC ACCESS : NONE\r\n"
    "              DEFAULT FRIEND ACCESS : READ, WRITE, APPEND, COMMON, DIRECTORY\r\n"
    "              DEFAULT OWN ACCESS : READ, WRITE, APPEND, COMMON, DIRECTORY\r\n"
    "              5 PAGES USED OUT OF 500 PAGES\r\n"
    "              MAXIMUM NUMBER OF FILES : 256\r\n";

static void test_user_statistics(void)
{
    printf("== USER-STATISTICS through 70B ==\n");
    const MonCommandFn us = mon_command_at_door("USER-STATISTICS", MON_DOOR_70B_ND100);
    check(us != NULL, "USER-STATISTICS has a 70B door");
    if (!us)
        return;
    char path[512], why[300], saved[4096], all[2048];
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "rb");
    const size_t saved_len = f ? fread(saved, 1, sizeof saved, f) : 0;
    if (f)
        fclose(f);
    f = fopen(path, "w");
    fputs("{ \"users\": [\n"
          " { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0, "
          "\"ndfs.enter_count\": 1,"
          " \"ndfs.user_date_created\": 3251425861, \"ndfs.last_entered\": 2602604710,"
          " \"ndfs.pages_reserved\": 24750, \"ndfs.pages_used\": 17092, "
          "\"ndfs.default_file_access\": 1271 },\n"
          " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7, "
          "\"ndfs.enter_count\": 0,"
          " \"ndfs.user_date_created\": 3261546971, \"ndfs.last_entered\": 2602606045,"
          " \"ndfs.pages_reserved\": 500, \"ndfs.pages_used\": 5, \"ndfs.default_file_access\": "
          "1023 },\n"
          " { \"name\": \"FLOPPY-USER\", \"directory_index\": 0, \"user_index\": 1, "
          "\"ndfs.enter_count\": 0,"
          " \"ndfs.user_date_created\": 3251425930, \"ndfs.last_entered\": 0,"
          " \"ndfs.pages_reserved\": 0, \"ndfs.pages_used\": 0, \"ndfs.default_file_access\": 1271 "
          "},\n"
          " { \"name\": \"SCRATCH\", \"directory_index\": 0, \"user_index\": 4 },\n"
          " { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 8 },\n"
          " { \"name\": \"RONNY-DS\", \"directory_index\": 0, \"user_index\": 9, "
          "\"ndfs.enter_count\": 0,"
          " \"ndfs.user_date_created\": 3261546971, \"ndfs.last_entered\": 2602606045,"
          " \"ndfs.pages_reserved\": 500, \"ndfs.pages_used\": 5, \"ndfs.default_file_access\": "
          "1023 }\n"
          "] }\n",
          f);
    fclose(f);
    static MonDirectoryHost disc;
    disc = *mon_host_files_builtin();
    disc.dir_entry = disc_dir_entry;
    MonHostServices hs = {0};
    hs.directories = &disc;
    mon_host_services_set(&hs);
    expect_text(us, " SYSTEM,TERMINAL", MON_COMMAND_DONE, ust_system,
                "UST1: USER-STATISTICS SYSTEM,TERMINAL");
    expect_text(us, ",PACK-ONE:SYSTEM,TERMINAL", MON_COMMAND_DONE, ust_system,
                "UST1: the installer's form <dir>:<user> gives the same");
    expect_text(us, ",:SYSTEM,TERMINAL", MON_COMMAND_DONE, ust_system,
                "UST1: an empty directory name: the same");
    /* The UE installer UE-INSTALL-C01 with no UE yet (nd-lang application lane, lane B run queinst1b, WSL
     * ~/laneB-keep/queinst1b, 2026-12-23): 317B "USER-STATISTICS PACK-ONE:USER-ENVIRONMENT,,," printed the user's
     * block on the terminal at once, no CR LF before it, and the program went on. */
    expect_text(us, " PACK-ONE:SYSTEM,,,", MON_COMMAND_DONE, ust_system,
                "queinst1b: the name and three empty fields: the block on the terminal");
    check(run(us, " SYSTEM,", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "the name and one empty field: not measured, stops by name");
    expect_text(us, ",SYS,TERMINAL", MON_COMMAND_DONE, ust_system,
                "UST1: the start of a name: SYS is SYSTEM");
    /* UST1: RONNY, public NONE - RONNY is also the start of RONNY-DS here, so its block is checked in the nust1
     * part below, followed by RONNY-DS's. */
    expect_text(us, ",FLOPPY-USER,TERMINAL", MON_COMMAND_DONE, ust_floppy,
                "UST1: never entered (last entered 0): no LAST DATE ENTERED line");
    expect_text(us, ",NOBODY,TERMINAL", MON_COMMAND_DONE, "",
                "UST1: no such user: nothing printed");
    check(run(us, ",LANE2,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "a user whose entry values are not known: stops by name, no number made up");
    expect_text(us, ",OTHER:SYSTEM,TERMINAL", MON_COMMAND_DONE, "",
                "UST2: a directory name no directory has: nothing printed (one directory entered)");
    /* The start of more than one name (the NOTIS lane, lane 2, wp1w-ds.img with NOTIS user 10 and NOTIS-DS user 11,
     * run ~/notis-lane/l2/nust1): NOTIS and NOT each printed both blocks in user-index order, the normal block each,
     * nothing between them; NOTIS-DS only its own. Here RONNY (7) and RONNY-DS (9). S fits SYSTEM and SCRATCH, and
     * SCRATCH's values are not known, so that stops by name before printing. */
    {
        char both[1024], ds[512];
        (void)snprintf(ds, sizeof ds, "%s", ust_ronny);
        char* at = strstr(ds, "USER 7 : PACK-ONE:RONNY\r\n");
        if (at) {
            char rest[512];
            (void)snprintf(rest, sizeof rest, "%s", at + strlen("USER 7 : PACK-ONE:RONNY\r\n"));
            (void)snprintf(at, sizeof ds - (size_t)(at - ds), "USER 9 : PACK-ONE:RONNY-DS\r\n%s", rest);
        }
        (void)snprintf(both, sizeof both, "%s%s", ust_ronny, ds);
        expect_text(us, ",RON,TERMINAL", MON_COMMAND_DONE, both,
                    "nust1: the start of two names: both blocks, in user-index order");
        expect_text(us, ",RONNY,TERMINAL", MON_COMMAND_DONE, both,
                    "nust1: a whole name that is also the start of another: both blocks (NOTIS gave NOTIS and NOTIS-DS)");
        expect_text(us, ",RONNY-DS,TERMINAL", MON_COMMAND_DONE, ds, "nust1: the longer name: only its block");
    }
    check(run(us, ",S,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "S: SYSTEM and SCRATCH, SCRATCH's values not known: stops by name before printing");
    /* Typed at @ (MON lane low boot 100, lane 2, SYSTEM on wp1w-ds.img, WSL ~/mlow-keep/b100-lost-transcript.txt
     * lines 58-79): "USER-STATISTICS NOTIS,TERMINAL" printed the same blocks as through 70B - USER 10 NOTIS, then USER
     * 11 NOTIS-DS - straight after the typed line, nothing before them, then the @ prompt. Here RONNY and RONNY-DS. */
    {
        MonCommandStep step;
        out_len = 0;
        out[0] = '\0';
        mon_file_table_set_console(&console);
        const int r = mon_command_begin("USER-STATISTICS RONNY-DS,TERMINAL", NULL, 0, &step);
        mon_file_table_set_console(NULL);
        char ds[512];
        (void)snprintf(ds, sizeof ds, "USER 9 : PACK-ONE:RONNY-DS\r\n%s",
                       ust_ronny + strlen("USER 7 : PACK-ONE:RONNY\r\n"));
        if (r != MON_COMMAND_DONE || strcmp(out, ds) != 0) printf("     got %d '%s'\n", r, out);
        check(r == MON_COMMAND_DONE && strcmp(out, ds) == 0,
              "boot 100: USER-STATISTICS NAME,TERMINAL typed at @ prints the 70B blocks, nothing before them");
    }
    check(run(us, "", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "no parameters (lane 2 asks USER NAME:; the answers not measured): stops by name");
    /* the output file: not there NO SUCH FILE NAME; there: nothing printed, the text in it with even parity */
    expect_text(us, ",SYSTEM,UST9:TEMP", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                "UST1: UST-NOFILE: the file not there: NO SUCH FILE NAME");
    file("LANE2", "UST9.TEMP", "OLD TEXT THAT IS LONGER");
    expect_text(us, ",PACK-ONE:SYSTEM,UST9:TEMP", MON_COMMAND_DONE, "",
                "UST1: to the temporary file: nothing printed");
    {
        char host[512];
        unsigned char b[600];
        (void)snprintf(host, sizeof host, "%s/LANE2/UST9.TEMP", root);
        FILE *fp = fopen(host, "rb");
        const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
        if (fp)
            fclose(fp);
        int same = got == sizeof ust_system - 1u;
        for (size_t i = 0; same && i < got; i++)
            same = (b[i] & 0177) == (unsigned char)ust_system[i] &&
                   !(__builtin_parity(b[i] & 0377) & 1);
        check(same, "UST1: the file holds the same text, even parity, nothing after it (399 bytes "
                    "on lane 2)");
    }
    /* all users: an empty name lists every user in user-index order; LANE2 has no values, so stop by name */
    check(run(us, ",,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "all users with one not known: stops before printing");
    f = fopen(path, "w");
    fputs("{ \"users\": [\n"
          " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7, "
          "\"ndfs.enter_count\": 0,"
          " \"ndfs.user_date_created\": 3261546971, \"ndfs.last_entered\": 2602606045,"
          " \"ndfs.pages_reserved\": 500, \"ndfs.pages_used\": 5, \"ndfs.default_file_access\": "
          "1023 },\n"
          " { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0, "
          "\"ndfs.enter_count\": 1,"
          " \"ndfs.user_date_created\": 3251425861, \"ndfs.last_entered\": 2602604710,"
          " \"ndfs.pages_reserved\": 24750, \"ndfs.pages_used\": 17092, "
          "\"ndfs.default_file_access\": 1271 },\n"
          " { \"name\": \"FLOPPY-USER\", \"directory_index\": 0, \"user_index\": 1, "
          "\"ndfs.enter_count\": 0,"
          " \"ndfs.user_date_created\": 3251425930, \"ndfs.last_entered\": 0,"
          " \"ndfs.pages_reserved\": 0, \"ndfs.pages_used\": 0, \"ndfs.default_file_access\": 1271 "
          "}\n"
          "] }\n",
          f);
    fclose(f);
    (void)snprintf(all, sizeof all, "%s%s%s", ust_system, ust_floppy, ust_ronny);
    expect_text(us, ",,TERMINAL", MON_COMMAND_DONE, all,
                "UST1: ,,TERMINAL lists every user by user index");
    /* Two directories entered (nd-lang UST2.cmds, lane 2 at 48 bits, 2026-12-21): a bare name, :NAME, PACK-ONE:NAME and
     * an empty name read the main directory only; a directory name no directory has prints nothing; the floppy's own
     * users (2105:FLOPPY-USER gave USER 0 : 210518C03-SW-01D:FLOPPY-USER with no access lines) are not kept here, so
     * that stops by name, as does a bare name when the floppy is also a default directory (UST3: both blocks). */
    {
        static MonDirectoryHost two;
        two = *mon_host_files_builtin();
        two.dir_count = ust_dir_count;
        two.dir_entry = ust_dir_entry;
        MonHostServices hs2 = {0};
        hs2.directories = &two;
        mon_host_services_set(&hs2);
        floppy_default = false;
        expect_text(us, " SYSTEM,TERMINAL", MON_COMMAND_DONE, ust_system,
                    "UST2: two directories, SYSTEM: the main directory's block");
        expect_text(us, ",PACK-ONE:SYSTEM,TERMINAL", MON_COMMAND_DONE, ust_system,
                    "UST2: PACK-ONE:SYSTEM the same");
        expect_text(us, ",:FLOPPY-USER,TERMINAL", MON_COMMAND_DONE, ust_floppy,
                    "UST2: :FLOPPY-USER: PACK-ONE's FLOPPY-USER");
        expect_text(us, ",FLOPPY-USER,TERMINAL", MON_COMMAND_DONE, ust_floppy,
                    "UST2: FLOPPY-USER: PACK-ONE's FLOPPY-USER only");
        expect_text(us, ",,TERMINAL", MON_COMMAND_DONE, all,
                    "UST2: an empty name: the main directory's users only");
        expect_text(us, ",NOSUCHDIR:SYSTEM,TERMINAL", MON_COMMAND_DONE, "",
                    "UST2: a directory name no directory has: nothing printed");
        check(run(us, ",2105:FLOPPY-USER,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
                  out_len == 0,
              "UST2: a user of the floppy: its entry is not kept, stops by name");
        floppy_default = true;
        check(
            run(us, ",FLOPPY-USER,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
                out_len == 0,
            "UST3: the floppy a default directory too: a bare name needs its users, stops by name");
        floppy_default = false;
        mon_host_services_set(&hs);
    }
    /* two object blocks: 512 files (OBL1: GIVE-OBJECT-BLOCKS SYSTEM,1, then USER-STATISTICS gave 512) */
    check(mon_config_give_object_blocks("SYSTEM", 1u, why, sizeof why) == 0,
          "SYSTEM given a second object block");
    {
        unsigned blocks = 0;
        if (mon_config_get_object_blocks("SYSTEM", &blocks) == 1 && blocks == 2u)
        {
            run(us, ",SYSTEM,TERMINAL", why, sizeof why);
            check(strstr(out, "MAXIMUM NUMBER OF FILES : 512\r\n") != NULL,
                  "OBL1: two object blocks: MAXIMUM NUMBER OF FILES : 512");
        }
        else
        {
            check(0, "SYSTEM has two object blocks");
        }
    }
    f = fopen(path, "wb");
    if (f)
    {
        fwrite(saved, 1, saved_len, f);
        fclose(f);
    }
    mon_host_services_set(NULL);
}

/* The two directories of ust_dir_entry, the floppy with its counts as the host reads them from the image (boot
 * 129's floppy: 1 unreserved, 304 unused, 616 pages, largest area 200). counted_known false: the host gives none. */
static bool counted_known = true;
static bool counted_main = false;
static int counted_dir_entry(void *ctx, int i, MonDirectoryInfo *d)
{
    const int r = ust_dir_entry(ctx, i, d);
    if (r == 0 && i == 1)
    {
        d->has_disc_counts = counted_known;
        d->pages_unreserved = 1u;
        d->pages_unused = 304u;
        d->largest_free_area = 200u;
        d->is_main = counted_main;
    }
    return r;
}

/* A host directory list with lane 2's disc and a size set for the root (DIRECTORY-STATISTICS). */
static uint32_t sized_pages = 36945u; /* lane 2's PACK-ONE: OUT OF 36945 PAGES */
static int sized_dir_entry(void *ctx, int i, MonDirectoryInfo *d)
{
    const int r = disc_dir_entry(ctx, i, d);
    if (r == 0)
        d->size_pages = sized_pages;
    return r;
}

/* DIRECTORY-STATISTICS through 70B from an ND-100 program (INST-BASY-I05). Text, questions and the output file from
 * lane 2 (nd-lang docs/measurements/test-system-layout-2026-12-13.md rounds 29 to 31: probe DSTA, command files
 * DST2, DST3); the four numbers are sintranx's own emulated counts for a folder root, the owner's decision
 * 2026-12-21: OUT OF the size the host gives, UNRESERVED size - the users' reserved pages - 7, UNUSED size - the
 * users' used pages - 7, the largest area = UNUSED (BUGS M174). The users here are lane 2's nine with their counts
 * (ndtool -u of the lane-2 pack), so UNRESERVED comes out as lane 2's 4986. */
static void test_directory_statistics(void)
{
    printf("== DIRECTORY-STATISTICS through 70B ==\n");
    const MonCommandFn ds = mon_command_at_door("DIRECTORY-STATISTICS", MON_DOOR_70B_ND100);
    check(ds != NULL, "DIRECTORY-STATISTICS has a 70B door");
    if (!ds)
        return;
    char path[512], why[300], saved[4096];
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "rb");
    const size_t saved_len = f ? fread(saved, 1, sizeof saved, f) : 0;
    if (f)
        fclose(f);
    f = fopen(path, "w");
    fputs("{ \"users\": [\n"
          " { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0, "
          "\"ndfs.pages_reserved\": 24750,"
          " \"ndfs.pages_used\": 17091 },\n"
          " { \"name\": \"FLOPPY-USER\", \"directory_index\": 0, \"user_index\": 1, "
          "\"ndfs.pages_reserved\": 0,"
          " \"ndfs.pages_used\": 0 },\n"
          " { \"name\": \"UTILITY\", \"directory_index\": 0, \"user_index\": 2, "
          "\"ndfs.pages_reserved\": 1002,"
          " \"ndfs.pages_used\": 184 },\n"
          " { \"name\": \"BPUN-FILES\", \"directory_index\": 0, \"user_index\": 3, "
          "\"ndfs.pages_reserved\": 1000,"
          " \"ndfs.pages_used\": 0 },\n"
          " { \"name\": \"SCRATCH\", \"directory_index\": 0, \"user_index\": 4, "
          "\"ndfs.pages_reserved\": 2500,"
          " \"ndfs.pages_used\": 58 },\n"
          " { \"name\": \"RT\", \"directory_index\": 0, \"user_index\": 5, "
          "\"ndfs.pages_reserved\": 0,"
          " \"ndfs.pages_used\": 0 },\n"
          " { \"name\": \"DOMAIN-USER\", \"directory_index\": 0, \"user_index\": 6, "
          "\"ndfs.pages_reserved\": 2000,"
          " \"ndfs.pages_used\": 168 },\n"
          " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7, "
          "\"ndfs.pages_reserved\": 500,"
          " \"ndfs.pages_used\": 5 },\n"
          " { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 8, "
          "\"ndfs.pages_reserved\": 200,"
          " \"ndfs.pages_used\": 0 }\n"
          "] }\n",
          f);
    fclose(f);
    /* a host that names the disc but gives no size: stops by name */
    static MonDirectoryHost unsized;
    unsized = *mon_host_files_builtin();
    unsized.dir_entry = disc_dir_entry;
    MonHostServices hs0 = {0};
    hs0.directories = &unsized;
    mon_host_services_set(&hs0);
    check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
              strstr(why, "size") != NULL,
          "no size for the directory: stops by name");
    static MonDirectoryHost sized;
    sized = *mon_host_files_builtin();
    sized.dir_entry = sized_dir_entry;
    MonHostServices hs = {0};
    hs.directories = &sized;
    mon_host_services_set(&hs);
    static const char text[] =
        "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
        "      (MAIN AND DEFAULT DIRECTORY)\r\n"
        "      4986 PAGES UNRESERVED AND 19432 PAGES UNUSED OUT OF 36945 PAGES\r\n"
        "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 19432 PAGES\r\n";
    expect_text(ds, ",TERMINAL", MON_COMMAND_DONE, text, "DST3: ,TERMINAL prints the statistics");
    expect_text(ds, "PACK-ONE,TERMINAL", MON_COMMAND_DONE, text, "DST3: PACK-ONE,... the same");
    /* GIVE-USER-SPACE with no stored unreserved count in USERS.JSON takes the count DIRECTORY-STATISTICS works out
     * (the owner's decision: the disc numbers are emulated per root). Lane 2 as SYSTEM (lane B, nd-lang
     * docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.44): GIVE-USER-SPACE SYS-TEST,100 printed
     * nothing and DIRECTORY-STATISTICS then showed 100 fewer pages unreserved, the unused pages and the largest area
     * unchanged; SYS-TEST,9999999 printed NOT SO MUCH SPACE UNRESERVED IN DIRECTORY. */
    {
        const MonCommandFn gu = mon_command_at_door("GIVE-USER-SPACE", MON_DOOR_70B_ND100);
        char user_was[sizeof mon_session()->user];
        (void)snprintf(user_was, sizeof user_was, "%s", mon_session()->user);
        char users_before[4096];
        FILE* uf = fopen(path, "rb");
        const size_t users_len = uf ? fread(users_before, 1, sizeof users_before, uf) : 0;
        if (uf) fclose(uf);
        (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
        check(gu != NULL, "GIVE-USER-SPACE has a 70B door");
        if (gu)
        {
            expect_text(gu, " RONNY,100", MON_COMMAND_DONE, "", "GIVE-USER-SPACE RONNY,100: given, nothing printed");
            expect_text(ds, ",TERMINAL", MON_COMMAND_DONE,
                        "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
                        "      (MAIN AND DEFAULT DIRECTORY)\r\n"
                        "      4886 PAGES UNRESERVED AND 19432 PAGES UNUSED OUT OF 36945 PAGES\r\n"
                        "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 19432 PAGES\r\n",
                        "after 100 given: 4886 unreserved, the unused pages unchanged");
            expect_text(gu, " RONNY,9999999", MON_COMMAND_DONE,
                        "\r\nNOT SO MUCH SPACE UNRESERVED IN DIRECTORY\r\n", "more than is unreserved: NOT SO MUCH SPACE");
            expect_text(gu, " RONNY,4885", MON_COMMAND_DONE, "\r\nTWO PAGES MUST BE LEFT UNRESERVED\r\n",
                        "one page left: TWO PAGES MUST BE LEFT UNRESERVED");
            expect_text(gu, " RONNY,-100", MON_COMMAND_DONE, "\r\nILLEGAL PARAMETER\r\n", "a negative count: ILLEGAL PARAMETER");
        }
        uf = fopen(path, "wb"); /* RONNY's reserve back, for the checks after this */
        if (uf) {
            fwrite(users_before, 1, users_len, uf);
            fclose(uf);
        }
        (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", user_was);
    }
    /* A name is the start of a directory name (MHR10 on lane 2, MON lane low's boot 151, 2026-12-26: with two floppies
     * entered, "2" and "21" printed both, "210691" and "211093" one each; "QQNONE,TERMINAL", which no directory name
     * starts with, printed CR LF CR LF and gave the @: b151-session.log "QQNONE,TERMINAL" CR LF, then CR LF CR LF, then
     * "@", as "210691,TERMINAL" CR LF, then CR LF CR LF, then its block). That was typed at the @ prompt; through 70B it
     * was not measured, so it stops by name. To an output file, what is written then was not read back. */
    check(run(ds, "OTHER,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "MHR10: a name no directory starts with, through 70B: not measured, stops by name");
    expect_typed("DIRECTORY-STATISTICS QQNONE,TERMINAL", NULL, NULL, MON_COMMAND_DONE, "\r\n\r\n",
                 "boot 151: QQNONE,TERMINAL at @: CR LF CR LF");
    expect_text(ds, "PACK,TERMINAL", MON_COMMAND_DONE, text, "MHR10: the start of the name: that directory's block");
    file("LANE2", "QQD2.TEMP", "OLD TEXT");
    check(run(ds, "OTHER,QQD2:TEMP", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "MHR10: no directory fits, to an output file: what is written not measured, stops by name");
    expect_text(ds, ",QQD1:TEMP", MON_COMMAND_DONE, "\r\nNO SUCH FILE NAME\r\n",
                "DSTA: the output file not there: NO SUCH FILE NAME");
    file("LANE2", "QQD1.TEMP", "OLD TEXT");
    expect_text(ds, ",QQD1:TEMP", MON_COMMAND_DONE, "", "DST3: the file there: nothing printed");
    {
        char host[512];
        unsigned char b[300];
        (void)snprintf(host, sizeof host, "%s/LANE2/QQD1.TEMP", root);
        FILE *fp = fopen(host, "rb");
        const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
        if (fp)
            fclose(fp);
        int same = got == sizeof text - 1u;
        for (size_t i = 0; same && i < got; i++)
            same = (b[i] & 0177) == (unsigned char)text[i] && !(__builtin_parity(b[i] & 0377) & 1);
        check(same, "DST3: the file holds the same text, even parity");
    }
    /* the questions (DSTA, round 29): no parameters asks DIRECTORY NAME: then OUTPUT FILE:; both answered with
     * RETURN: the statistics on the terminal. The answers are added as command_ask adds them. */
    {
        char params[160];
        check(run(ds, "", why, sizeof why) == MON_COMMAND_ASK &&
                  strcmp(why, "DIRECTORY NAME: ") == 0 && out_len == 0,
              "DSTA: no parameters asks DIRECTORY NAME: ");
        check(mon_command_empty_answer_is_parameter_nd100("DIRECTORY-STATISTICS") != 0,
              "DSTA: an empty answer is an answer");
        mon_command_ask_params_nd100("DIRECTORY-STATISTICS", "", params, sizeof params);
        size_t have = strlen(params);
        (void)snprintf(params + have, sizeof params - have, "%s%s", have ? "," : "", "");
        check(run(ds, params, why, sizeof why) == MON_COMMAND_ASK &&
                  strcmp(why, "OUTPUT FILE: ") == 0,
              "DSTA: then OUTPUT FILE: ");
        have = strlen(params);
        (void)snprintf(params + have, sizeof params - have, "%s%s", have ? "," : "", "");
        expect_text(ds, params, MON_COMMAND_DONE, text,
                    "DSTA: two RETURNs: the statistics on the terminal");
    }
    /* Typed at the @ prompt (MON lane high's MHR15, MON lane low's boots 129 and 185, lane 2, SYSTEM, WSL
     * ~/mlow-keep/b185-transcript.txt lines 63-123, b129-transcript.txt lines 69-93, b185-get/MHDS-B.TEMP): the same
     * text as through 70B; no parameters asks DIRECTORY NAME: then OUTPUT FILE:; TERM is the terminal; LINE-PRINTER
     * NO SUCH LOGICAL UNIT; a name of 17 characters TOO LONG PARAMETER (16 printed the block); a name no directory
     * starts with, to a file, leaves CR LF CR LF in it (even parity), nothing on the terminal. */
    expect_typed("DIRECTORY-STATISTICS PACK-ONE,TERMINAL", NULL, NULL, MON_COMMAND_DONE, text,
                 "boot 185: DIRECTORY-STATISTICS PACK-ONE,TERMINAL at @: the block");
    expect_typed("DIRECTORY-STATISTICS", "PACK-ONE", "TERMINAL", MON_COMMAND_DONE, text,
                 "boot 185: at @ with the questions answered PACK-ONE and TERMINAL: the block");
    expect_typed("DIRECTORY-STATISTICS PACK-ONE,TERM", NULL, NULL, MON_COMMAND_DONE, text,
                 "boot 185: TERM as the output: the block on the terminal");
    expect_typed("DIRECTORY-STATISTICS PACK-ONE,LINE-PRINTER", NULL, NULL, MON_COMMAND_DONE,
                 "\r\nNO SUCH LOGICAL UNIT\r\n", "boot 185: LINE-PRINTER: NO SUCH LOGICAL UNIT");
    expect_typed("DIRECTORY-STATISTICS 210691D04-XX-01DX,TERMINAL", NULL, NULL, MON_COMMAND_DONE,
                 "\r\nTOO LONG PARAMETER\r\n", "boot 129: a name of 17 characters: TOO LONG PARAMETER");
    check(run(ds, "210691D04-XX-01DX,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "a name of 17 characters through 70B: not measured there, stops by name");
    file("LANE2", "QQD3.TEMP", "OLD TEXT");
    expect_typed("DIRECTORY-STATISTICS QQNONE,QQD3:TEMP", NULL, NULL, MON_COMMAND_DONE, "",
                 "boot 185: no directory fits, to a file: nothing on the terminal");
    {
        char host[512];
        unsigned char b[64];
        (void)snprintf(host, sizeof host, "%s/LANE2/QQD3.TEMP", root);
        FILE *fp = fopen(host, "rb");
        const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
        if (fp)
            fclose(fp);
        check(got == 4u && b[0] == 0215 && b[1] == 012 && b[2] == 0215 && b[3] == 012,
              "boot 185 MHDS-B: the file holds CR LF CR LF, even parity, nothing else");
    }
    /* Typed at @ with no directory name, to a file (test 130 on sintranx m21 reported the bytes without parity; boot
     * 185 b185-MHDS-A-octal.txt starts 005215 005215: LF and CR with even parity) */
    file("LANE2", "QQD5.TEMP", "OLD TEXT");
    expect_typed("DIRECTORY-STATISTICS ,QQD5:TEMP", NULL, NULL, MON_COMMAND_DONE, "",
                 "boot 185 MHDS-A: no name, to a file: nothing on the terminal");
    {
        char host[512];
        unsigned char b[300];
        (void)snprintf(host, sizeof host, "%s/LANE2/QQD5.TEMP", root);
        FILE *fp = fopen(host, "rb");
        const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
        if (fp)
            fclose(fp);
        int same = got == sizeof text - 1u;
        for (size_t i = 0; same && i < got; i++)
            same = (b[i] & 0177) == (unsigned char)text[i] && !(__builtin_parity(b[i] & 0377) & 1);
        check(same, "boot 185 MHDS-A: typed at @, the file holds the text, even parity");
    }
    /* The edges (the owner's rule 2026-12-21: every count kept to 0 .. what SINTRAN holds). The users above hold
     * 31952 reserved and 17506 used pages. */
    /* Two directories entered (nd-lang UST2.cmds): DIRECTORY-STATISTICS PACK-ONE,TERMINAL printed PACK-ONE's block
     * alone, as with one directory; with no name it printed both, and the floppy's counts are not kept here. */
    {
        static MonDirectoryHost two;
        two = *mon_host_files_builtin();
        two.dir_count = ust_dir_count;
        two.dir_entry = ust_dir_entry;
        MonHostServices hs2 = {0};
        hs2.directories = &two;
        mon_host_services_set(&hs2);
        expect_text(ds, "PACK-ONE,TERMINAL", MON_COMMAND_DONE, text,
                    "UST2: two directories, PACK-ONE,TERMINAL: PACK-ONE's block");
        check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
              "UST2: every directory: the floppy's counts are not kept, stops by name");
        expect_text(ds, "P,TERMINAL", MON_COMMAND_DONE, text, "MHR10: P, two directories: only PACK-ONE starts with it");
        check(run(ds, "2105,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
                  out_len == 0,
              "UST2: the floppy: its counts are not kept, stops by name");
        mon_host_services_set(&hs);
    }
    /* Directories on a disc image with their counts from the host (has_disc_counts; MON lane low's boot 129, lane 2,
     * SYSTEM, WSL ~/mlow-keep/b129-transcript.txt lines 69-93): ",TERMINAL" printed every directory, one block after
     * the other after one CR LF CR LF; the floppy, neither main nor default, with no "(MAIN AND DEFAULT DIRECTORY)"
     * line: "DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210691D04-XX-01D", "1 PAGES UNRESERVED AND 304 PAGES UNUSED OUT OF
     * 616 PAGES", "MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 200 PAGES"; its full name alone printed its block.
     * PACK-ONE here is the folder root, with sintranx's own counts (M174). */
    {
        static MonDirectoryHost two;
        two = *mon_host_files_builtin();
        two.dir_count = ust_dir_count;
        two.dir_entry = counted_dir_entry;
        MonHostServices hs2 = {0};
        hs2.directories = &two;
        mon_host_services_set(&hs2);
        static const char floppy[] = "DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n"
                                     "      1 PAGES UNRESERVED AND 304 PAGES UNUSED OUT OF 616 PAGES\r\n"
                                     "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 200 PAGES\r\n";
        char both[1024];
        (void)snprintf(both, sizeof both, "%s%s", text, floppy);
        expect_text(ds, ",TERMINAL", MON_COMMAND_DONE, both,
                    "boot 129: every directory, the floppy's counts from its image, no MAIN AND DEFAULT line");
        char alone[512];
        (void)snprintf(alone, sizeof alone, "\r\n\r\n%s", floppy);
        expect_text(ds, "210518C03-SW-01D,TERMINAL", MON_COMMAND_DONE, alone,
                    "boot 129: the floppy's full name: its block alone");
        expect_typed("DIRECTORY-STATISTICS 2105,TERMINAL", NULL, NULL, MON_COMMAND_DONE, alone,
                     "boot 151: the start of the floppy's name at @: its block");
        /* The floppy's block to a file through 70B, as the BACKUP-SYSTEM I05 installer gives it (its line
         * DIRECTORY-STATISTICS 210337I05-XX-01D,(SYSTEM)TEMP-FILE-36D:TEMP, sintranx m19): the text the terminal gets,
         * with even parity, nothing on the terminal (the file form as DST3 measured it for PACK-ONE, M174). */
        file("LANE2", "QQD4.TEMP", "OLD TEXT");
        check(run(ds, "210518C03-SW-01D,QQD4:TEMP", why, sizeof why) == MON_COMMAND_DONE && out_len == 0,
              "the floppy's block to a file through 70B: done, nothing on the terminal");
        {
            char host[512];
            unsigned char b[512];
            (void)snprintf(host, sizeof host, "%s/LANE2/QQD4.TEMP", root);
            FILE *fp = fopen(host, "rb");
            const size_t got = fp ? fread(b, 1, sizeof b, fp) : 0;
            if (fp)
                fclose(fp);
            int same = got == strlen(alone);
            for (size_t i = 0; same && i < got; i++)
                same = (b[i] & 0177) == (unsigned char)alone[i] && !(__builtin_parity(b[i] & 0377) & 1);
            check(same, "the file holds the floppy's block, even parity");
        }
        counted_known = false;
        check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
              "a disc directory whose counts the host does not know: stops by name, nothing printed");
        counted_known = true;
        counted_main = true;
        check(run(ds, "2105,TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
              "a disc directory that is main but not default: its heading line not measured, stops by name");
        counted_main = false;
        mon_host_services_set(&hs);
    }
    sized_pages = MON_DIRECTORY_MAX_PAGES;
    expect_text(
        ds, ",TERMINAL", MON_COMMAND_DONE,
        "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
        "      (MAIN AND DEFAULT DIRECTORY)\r\n"
        "      1073709864 PAGES UNRESERVED AND 1073724310 PAGES UNUSED OUT OF 1073741823 PAGES\r\n"
        "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 1073724310 PAGES\r\n",
        "the largest size, 2^30 - 1: ten digits");
    sized_pages = MON_DIRECTORY_MAX_PAGES + 1u;
    check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "a size above the largest: stops by name");
    sized_pages = 20000u; /* less than the 31952 reserved, more than the 17506 used */
    expect_text(ds, ",TERMINAL", MON_COMMAND_DONE,
                "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
                "      (MAIN AND DEFAULT DIRECTORY)\r\n"
                "      0 PAGES UNRESERVED AND 2487 PAGES UNUSED OUT OF 20000 PAGES\r\n"
                "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 2487 PAGES\r\n",
                "quotas larger than the size: UNRESERVED 0, never below");
    sized_pages = 7u; /* only the directory's own pages: both counts 0 */
    expect_text(ds, ",TERMINAL", MON_COMMAND_DONE,
                "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
                "      (MAIN AND DEFAULT DIRECTORY)\r\n"
                "      0 PAGES UNRESERVED AND 0 PAGES UNUSED OUT OF 7 PAGES\r\n"
                "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY 0 PAGES\r\n",
                "used pages larger than the size: UNUSED 0, never below");
    sized_pages = 0u;
    check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
              strstr(why, "size") != NULL,
          "a size of 0 (none set): stops by name");
    sized_pages = 36945u;
    /* a user whose counts are not known: no number is made up */
    f = fopen(path, "w");
    fputs("{ \"users\": [ { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 8 } ] }\n",
          f);
    fclose(f);
    check(run(ds, ",TERMINAL", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0 &&
              strstr(why, "LANE2") != NULL,
          "a user without page counts: stops by name");
    mon_host_services_set(NULL);
    f = fopen(path, "wb");
    if (f)
    {
        (void)fwrite(saved, 1, saved_len, f);
        fclose(f);
    }
}

/* A packed ND date word (mon_nd_date_unpack): year - 1950, month, day, hour, minute, second. */
static uint32_t nd_date(int y, int mo, int d, int h, int mi, int se)
{
    return ((uint32_t)(y - 1950) << 26) | ((uint32_t)mo << 22) | ((uint32_t)d << 17) |
           ((uint32_t)h << 12) | ((uint32_t)mi << 6) | (uint32_t)se;
}

/* One key of LANE2's file host_name, set as a test fixture (the date lane 2 printed, the access word it had). */
static void fs_key(const char *host_name, const char *key, uint32_t v)
{
    char path[512], why[200];
    snprintf(path, sizeof path, "%s/LANE2/%s", root, host_name);
    if (mon_xat_set_u32(path, key, v, why, sizeof why) != 0)
    {
        printf("FAIL %s: %s\n", host_name, why);
        failures++;
    }
}

/* FILE-STATISTICS <file>,<output file>: lane 2, typed as SYSTEM (nd-lang probe FSTAT1/FSTAT2/FSTAT3, docs/
 * measurements/ue-installer-commands-lane2-2026-12-21.md sections 5.12 and 5.14; the line layout from MUE1 case 10,
 * section 1: the FILE line at the left, every other line 11 blanks in, CR LF after each, 404 bytes with nothing
 * before or after). Here as LANE2, with the access word SYSTEM's files had on lane 2 (04F7). */
static void test_file_statistics(void)
{
    printf("== FILE-STATISTICS ==\n");
    const MonCommandFn fs = mon_command_at_door("FILE-STATISTICS", MON_DOOR_70B_ND100);
    check(fs != NULL, "FILE-STATISTICS has a row with a 70B door");
    if (!fs)
        return;
    static MonDirectoryHost disc;
    disc = *mon_host_files_builtin();
    disc.dir_entry = disc_dir_entry;
    MonHostServices hs = {0};
    hs.directories = &disc;
    mon_host_services_set(&hs);
    char why[300], b1[1024], b2[1024], b3[1024], b4[1024], both[3200];
    unsigned di, ui, o1 = 0, o2 = 0, o3 = 0;
    const char *const blank = "           ";
    const uint32_t made = nd_date(1988, 12, 16, 9, 34, 39);
    expect_text(mon_command_create_file, "QQF1:DATA,0", MON_COMMAND_DONE, "",
                "CREATE-FILE QQF1:DATA,0");
    /* QQF2:DATA as CREATE-FILE QQF2:DATA,5 leaves it (LANE2 has no page quota in this root): contiguous, 5 pages */
    expect_text(mon_command_create_file, "QQF2:DATA,0", MON_COMMAND_DONE, "",
                "CREATE-FILE QQF2:DATA,0");
    fs_key("QQF2.DATA", MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_CONTIGUOUS);
    fs_key("QQF2.DATA", MON_XAT_PAGES_IN_FILE_KEY, 5u);
    expect_text(mon_command_create_file, "QQF3:DATA,0", MON_COMMAND_DONE, "",
                "CREATE-FILE QQF3:DATA,0");
    fs_key("QQF1.DATA", MON_XAT_RIGHTS_KEY, 0x04F7u);
    fs_key("QQF2.DATA", MON_XAT_RIGHTS_KEY, 0x04F7u);
    fs_key("QQF3.DATA", MON_XAT_RIGHTS_KEY, 0x04F7u);
    fs_key("QQF1.DATA", MON_XAT_DATE_CREATED_KEY, made);
    fs_key("QQF2.DATA", MON_XAT_DATE_CREATED_KEY, made);
    fs_key("QQF3.DATA", MON_XAT_DATE_CREATED_KEY, made);
    check(mon_config_get_object_index("LANE2", "QQF1:DATA", &di, &ui, &o1) &&
              mon_config_get_object_index("LANE2", "QQF2:DATA", &di, &ui, &o2) &&
              mon_config_get_object_index("LANE2", "QQF3:DATA", &di, &ui, &o3),
          "the three files have object indexes");
    const char *const access = "%sPUBLIC ACCESS : READ\r\n%sFRIEND ACCESS : READ, WRITE, APPEND\r\n"
                               "%sOWN ACCESS : READ, WRITE, APPEND, DIRECTORY\r\n";
    char acc[300];
    snprintf(acc, sizeof acc, access, blank, blank, blank);
    /* case 1: a new file; the second line is the 11 blanks only, CREATED always there */
    snprintf(b1, sizeof b1,
             "FILE %u : (PACK-ONE:LANE2)QQF1:DATA;1\r\n%s\r\n%s%sOPENED 0 TIMES\r\n"
             "%sCREATED 09.34.39  DECEMBER 16, 1988\r\n%s0 PAGES , 0 BYTES IN FILE\r\n",
             o1, blank, acc, blank, blank, blank);
    expect_text(fs, "QQF1:DATA,TERMINAL", MON_COMMAND_DONE, b1, "case 1: a new file");
    /* case 3: CREATE-FILE NAME,5 is contiguous */
    snprintf(
        b2, sizeof b2,
        "FILE %u : (PACK-ONE:LANE2)QQF2:DATA;1\r\n%s(CONTIGUOUS FILE)\r\n%s%sOPENED 0 TIMES\r\n"
        "%sCREATED 09.34.39  DECEMBER 16, 1988\r\n%s5 PAGES , 0 BYTES IN FILE\r\n",
        o2, blank, acc, blank, blank, blank);
    expect_text(fs, "QQF2:DATA,TERMINAL", MON_COMMAND_DONE, b2, "case 3: a contiguous file");
    /* case 6: SET-TEMPORARY-FILE on a new file: the two texts with no space between */
    check(mon_file_set_temporary("QQF3:DATA", why, sizeof why) == 0,
          "SET-TEMPORARY-FILE QQF3:DATA");
    snprintf(b3, sizeof b3,
             "FILE %u : (PACK-ONE:LANE2)QQF3:DATA;1\r\n%s(INDEXED FILE)(TEMPORARY "
             "FILE)\r\n%s%sOPENED 0 TIMES\r\n"
             "%sCREATED 09.34.39  DECEMBER 16, 1988\r\n%s0 PAGES , 0 BYTES IN FILE\r\n",
             o3, blank, acc, blank, blank, blank);
    expect_text(fs, "QQF3:DATA,TERMINAL", MON_COMMAND_DONE, b3, "case 6: a temporary file");
    /* case 5: a name more than one file starts with: the blocks back to back, no question */
    snprintf(both, sizeof both, "%s%s%s", b1, b2, b3);
    expect_text(fs, "QQF,TERMINAL", MON_COMMAND_DONE, both, "case 5: QQF gives each block in turn");
    /* case 2: one open for read makes the new file indexed, OPENED 1 TIME, and an OPENED FOR READ line */
    const int n = mon_file_open("QQF1", "DATA", ACCESS_SEQ_READ);
    check(n >= 0, "QQF1:DATA opened for read");
    if (n >= 0)
        (void)mon_file_close(n);
    fs_key("QQF1.DATA", MON_XAT_LAST_READ_KEY, nd_date(1988, 12, 16, 9, 34, 43));
    snprintf(
        b4, sizeof b4,
        "FILE %u : (PACK-ONE:LANE2)QQF1:DATA;1\r\n%s(INDEXED FILE)\r\n%s%sOPENED 1 TIME\r\n"
        "%sCREATED 09.34.39  DECEMBER 16, 1988\r\n%sOPENED FOR READ 09.34.43  DECEMBER 16, 1988\r\n"
        "%s0 PAGES , 0 BYTES IN FILE\r\n",
        o1, blank, acc, blank, blank, blank, blank);
    expect_text(fs, "QQF1:DATA,TERMINAL", MON_COMMAND_DONE, b4, "case 2: after one open for read");
    check(mon_file_set_temporary("QQF1:DATA", why, sizeof why) == MON_ERR_FILE_TYPE_DEFINED,
          "case 6: SET-TEMPORARY-FILE on the file that was opened: FILE TYPE ALREADY DEFINED");
    /* case 4 and 5.14: a file of another user the caller has no access to prints nothing, no error */
    expect_text(fs, "(RONNY)TEST:SYMB,TERMINAL", MON_COMMAND_DONE, "",
                "5.14: no access: nothing at all");
    expect_text(fs, "NOSUCH:DATA,TERMINAL", MON_COMMAND_DONE, "", "no such file: nothing");
    expect_text(fs, "(NOUSER)X:DATA,TERMINAL", MON_COMMAND_DONE,
                "\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n", "(NOUSER)X:DATA");
    expect_text(fs, "\"HELLO\",TERMINAL", MON_COMMAND_DONE,
                "\r\nILLEGAL CHARACTER IN PARAMETER\r\n", "a name in quotes");
    /* to a file: the same bytes, nothing on the terminal (MUE1 case 11) */
    expect_text(fs, "QQF2:DATA,\"QQFO:DATA\"", MON_COMMAND_DONE, "",
                "to a new file: nothing on the terminal");
    char got[1024];
    content("LANE2", "QQFO.DATA", got, sizeof got);
    check(strcmp(got, b2) == 0, "the output file holds the block");
    /* A file on a mounted disc: sintranx serves its entry's page count as ndfs.disc_pages_in_file (read only) and
     * refuses keys the entry has no place for. ndmonlib takes the pages from there and never writes
     * ndmon.no_page_yet for it. Here a host file stands for it, with the key set by hand. */
    expect_text(mon_command_create_file, "QQD1:DATA,0", MON_COMMAND_DONE, "",
                "CREATE-FILE QQD1:DATA,0");
    fs_key("QQD1.DATA", MON_XAT_RIGHTS_KEY, 0x04F7u);
    fs_key("QQD1.DATA", MON_XAT_DATE_CREATED_KEY, made);
    fs_key("QQD1.DATA", MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_INDEXED);
    fs_key("QQD1.DATA", MON_XAT_DISC_PAGES_KEY, 7u);
    {
        char dpath[512];
        snprintf(dpath, sizeof dpath, "%s/LANE2/QQD1.DATA", root);
        check(mon_xat_set_bool(dpath, MON_XAT_NO_PAGE_YET_KEY, 0, why, sizeof why) == 0,
              "the made-here mark taken off");
        const int dn = mon_file_open("QQD1", "DATA", ACCESS_SEQ_WRITE);
        check(dn >= 0, "QQD1:DATA opened for write");
        if (dn >= 0)
            (void)mon_file_close(dn);
        char xat[600], xtext[2048];
        snprintf(xat, sizeof xat, "%s.xat", dpath);
        FILE *xf = fopen(xat, "rb");
        const size_t xn = xf ? fread(xtext, 1, sizeof xtext - 1, xf) : 0;
        if (xf)
            fclose(xf);
        xtext[xn] = '\0';
        check(strstr(xtext, MON_XAT_NO_PAGE_YET_KEY) == NULL,
              "an open for write of a disc file writes no ndmon.no_page_yet (the disc has no place "
              "for it)");
    }
    run(fs, "QQD1:DATA,TERMINAL", why, sizeof why);
    check(strstr(out, "7 PAGES , 0 BYTES IN FILE") != NULL,
          "a disc file's pages come from ndfs.disc_pages_in_file");
    mon_host_services_set(NULL);
}

/* One 256B FullFileName call of name (ending in an apostrophe) with an empty default type; the error code, or 0. */
static int full_name_error(const char *name, int *halted)
{
    MonContext ctx;
    MonArgs_256B a;
    memset(&ctx, 0, sizeof ctx);
    memset(&a, 0, sizeof a);
    a.AbbrevFileName_len = (uint32_t)strlen(name);
    memcpy(a.AbbrevFileName, name, a.AbbrevFileName_len);
    a.FileType[0] = '\'';
    a.FileType_len = 1;
    const MonResult r = mon_work_256B_FullFileName(&ctx, &a);
    *halted = ctx.halt_requested;
    return r == MON_ERROR ? ctx.error_code : 0;
}

/* 256B on a name that is not there: lane 2 as SYSTEM, nd-lang probe MUE9 (docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md section 5.15), each at P+1: 047B for a user that is not there, 073B for
 * a user with 0 pages reserved (USER-ENVIRONMENT right after CREATE-USER, FLOPPY-USER, with and without a type),
 * 056B for a user with pages (SYSTEM, RONNY). Here RT has 0 pages reserved and LANE2 has pages. */
static void test_full_name_missing(void)
{
    printf("== 256B FullFileName of a name that is not there ==\n");
    int halted = 0;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    check(full_name_error("(RT)UE-A'", &halted) == MON_ERR_NO_SPACE_DEFAULT_DIR && !halted,
          "a user with 0 pages reserved: 073B NO SPACE IN DEFAULT DIRECTORIES");
    check(full_name_error("(RT)UE-A:DATA'", &halted) == MON_ERR_NO_SPACE_DEFAULT_DIR && !halted,
          "the same with a type: 073B");
    check(full_name_error("(NOUSER)UE-A'", &halted) == MON_ERR_NO_SUCH_USER_MAIN && !halted,
          "a user that is not there: 047B");
    check(full_name_error("(LANE2)UE-A'", &halted) == MON_ERR_NO_SUCH_FILE_NAME && !halted,
          "a user with pages: 056B");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "back to LANE2");
}

/* The NOTIS DS install's friend and directory commands through 70B/317B from an ND-100 program (DS-XCOM; texts 24, 25
 * and 36 of nd-lang docs/measurements/notis-lane-calls-2026-12-24/ds-317-texts.txt). Lane 2's answers, run nfr1 (the
 * NOTIS lane, SYSTEM, floppy 210691C02-EN-01D in unit 0, nd-lang 98aedd34e): CREATE-FRIEND SYSTEM as SYSTEM:
 * ATTEMPT TO CREATE YOURSELF AS FRIEND, the list unchanged; SET-FRIEND-ACCESS SYSTEM RWACD: NO SUCH FRIEND;
 * CREATE-FRIEND NOTIS: nothing, the friend added with READ; CREATE-FRIEND ZZNOSUCHU: NO SUCH USER NAME IN MAIN
 * DIRECTORY; SET-FRIEND-ACCESS ZZNOSUCHU RWACD: NO SUCH USER NAME; CLEAR-DEFAULT-DIRECTORY of the entered floppy:
 * nothing, twice; of a name no directory has: DIRECTORY NOT ENTERED. Each refusal CR LF, the text, CR LF. Typed at
 * @; the doors run the typed commands' routines. */
static void test_ds_friend_and_directory_doors(void) {
    printf("== CREATE-FRIEND, SET-FRIEND-ACCESS, CLEAR-DEFAULT-DIRECTORY through 70B (nfr1) ==\n");
    char why[300];
    const MonCommandFn cf = mon_command_at_door("CREATE-FRIEND", MON_DOOR_70B_ND100);
    const MonCommandFn sf = mon_command_at_door("SET-FRIEND-ACCESS", MON_DOOR_70B_ND100);
    const MonCommandFn cd = mon_command_at_door("CLEAR-DEFAULT-DIRECTORY", MON_DOOR_70B_ND100);
    check(cf != NULL && sf != NULL && cd != NULL, "the three have an ND-100 program door");
    if (!cf || !sf || !cd) return;
    (void)mon_config_create_user("NOTIS", why, sizeof why);   /* 051B when it is there */
    char was[64];
    (void)snprintf(was, sizeof was, "%s", mon_session()->user);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM for the friends");
    expect_text(cf, " SYSTEM", MON_COMMAND_DONE, "\r\nATTEMPT TO CREATE YOURSELF AS FRIEND\r\n",
                "nfr1: CREATE-FRIEND SYSTEM as SYSTEM");
    expect_text(sf, " SYSTEM RWACD", MON_COMMAND_DONE, "\r\nNO SUCH FRIEND\r\n",
                "nfr1: SET-FRIEND-ACCESS SYSTEM RWACD, SYSTEM no friend");
    expect_text(cf, " ZZNOSUCHU", MON_COMMAND_DONE, "\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n",
                "nfr1: CREATE-FRIEND of a user that is not there");
    expect_text(sf, " ZZNOSUCHU RWACD", MON_COMMAND_DONE, "\r\nNO SUCH USER NAME\r\n",
                "nfr1: SET-FRIEND-ACCESS of a user that is not there");
    expect_text(cf, " NOTIS", MON_COMMAND_DONE, "", "nfr1: CREATE-FRIEND NOTIS: nothing printed");
    {
        MonFriendSlot slots[MON_FRIEND_SLOTS];
        bool read_only = false;
        if (mon_config_read_friend_slots("SYSTEM", slots, why, sizeof why) == 0)
            for (int i = 0; i < (int)MON_FRIEND_SLOTS; i++)
                if (slots[i].used && strcmp(slots[i].name, "NOTIS") == 0) read_only = slots[i].bits == 1u;
        check(read_only, "nfr1: NOTIS is SYSTEM's friend with READ");
    }
    expect_text(cf, " SYSTEM", MON_COMMAND_DONE, "\r\nATTEMPT TO CREATE YOURSELF AS FRIEND\r\n",
                "nfr1: CREATE-FRIEND SYSTEM the second time: the same");
    check(run(cf, "", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "CREATE-FRIEND from a program with no name (SINTRAN asks; not measured): stops by name");
    check(run(sf, " NOTIS", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "SET-FRIEND-ACCESS from a program with no access (not measured): stops by name");

    static MonDirectoryHost two;
    two = *mon_host_files_builtin();
    two.dir_count = ust_dir_count;
    two.dir_entry = ust_dir_entry;
    MonHostServices hs = {0};
    hs.directories = &two;
    mon_host_services_set(&hs);
    floppy_default = false;
    expect_text(cd, " 210518C03-SW-01D", MON_COMMAND_DONE, "", "nfr1: CLEAR-DEFAULT-DIRECTORY of the entered floppy");
    expect_text(cd, " 210518C03-SW-01D", MON_COMMAND_DONE, "", "nfr1: the same again: nothing");
    expect_text(cd, " ZZNOSUCHDIR", MON_COMMAND_DONE, "\r\nDIRECTORY NOT ENTERED\r\n",
                "nfr1: a name no directory has: DIRECTORY NOT ENTERED");
    floppy_default = true;
    check(run(cd, " 210518C03-SW-01D", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "the floppy a default directory: ndmonlib cannot clear the host's mark, stops by name");
    floppy_default = false;
    check(run(cd, " PACK-ONE", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out_len == 0,
          "the main directory (not measured): stops by name");
    mon_host_services_set(NULL);
    (void)mon_session_set_user(NULL, was[0] ? was : NULL);
}

int main(void) {
    setup();
    test_list_files();
    test_file_numbers();
    test_file_numbers_seventh();
    test_copy_file();
    test_copy_short_names();
    test_program_names();
    test_program_load_counts();
    test_domain_load_counts();
    test_domain_count_failure_is_local();
    test_program_snx();
    test_program_dom();
    test_reentrant_subsystems();
    test_reentrant_enter();
    test_start_registers();
    test_prompt_ambiguous();
    test_ueflg_bit2_refusals();
    test_ueflg_bit2_connect_file_M192();
    test_capitals();
    test_directory_statistics();
    test_ds_friend_and_directory_doors();
    test_user_statistics();
    test_file_statistics();
    test_full_name_missing();
    teardown();
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
