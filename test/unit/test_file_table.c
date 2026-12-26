/*
 * File table tests.
 *
 * Covers the sequential-write (access code 0) session length, which is the
 * emulator's stand-in for SINTRAN's in-core datafield word 21B: such an open
 * resets it, every write raises it, and CLOSE writes it back by truncating the
 * host file. Carved from the SINTRAN L file system segment - SOFT@066123B sets
 * it to -1 for access 0 alone at 066374B, FCL2@070132B stores it into object
 * entry word 62B at 071311B-071314B. Write-up: NDInsight
 * SINTRAN/ND500/nd-500-mon/CARVE-ANSWER-FOUR-OPEN-QUESTIONS-2026-08-17.md, Q4.
 *
 * The point of testing this here is that no vendor program available opens with
 * access code 0 - a traced linker run uses 1, 2 and 3 only - so a guest run
 * cannot exercise it.
 */

#define _XOPEN_SOURCE 700  /* nftw */
#include "unit/test_utils.h"
#include "mon_file_table.h"
#include "mon_errors.h"
#include "mon_config.h"
#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_path.h"
#include "mon_session.h"
#include "mon_command_line.h"
MonResult mon_43B_CloseFile(MonContext* ctx);   /* the ND-500 entry (mon_registry.c) */
#include "mon_terminal_state.h"
#include "mon_terminal_input.h"
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[256];
static char userdir[512];

/* Absolute path of a file inside the temporary SINTRAN user directory. */
static void host_path_of(char* out, size_t out_size, const char* name) {
    snprintf(out, out_size, "%s/%s", userdir, name);
}

static long file_size_of(const char* name) {
    char path[1024];
    struct stat st;
    host_path_of(path, sizeof(path), name);
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

static void write_seed_file(const char* name, size_t bytes) {
    char path[1024];
    host_path_of(path, sizeof(path), name);
    FILE* f = fopen(path, "wb");
    if (!f) {
        printf("FAIL: could not create seed file %s\n", path);
        test_failures++;
        return;
    }
    for (size_t i = 0; i < bytes; i++) fputc('A' + (int)(i % 26), f);
    fclose(f);
}

/* Write `bytes` bytes straight to the host handle the file table opened, the
 * way a write handler does, then tell the table how far the file now reaches. */
static void write_through(int file_number, size_t bytes) {
    OpenFileEntry* entry = mon_file_table_get(file_number);
    if (!entry || !entry->host_file) {
        printf("FAIL: file %d has no host handle\n", file_number);
        test_failures++;
        return;
    }
    for (size_t i = 0; i < bytes; i++) {
        const uint8_t z = 'z';
        (void)mon_file_host_write(entry, &z, 1u);
    }
    entry->current_position += (uint32_t)bytes;
    mon_file_note_write(entry);
}

static void setup(void) {
    snprintf(root, sizeof(root), "/tmp/ndmon-file-table-test-%d", (int)getpid());
    snprintf(userdir, sizeof(userdir), "%s/TESTUSER", root);
    mkdir(root, 0700);
    mkdir(userdir, 0700);
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("TESTUSER");
    mon_file_table_init();
}

static int rm_entry(const char* p, const struct stat* st, int t, struct FTW* w) {
    (void)st; (void)w;
    if (t == FTW_DP) rmdir(p); else unlink(p);
    return 0;
}

/* Removes the test's own folder and all in it, and says so when it is still there (BUGS.md M49:
 * the library makes a SYSTEM folder beside TESTUSER). */
static void teardown(void) {
    struct stat st;
    (void)nftw(root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    check(stat(root, &st) != 0, "the test's own folder is removed");
}

/* Writing FEWER bytes than the file held must leave the file that much shorter
 * - the old tail is not SINTRAN's to keep. */
static void test_seq_write_shortens(void) {
    write_seed_file("SHORTER.DATA", 5000);
    check(file_size_of("SHORTER.DATA") == 5000, "seed file is 5000 bytes");

    int fno = mon_file_open("SHORTER", "DATA", ACCESS_SEQ_WRITE);
    check(fno >= 64, "access-0 open of an existing file succeeds");
    if (fno < 64) return;

    check(file_size_of("SHORTER.DATA") == 5000,
          "open alone does NOT shorten the file (r+b, not wb)");

    write_through(fno, 100);
    check(mon_file_close(fno) == 0, "close succeeds");
    check(file_size_of("SHORTER.DATA") == 100,
          "close truncated the file to the 100 bytes written");
}

/* Opening for sequential write and writing nothing empties the file. This is
 * the case that surprises people, so it is asserted explicitly. */
static void test_seq_write_nothing_empties(void) {
    write_seed_file("NOWRITE.DATA", 4096);
    int fno = mon_file_open("NOWRITE", "DATA", ACCESS_SEQ_WRITE);
    check(fno >= 64, "second access-0 open succeeds");
    if (fno < 64) return;
    check(mon_file_close(fno) == 0, "close after writing nothing succeeds");
    check(file_size_of("NOWRITE.DATA") == 0,
          "a write-open that wrote nothing leaves an empty file");
}

/* Every other access code leaves the stored length alone. */
static void test_read_open_never_truncates(void) {
    write_seed_file("READONLY.DATA", 777);
    int fno = mon_file_open("READONLY", "DATA", ACCESS_SEQ_READ);
    check(fno >= 64, "access-1 open succeeds");
    if (fno < 64) return;
    check(mon_file_close(fno) == 0, "close of a read-open succeeds");
    check(file_size_of("READONLY.DATA") == 777,
          "a read-open leaves the file length untouched");
}

/* A segment-mapped file's bytes arrive through the segment writeback, which
 * never advances current_position - so the session length says nothing about
 * the real length and must not be applied. Getting this wrong would truncate a
 * whole linked domain to zero. */
static void test_segment_mapped_is_left_alone(void) {
    write_seed_file("SEGMAP.DATA", 2048);
    int fno = mon_file_open("SEGMAP", "DATA", ACCESS_SEQ_WRITE);
    check(fno >= 64, "access-0 open of the segment file succeeds");
    if (fno < 64) return;

    OpenFileEntry* entry = mon_file_table_get(fno);
    entry->mapped_as_segment = true;
    entry->mapped_segment_no = 11;

    check(mon_file_close(fno) == 0, "close of a segment-mapped file succeeds");
    check(file_size_of("SEGMAP.DATA") == 2048,
          "a segment-mapped file is NOT truncated by the session length");
}

/* The ESCAPE poll peeks stdin on every run-loop tick. On the stdio console a
 * peek has to READ from the OS, so a byte that is not an escape is parked in an
 * internal one-byte pushback and left "for the program". A program that never
 * reads input then exits with that byte still parked, and a host that reads its
 * next command line straight from stdin starts one byte late - which is how
 * @CPU-STAT followed by USER came to execute SER.
 *
 * mon_console_take_pushback() is what lets the host reclaim it. The test drives
 * the real thing: a pipe on stdin, a real peek through the poll, then the
 * reclaim.
 */
static void test_console_pushback_is_reclaimable(void) {
    int fds[2];
    int saved_stdin;
    int c;

    printf("== the ESCAPE poll's peeked byte can be reclaimed ==\n");

    if (pipe(fds) != 0) { printf("FAIL: pipe() failed\n"); test_failures++; return; }
    if (write(fds[1], "F", 1) != 1) { printf("FAIL: write to pipe failed\n"); test_failures++; return; }

    saved_stdin = dup(STDIN_FILENO);
    dup2(fds[0], STDIN_FILENO);

    mon_install_stdio_console();

    /* 'F' is not an escape, so the poll reports "no break" and leaves the byte -
     * parked in the pushback, invisible to anyone reading stdin directly. */
    check(mon_console_poll_user_break() == 0, "a plain byte is not reported as a user break");

    c = mon_console_take_pushback();
    check(c == 'F', "the peeked byte is handed back, so the host can prepend it to its line");

    check(mon_console_take_pushback() == -1, "a second reclaim returns -1: the byte is handed over once");

    dup2(saved_stdin, STDIN_FILENO);
    close(saved_stdin);
    close(fds[0]);
    close(fds[1]);
}

/*
 * mon_path_owner: the folder a host file lies in is the SINTRAN user that 256B and
 * 327B function 3 report. On Windows the path translation writes '\' between the
 * parts, so there '\' ends a folder name too (nd-lang host_unit_mon failed on Windows
 * when only '/' was looked for: the name came back with the wrong user).
 */
static void test_path_owner(void) {
    char owner[8];

    check(mon_path_owner("/r/GUEST/MONTEST.DATA", owner, sizeof owner) == 5 &&
              strcmp(owner, "GUEST") == 0,
          "the folder of the file is the user");
    check(mon_path_owner("MONTEST.DATA", owner, sizeof owner) == 0 && owner[0] == '\0',
          "no folder part: no user");
    check(mon_path_owner("/r/LONGUSERNAME/X.DATA", owner, sizeof owner) == 7 &&
              strcmp(owner, "LONGUSE") == 0,
          "a long folder name is cut to the buffer");
#ifdef _WIN32
    check(mon_path_owner("D:/a/root\\GUEST\\MONTEST.DATA", owner, sizeof owner) == 5 &&
              strcmp(owner, "GUEST") == 0,
          "on Windows a '\\' ends the folder name too");
#endif
}

/*
 * TERMINAL is the program's own terminal, file number 1, as SINTRAN III VSX/500 L gave it to
 * nd-lang probe G5TM (lane 2): TERMINAL with type SYMB and access 2, access 0, type DATA,
 * (SYSTEM)TERMINAL and TERM all gave 1. A second open before a close gave 130B, a third 131B,
 * and after 43B on 130B the next open gave 130B again (G5T2); 2B and 45B on 130B act on the
 * terminal (G5TN), so the number stands for device 1. 43B -1, then an open, gave 1 again.
 */
static void test_terminal_is_file_1(void) {
    check(mon_file_open("TERMINAL", "SYMB", 2) == 1, "TERMINAL:SYMB access 2 is file 1");
    check(mon_file_open("TERMINAL", "SYMB", 2) == 0130, "TERMINAL again before a close: 130B");
    check(mon_file_open("TERMINAL", "SYMB", 0) == 0131, "a third time: 131B");
    check(mon_file_is_terminal_number(0130) && mon_file_terminal_device(0130) == 1,
          "130B stands for the own terminal, device 1");
    check(!mon_file_is_terminal_number(0132) && mon_file_terminal_device(0132) == 0132,
          "132B is no terminal number");
    check(mon_file_close(0130) == 0, "43B on 130B closes it");
    check(!mon_file_is_terminal_number(0130), "130B is free after the close");
    check(mon_file_open("TERMINAL", "SYMB", 2) == 0130, "the next open gets 130B again");
    mon_file_table_close_all_but_scratch(NULL);
    check(!mon_file_is_terminal_number(0130) && !mon_file_is_terminal_number(0131),
          "43B -1 closes the second TERMINAL numbers");
    check(mon_file_open("TERMINAL", "SYMB", 0) == 1, "after 43B -1: TERMINAL access 0 is 1");
    mon_file_table_close_terminal();
    check(mon_file_open("TERM", "SYMB", 2) == 1, "TERM (no such file) is file 1");
    mon_file_table_close_terminal();
    check(mon_file_open("TERMINAL", "DATA", 2) == 1, "TERMINAL:DATA is file 1");
    mon_file_table_close_terminal();
    check(mon_file_open("(SYSTEM)TERMINAL", "SYMB", 2) == 1, "(SYSTEM)TERMINAL is file 1");
    mon_file_table_close_terminal();
    check(mon_file_open("\"TERMINAL\"", "SYMB", 2) == -102,
          "a quoted TERMINAL (not measured): stop, no file made");
    check(file_size_of("TERMINAL.SYMB") == -1, "no host file TERMINAL.SYMB was made");
    mon_file_table_close_all_for_exit(NULL);
}

/* The end of one session's top program gives back that session's reservations only. */
static void test_reservations_of_two_sessions(void) {
    static MonSession one, two;
    mon_session_init(&one);
    mon_session_init(&two);
    MonSession* before = mon_session_serve(&one);
    check(mon_reserve_device(60u, IO_FLAG_INPUT, false) == 0, "session one reserves 74B input");
    check(mon_reserve_device(61u, IO_FLAG_INPUT, false) == 0, "session one reserves 75B input");
    check(mon_reserve_device(61u, IO_FLAG_OUTPUT, false) == 0, "session one reserves 75B output");
    (void)mon_session_serve(&two);
    check(mon_reserve_device(62u, IO_FLAG_OUTPUT, false) == 0, "session two reserves 76B output");
    check(mon_reserve_device(61u, IO_FLAG_INPUT, false) == -1, "75B input is taken");
    mon_file_table_close_all_for_exit(NULL);
    check(mon_is_device_reserved(62u, IO_FLAG_OUTPUT), "two's program end keeps its own (lane 2, MONLO)");
    check(mon_reserve_device(62u, IO_FLAG_OUTPUT, false) == 0, "two's next program may reserve it again");
    check(mon_release_device(61u, IO_FLAG_INPUT) == -1 && mon_is_device_reserved(61u, IO_FLAG_INPUT),
          "two cannot release what one has");
    check(mon_is_device_reserved(60u, IO_FLAG_INPUT), "one's 74B input is still reserved");
    check(mon_is_device_reserved(61u, IO_FLAG_INPUT), "one's 75B input is still reserved");
    check(mon_is_device_reserved(61u, IO_FLAG_OUTPUT), "one's 75B output is still reserved");
    (void)mon_session_serve(&one);
    check(mon_release_device(61u, IO_FLAG_INPUT) == 0, "session one releases 75B input");
    (void)mon_session_serve(&two);
    check(mon_reserve_device(61u, IO_FLAG_INPUT, false) == 0, "session two gets it");
    (void)mon_session_serve(&one);
    mon_file_table_close_all_for_exit(NULL);
    check(mon_is_device_reserved(60u, IO_FLAG_INPUT) && mon_is_device_reserved(61u, IO_FLAG_OUTPUT),
          "one's program end keeps its own");
    mon_session_logout();
    check(!mon_is_device_reserved(60u, IO_FLAG_INPUT) && !mon_is_device_reserved(61u, IO_FLAG_OUTPUT),
          "one's log-out gives back its own");
    check(mon_is_device_reserved(61u, IO_FLAG_INPUT) && mon_is_device_reserved(62u, IO_FLAG_OUTPUT),
          "two's are still reserved");
    (void)mon_session_serve(&two);
    mon_session_logout();
    check(!mon_is_device_reserved(61u, IO_FLAG_INPUT) && !mon_is_device_reserved(62u, IO_FLAG_OUTPUT),
          "two's log-out gives back its own");
    (void)mon_session_serve(before);
}

static char scratch_path[1024];
static int scratch_first_byte(void) {
    FILE* f = fopen(scratch_path, "rb");
    const int c = f ? fgetc(f) : -2;
    if (f) (void)fclose(f);
    return c;
}

/* Two windows of one user. What one of them held when it closed is free; the other keeps its own. */
static void test_session_end(void) {
    write_seed_file("KEEPIT.DATA", 3u);
    write_seed_file("HELDIT.DATA", 3u);
    static MonSession one, two, idle;
    MonSession* before = mon_session();
    for (int how = 0; how < 3; how++) {   /* 0: a program runs; 1: it waits for input; 2: it faulted */
        mon_session_init(&one);
        mon_session_init(&two);
        strcpy(one.user, before->user);
        strcpy(two.user, before->user);
        (void)mon_session_serve(&two);
        check(mon_reserve_device(62u, IO_FLAG_OUTPUT, false) == 0, "window two reserves 76B output");
        const int keep = mon_file_open("KEEPIT", "DATA", ACCESS_SEQ_WRITE);
        (void)mon_session_serve(&one);
        check(mon_reserve_device(60u, IO_FLAG_INPUT, false) == 0, "window one reserves 74B input");
        mon_program_load(MON_CPU_ND500, "PROG", 0);
        check(mon_open_terminal_scratch_file() >= 0, "window one opens the scratch file");
        OpenFileEntry* sc = NULL;
        for (int i = 0; i < FILE_TABLE_SIZE; i++)
            if (one.open_files[i].is_terminal_scratch) sc = &one.open_files[i];
        check(sc != NULL, "and has it open");
        if (!sc) return;
        (void)snprintf(scratch_path, sizeof scratch_path, "%s", sc->host_path);
        check(mon_file_host_write(sc, (const uint8_t*)"S", 1u) == 1u, "writes it");
        const int held = mon_file_open("HELDIT", "DATA", ACCESS_SEQ_WRITE);
        check(held >= 0 && keep >= 0, "both windows have a file open");
        mon_file_table_push_generation();   /* a program started by another (317B) */
        one.read_wait_on = how == 1;
        (void)mon_session_serve(&two);
        /* The open check looks at the files of the session served only (docs/BUGS.md), so nothing refuses
         * a second window's open here; after the end the first window's entry must be gone. */
        check(mon_reserve_device(60u, IO_FLAG_INPUT, false) == -1, "held: nor reserve 74B");
        mon_session_end(&one);
        mon_session_end(&one);
        check(mon_session() == &two, "the session served is as before");
        check(mon_reserve_device(60u, IO_FLAG_INPUT, false) == 0, "closed: 74B can be reserved");
        check(mon_file_open("HELDIT", "DATA", ACCESS_SEQ_READ) >= 0, "closed: the file can be opened");
        check(!one.open_files[held - FILE_NUMBER_MIN].in_use, "closed: window one's entry is gone");
        check(!one.read_wait_on && one.ended && !one.program.loaded,
              "window one's program is taken as ended");
        check(strcmp(one.user, before->user) == 0 && strcmp(two.user, before->user) == 0, "no log-out");
        const OpenFileEntry* kept = mon_file_table_get(keep);   /* window two is served */
        check(mon_is_device_reserved(62u, IO_FLAG_OUTPUT) && kept && kept->in_use,
              "window two keeps its reservation and its file");
        check(scratch_first_byte() == 0, "the scratch file it wrote is set to 0");
        mon_session_end(&two);
        check(!mon_is_device_reserved(62u, IO_FLAG_OUTPUT), "the other closes");
    }
    /* a session that never ran a program, no console; and one that did not write the scratch file */
    FILE* f = fopen(scratch_path, "r+b");
    if (f) { (void)fputc('T', f); (void)fclose(f); }
    mon_session_init(&idle);
    (void)mon_session_serve(&idle);
    check(mon_open_terminal_scratch_file() >= 0, "the idle session opens the scratch file");
    (void)mon_session_serve(before);
    mon_session_end(&idle);
    check(scratch_first_byte() == 'T', "a session that did not write the scratch file leaves it");
    mon_session_init(&idle);
    mon_session_end(&idle);
    check(idle.ended, "a session that has done nothing ends");
}

/*
 * mon_feed_typed_line: a program reading device 0 after its command line is used up gets the
 * next line typed at the terminal (moved from nd500x nd500_run.c feed_command_line, behaviour
 * unchanged; sintranx BUGS S38). Each step takes what has come and never waits.
 */
static void test_feed_typed_line(void) {
    MonTypedLine l;

    printf("== a typed line refills the command buffer ==\n");
    mon_clear_console_queue();
    mon_queue_console_input("AB\r");
    memset(&l, 0, sizeof l);
    check(mon_feed_typed_line(&l, 1) == MON_FEED_LINE, "a whole line is fed");
    check(strcmp(mon_get_command_buffer(), "AB") == 0, "the line is the command buffer, no CR");
    check(strcmp(mon_get_console_output(), "AB\r\n") == 0, "the line is echoed with CR LF");

    mon_clear_console_queue();
    mon_queue_console_input("X");
    memset(&l, 0, sizeof l);
    check(mon_feed_typed_line(&l, 1) == MON_FEED_MORE, "a line without RETURN wants more");
    mon_queue_console_input("Y\r");
    check(mon_feed_typed_line(&l, 1) == MON_FEED_LINE, "the rest of it ends the line");
    check(strcmp(mon_get_command_buffer(), "XY") == 0, "both parts are in the line");

    mon_clear_console_queue();
    memset(&l, 0, sizeof l);
    check(mon_feed_typed_line(&l, 0) == MON_FEED_ENDED, "no input can come: ended");

    /* A console whose bytes carry the even-parity bit (ConsoleIO.even_parity, sintranx's
     * terminals): RETURN comes as 215B and still ends the line; the line holds the bytes
     * without bit 7 (1B INBT puts the parity bit back on each byte it reads from it). */
    mon_clear_console_queue();
    mon_queue_console_input("\xc1" "B\x8d");
    mon_session()->console->even_parity = true;
    memset(&l, 0, sizeof l);
    check(mon_feed_typed_line(&l, 1) == MON_FEED_LINE, "parity: 215B ends the line");
    check(strcmp(mon_get_command_buffer(), "AB") == 0, "parity: the line without bit 7");
    check(strcmp(mon_get_console_output(), "AB\r\n") == 0, "parity: echoed without bit 7");
    mon_session()->console->even_parity = false;

    mon_clear_console_queue();
    mon_queue_console_input("\x1b");
    memset(&l, 0, sizeof l);
    mon_terminal_state_init();
    mon_program_load(MON_CPU_ND500, "F", 0);
    mon_program_load(MON_CPU_ND500, "F", 0);   /* the one before ended in a way not measured */
    check(mon_feed_typed_line(&l, 1) == MON_FEED_ESCAPE, "ESCAPE breaks the program");
    /* The user break is noted as in 1B, 310B, 503B and the poll while computing, so the next
     * program's 321B function 7 reads 0 5 (MONTA table); before, an ND-500 program reading
     * device 0 left with ESCAPE left nothing, and function 7 stopped by name. */
    {
        uint16_t w[3] = {7, 7, 7};
        check(mon_last_error_take(w) == 2u && w[0] == 0u && w[1] == 5u,
              "ESCAPE on device 0: the next 321B function 7 reads 0 5");
    }
    mon_terminal_state_init();
    mon_clear_console_queue();
}

/* A name whose user is not in the root's user list: 047B NO SUCH USER NAME IN MAIN DIRECTORY, not
 * 056B. Lane 2 (nd-lang tools/image/nd100-probes/MONUN.MAC, docs/measurements/
 * reentrant-subsystem-start-2026-12-09.md section 9): (NOTIS)BG-148-EN-C:NDPF and (NOSUCH)X:DATA
 * gave 047B with access code 3, (NOSUCH)X:DATA also with 0, 1 and 2; (SYSTEM)NOSUCHFILE:DATA,
 * a user that is there, gave 056B. BG-UI0-EN-C04 prints SINTRAN's text for the answer. */
static void test_unknown_user_is_047(void) {
    char path[600];
    FILE* f;
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    f = fopen(path, "w");
    if (!f) {
        printf("FAIL: could not write %s\n", path);
        test_failures++;
        return;
    }
    fputs("{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0},"
          " {\"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 1}]}", f);
    fclose(f);
    check(mon_file_open_ex("(NOTIS)BG-148-EN-C", "NDPF", 3, 0) == MON_OPEN_NO_SUCH_USER,
          "(NOTIS)BG-148-EN-C:NDPF, access 3: no such user (047B)");
    for (uint8_t code = 0; code <= 3; code++)
        check(mon_file_open_ex("(NOSUCH)X", "DATA", code, 0) == MON_OPEN_NO_SUCH_USER,
              "(NOSUCH)X:DATA, access 0 to 3: no such user (047B)");
    check(mon_file_open_ex("(TESTUSER)NOSUCHFILE", "DATA", 3, 0) == -46,
          "a user that is there, a file that is not: 056B as before");
    unlink(path);
}

/* A shortened user name in a file name: (SYS)COBOL-100-H00:PROG, access 1, from a TESTUSER program
 * opens SYSTEM's file. Lane 2: COBOL-100-H00 makes this 50B after COMPILE and gets the skip return with
 * file number 104B (nd-lang lane B trace cobol2-guest-mon-trace.txt line 10893, application lane
 * 2026-12-22); sintranx answered 056B. SYSTEM is the only user of the list that SYS fits. */
static void test_shortened_user_opens(void) {
    char path[600];
    FILE* f;
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    f = fopen(path, "w");
    if (!f) {
        printf("FAIL: could not write %s\n", path);
        test_failures++;
        return;
    }
    fputs("{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0},"
          " {\"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 1}]}", f);
    fclose(f);
    char sysdir[600], prog[700];
    snprintf(sysdir, sizeof sysdir, "%s/SYSTEM", root);
    mkdir(sysdir, 0700);
    snprintf(prog, sizeof prog, "%s/COBOL-100-H00.PROG", sysdir);
    f = fopen(prog, "wb");
    if (!f) {
        printf("FAIL: could not write %s\n", prog);
        test_failures++;
        unlink(path);
        return;
    }
    fputs("PROGRAM", f);
    fclose(f);
    const int fno = mon_file_open_ex("(SYS)COBOL-100-H00", "PROG", 1, 0);
    check(fno >= 0, "(SYS)COBOL-100-H00:PROG, access 1: SYS is SYSTEM, the file opens");
    if (fno >= 0) mon_file_close(fno);
    unlink(prog);
    unlink(path);
}

/* The shortened-user rule against lane B's lane-2 table (nd-lang docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md section 5.43, COPY-FILE as SYSTEM, the user each name reached read
 * back from the file's text). Users SYSTEM, SYS-TEST, AB-CD-EF: (SYS) and (S) AMBIGUOUS USER NAME (045B);
 * (AB-CD), (A-C-E), (AB), (A-C) are AB-CD-EF. With a user named SYS as well: (SYS) is SYS, an exact name wins;
 * (S) is still 045B. */
static void write_users(const char* path, const char* json) {
    FILE* f = fopen(path, "w");
    if (!f) {
        printf("FAIL: could not write %s\n", path);
        test_failures++;
        return;
    }
    fputs(json, f);
    fclose(f);
}

static int match_short(const char* text, char* who, size_t size) {
    char why[200];
    return mon_user_match_shortened(text, strlen(text), who, size, why, sizeof why);
}

static void test_shortened_user_rule(void) {
    char path[600], who[64];
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    write_users(path, "{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0},"
                      " {\"name\": \"SYS-TEST\", \"directory_index\": 0, \"user_index\": 1},"
                      " {\"name\": \"AB-CD-EF\", \"directory_index\": 0, \"user_index\": 2}]}");
    check(match_short("SYS", who, sizeof who) == 045, "SYS with SYSTEM and SYS-TEST: 045B");
    check(match_short("S", who, sizeof who) == 045, "S: 045B");
    const char* abc[] = {"AB-CD", "A-C-E", "AB", "A-C"};
    for (size_t i = 0; i < 4u; i++)
        check(match_short(abc[i], who, sizeof who) == 0 && strcmp(who, "AB-CD-EF") == 0, abc[i]);
    write_users(path, "{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0},"
                      " {\"name\": \"SYS-TEST\", \"directory_index\": 0, \"user_index\": 1},"
                      " {\"name\": \"AB-CD-EF\", \"directory_index\": 0, \"user_index\": 2},"
                      " {\"name\": \"SYS\", \"directory_index\": 0, \"user_index\": 3}]}");
    check(match_short("SYS", who, sizeof who) == 0 && strcmp(who, "SYS") == 0, "with a user SYS: SYS is SYS");
    check(match_short("S", who, sizeof who) == 045, "with a user SYS: S still 045B");
    for (size_t i = 0; i < 4u; i++)
        check(match_short(abc[i], who, sizeof who) == 0 && strcmp(who, "AB-CD-EF") == 0, abc[i]);
    unlink(path);
}

/* Bytes typed while a program computes (the driver has no echo control): nd-lang
 * docs/measurements/type-ahead-2026-12-09.md, lane 2 terminal 1 (BUGS.md P43). */
static void test_type_ahead(void) {
    uint8_t seen[MON_TERM_INPUT_MAX];

    printf("== type-ahead: ESCAPE behind typed bytes, and the 72-byte buffer ==\n");

    /* case f: WHO-IS-ON RETURN, then ESCAPE, typed during the program's wait. On lane 2 the
     * program broke (USER BREAK) and WHO-IS-ON was never echoed or run. */
    mon_terminal_state_init();
    mon_clear_console_queue();
    mon_driver_echo_set(mon_session(), false);
    mon_queue_console_input("WHO-IS-ON\r\x1b");
    check(mon_console_poll_user_break() == 1, "ESCAPE behind typed-ahead bytes breaks at once");
    check(mon_tin_count() == 0, "the bytes typed before the ESCAPE are thrown away");
    {
        size_t waiting = 99;
        check(mon_console_count_input(&waiting, NULL) == 1 && waiting == 0, "no byte waits after the break");
    }
    check(mon_console_take_pushback() == -1, "nothing is left for the next @");
    check(strcmp(mon_get_console_output(), "") == 0, "the thrown-away line was never echoed");

    /* case e: 100 bytes typed ahead, then RETURN: 72 kept, the rest and the RETURN thrown away,
     * with no BEL. */
    mon_terminal_state_init();
    mon_clear_console_queue();
    mon_driver_echo_set(mon_session(), false);
    {
        char line[102];
        memset(line, 'Z', 100);
        line[100] = '\r';
        line[101] = '\0';
        mon_queue_console_input(line);
    }
    check(mon_console_poll_user_break() == 0, "no break in plain bytes");
    check(mon_tin_count() == 72u, "the buffer keeps 72 bytes");
    check(mon_tin_peek(seen, NULL, sizeof seen) == 72u && seen[71] == 'Z', "72 Z, the RETURN not kept");
    check(strchr(mon_get_console_output(), 7) == NULL, "no BEL for the bytes thrown away");
    check(mon_console_poll_user_break() == 0 && mon_tin_count() == 72u,
          "the thrown-away bytes are gone from the console");

    /* case e: 40 X RETURN 40 Y RETURN: the X line whole, then 31 Y, no RETURN (40 + 1 + 31 = 72). */
    mon_terminal_state_init();
    mon_clear_console_queue();
    mon_driver_echo_set(mon_session(), false);
    mon_queue_console_input("XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX\r"
                            "YYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYY\r");
    (void)mon_console_poll_user_break();
    check(mon_tin_peek(seen, NULL, sizeof seen) == 72u && seen[40] == '\r' && seen[41] == 'Y' && seen[71] == 'Y',
          "40 X, RETURN, 31 Y: 72 bytes");

    /* A line longer than the 72-byte buffer typed while a read takes it: the read takes every
     * byte as it comes in, none is thrown away. Lane 2, nd-lang tools/image/lane2-commands
     * BAS72.cmds (MON lane low, 2026-12-22): BASIC JANUARY 85 waiting for a line took and LISTed
     * "1 REM " + 66 X (72 characters) and "2 REM " + 80 Y + Z (87); on sintranx the 72nd byte
     * filled the buffer and the rest, RETURN with it, was lost, and BASIC waited for ever. */
    mon_terminal_state_init();
    mon_clear_console_queue();
    {
        char line[90];
        memcpy(line, "2 REM ", 6);
        memset(line + 6, 'Y', 80);
        line[86] = 'Z';
        line[87] = '\r';
        line[88] = '\0';
        mon_queue_console_input(line);
        size_t taken = 0;
        bool whole = true;
        for (size_t i = 0; i < 88u; i++) {
            uint8_t b = 0;
            bool brk = false;
            if (!mon_tin_available() || mon_tin_take(false, &b, &brk) != MON_TIN_BYTE) break;
            if (b != (uint8_t)line[i]) whole = false;
            taken++;
        }
        check(taken == 88u && whole, "a read takes all 87 characters and the RETURN of a typed line");
    }
    mon_terminal_state_init();
    mon_clear_console_queue();
}

/* MON 7B ReadBlock reads in whole 2048-byte pages, as SINTRAN III keeps a file: nd-lang probe
 * FLB on lane 2 (docs/measurements/file-last-page-lane2-2026-12-14.md), a file of 8483 bytes
 * (5 pages, bytes 0-10239), block size 512: blocks 16-19 (8192-10239) gave the skip return,
 * block 20 gave 022B No such page. The bytes after the byte count are what the disc page holds
 * (lane 2: leftover bytes on a page SINTRAN gave the file; 0 on a page of a file put on the pack);
 * the host file holds only the file's bytes, so here they are 0. MAC-1628C reads its source this
 * way (nd-lang test-system-layout-2026-12-13.md, round 10 (1)). */
static void test_read_block_last_page(void) {
    write_seed_file("LASTPAGE.DATA", 8483);
    int fno = mon_file_open("LASTPAGE", "DATA", ACCESS_RAND_RDWR);
    check(fno >= 64, "random open of the 8483-byte file");
    if (fno < 64) return;
    OpenFileEntry* e = mon_file_table_get(fno);
    uint8_t buf[512];
    memset(buf, 0x55, sizeof buf);
    check(mon_file_read_block(e, 16u, buf, 512u) == 0, "block 16 (bytes 8192-8703) is read");
    check(buf[290] == (uint8_t)('A' + (8482 % 26)) && buf[291] == 0 && buf[511] == 0,
          "block 16: the file's last byte at 290, then 0");
    for (uint32_t b = 17u; b <= 19u; b++) {
        memset(buf, 0x55, sizeof buf);
        const int rc = mon_file_read_block(e, b, buf, 512u);
        check(rc == 0 && buf[0] == 0 && buf[511] == 0, "blocks 17-19, inside the last page: zeros");
    }
    check(mon_file_read_block(e, 20u, buf, 512u) == MON_ERR_NO_SUCH_PAGE,
          "block 20, the first past the last page: 022B No such page");
    uint32_t size = 0;
    check(mon_file_size(e, &size) == 0 && size == 8483u, "reading the last page does not grow the file");
    check(mon_file_close(fno) == 0, "close");
    check(file_size_of("LASTPAGE.DATA") == 8483, "the host file is still 8483 bytes");
}

/* A program that ends with ERROR 24 has its files closed, the scratch file not, as at any other end: lane 2,
 * DMAC-1915E as SYSTEM ended with "ERROR 24 AT 126311; ILLEGAL INSTRUCTION" after it opened APPM2:BRF for
 * write, and BRF-LINKER's LOAD APPM2 then read the file (nd-lang application lane run dm1); sintranx kept it
 * open and the LOAD got FILE ALREADY OPENED FOR WRITE BY YOU. */
static void test_error24_closes_files(void) {
    char text[120];
    write_seed_file("E24OPEN.DATA", 10);
    int fno = mon_file_open("E24OPEN", "DATA", ACCESS_SEQ_WRITE);
    check(fno >= 64 && mon_file_table_get(fno) != NULL && mon_file_table_get(fno)->in_use, "the program's file is open before the error");
    check(mon_nd100_error24(MON_ND100_ERROR24_ILLEGAL, 0126311u, text, sizeof text) == 0, "ERROR 24 line made");
    check(!mon_file_table_get(fno)->in_use, "after ERROR 24 the program's file is closed");
    /* A file connected as a segment is named (BUGS M189): it is closed with no write-back at ERROR 24. */
    char names[256];
    int sno = mon_file_open("E24OPEN", "DATA", ACCESS_SEQ_WRITE);
    check(sno >= 64 && mon_file_table_segment_files_open(names, sizeof names) == 0, "no file connected as a segment yet");
    mon_file_table_get(sno)->mapped_as_segment = true;
    check(mon_file_table_segment_files_open(names, sizeof names) == 1 && strstr(names, "E24OPEN") != NULL,
          "the file connected as a segment is named by its path");
    check(mon_nd100_error24(MON_ND100_ERROR24_ILLEGAL, 0126311u, text, sizeof text) == 0 &&
              !mon_file_table_get(sno)->in_use,
          "ERROR 24 closes it too");
}

/* 252B BackupClose with T a number that is no open file, -1 and -2: nd-lang probe M252F on lane 2 (MON lane low's boot
 * 139, 2026-12-25, as SYSTEM; new-planc tools/image/nd100-probes/M252F.MAC), each checked after with 62B (132B when not
 * open). 377B: the skip, nothing closed. -1: the skip, 101B and 102B closed, 100B (the scratch file) still open. -2: the
 * skip, all closed. As 43B for the same numbers. */
static void test_252B_numbers_as_43B(void) {
    MonContext ctx;
    MonArgs_252B a;
    write_seed_file("Q252A.DATA", 10);
    write_seed_file("Q252B.DATA", 10);
    int fa = mon_file_open("Q252A", "DATA", ACCESS_SEQ_READ);
    int fb = mon_file_open("Q252B", "DATA", ACCESS_SEQ_READ);
    check(fa >= 64 && fb >= 64, "M252F: two files open");
    memset(&ctx, 0, sizeof ctx);
    memset(&a, 0, sizeof a);
    a.FileNumber = 0377u;
    check(mon_work_252B_BackupClose(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested &&
              mon_file_table_get(fa)->in_use && mon_file_table_get(fb)->in_use,
          "M252F 20: 252B T 377B (no open file): success, nothing closed");
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = 0177777u;   /* T -1 as the ND-100 fetch gives it */
    check(mon_work_252B_BackupClose(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested &&
              !mon_file_table_get(fa)->in_use && !mon_file_table_get(fb)->in_use,
          "M252F 30: 252B T -1: success, the files closed");
    fa = mon_file_open("Q252A", "DATA", ACCESS_SEQ_READ);
    check(fa >= 64, "M252F 40: a file open again");
    memset(&ctx, 0, sizeof ctx);
    a.FileNumber = 0177776u;   /* T -2 */
    check(mon_work_252B_BackupClose(&ctx, &a) == MON_SUCCESS && !ctx.halt_requested && !mon_file_table_get(fa)->in_use,
          "M252F 50: 252B T -2: success, the file closed");
    if (ctx.halt_requested) printf("252B stopped: %s\n", ctx.halt_reason);
}

/* ---- The two file-number spaces of an ND-500 open (docs/FILE-NUMBER-SPACES.md) ----
 * SINTRAN III L07: the ND-500 50B opens the file through the ND-100 MON 50, which takes the lowest free ND-100 slot
 * m (FOPEN 067432, OPTAB from 100B); the ND-500 program gets the number it asked for, n, when n is not 0 (S3SM5
 * 103047-103050), else m (103051-103054, 103104-103105). Read in the carve, NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/50B-OpenFile/FILE-NUMBER.md. */

/* The COBOL-85 K01 linker on m24 (WSL ~/app-keep/sys-c85-m24, ND-500-MONITOR-20261227-000203-T36-1.LOG, calls
 * #126-#135): it makes DESCRIPTION-FILE:DESC as 101B, closes it, opens it again asking for 117B, then gives
 * SET-PERMANENT-OPEN 101B through 70B, an ND-100 command, which must find that file under the ND-100 101B. */
static void test_nd500_two_numbers_m24(void) {
    write_seed_file("N5A.DATA", 10);
    write_seed_file("N5D.DESC", 10);
    const int a = mon_file_open_nd500("N5A", "DATA", ACCESS_SEQ_READ, 0);
    const int d = mon_file_open_nd500("N5D", "DESC", ACCESS_SEQ_READ, 0);
    check(a == 0100 && d == 0101, "N5 10: two ND-500 opens with 0 get 100B and 101B, as the ND-100 numbers");
    (void)mon_file_close(d);
    const int d2 = mon_file_open_nd500("N5D", "DESC", ACCESS_SEQ_READ, 0117);
    check(d2 == 0117, "N5 20: the open again asking for 117B gives the program 117B");
    check(mon_file_number_nd500(0117) == 0101, "N5 30: the program's 117B is the ND-100 slot 101B, the lowest free");
    check(mon_file_table_get(0101) != NULL && mon_file_table_get(0101)->in_use, "N5 40: slot 101B is open");
    check(mon_file_table_get(0117) == NULL || !mon_file_table_get(0117)->in_use, "N5 50: slot 117B is no file");
    MonCommandFn spo = mon_command_at_door("SET-PERMANENT-OPEN", MON_DOOR_70B_ND500);
    char why[200];
    why[0] = '\0';
    check(spo != NULL && spo("101B", why, sizeof why) == MON_COMMAND_DONE && mon_file_table_get(0101)->permanent,
          "N5 60: 70B SET-PERMANENT-OPEN 101B from the ND-500 program marks that file (ND-100 numbers)");
    if (why[0]) printf("N5 60: %s\n", why);
    (void)mon_file_close(0101);
    (void)mon_file_close(0100);
}

/* The two spaces overlap: an ND-100 file in slot 117B, and an ND-500 file the program asked to call 117B. Each side's
 * 117B must be its own file. SINTRAN's check for a number in use (FCONV 101110, S3SM5 102622-102740) looks in the
 * ND-500 table only. */
static void test_nd500_numbers_overlap(void) {
    write_seed_file("N5A.DATA", 10);
    write_seed_file("N5D.DESC", 10);
    const int f = mon_file_open_ex("N5A", "DATA", ACCESS_SEQ_READ, 0117);
    check(f == 0117, "N5O 10: an ND-100 open in slot 117B");
    const int g = mon_file_open_nd500("N5D", "DESC", ACCESS_SEQ_READ, 0117);
    check(g == 0117, "N5O 20: an ND-500 open asking for 117B gets it (the ND-500 table has no 117B)");
    check(mon_file_number_nd500(0117) == 0100, "N5O 30: the ND-500 117B is slot 100B, not the ND-100 file in 117B");
    check(mon_file_number_nd500(0100) == MON_FILE_NUMBER_NONE,
          "N5O 40: the ND-500 side has no 100B (slot 100B is the file it calls 117B)");
    check(mon_file_open_nd500("N5D", "DESC", ACCESS_SEQ_READ, 0117) == -54,
          "N5O 50: a second ND-500 open asking for 117B: in use");
    (void)mon_file_close(0117);
    (void)mon_file_close(0100);
}

/* 43B from the ND-500 program on its 117B, with an ND-100 file in slot 117B: the number is turned into the slot once
 * at the ND-500 entry, and the close then works on that slot. It closes the ND-500 file (slot 100B) and leaves the
 * ND-100 file in 117B open; turning the slot number again would read 100B as the program's own number. */
static uint32_t s_n43_word;
static uint32_t n43_read_word(void* cpu, uint32_t addr) {
    (void)cpu; (void)addr;
    return s_n43_word;
}
static void test_nd500_43B_close_after_convert(void) {
    write_seed_file("N5A.DATA", 10);
    write_seed_file("N5D.DESC", 10);
    const int f = mon_file_open_ex("N5A", "DATA", ACCESS_SEQ_READ, 0117);
    const int g = mon_file_open_nd500("N5D", "DESC", ACCESS_SEQ_READ, 0117);
    check(f == 0117 && g == 0117, "N543 10: ND-100 slot 117B, and an ND-500 117B in slot 100B");
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 043u;
    ctx.arg_count = 1u;
    ctx.read_word = n43_read_word;
    s_n43_word = 0117u;
    const MonResult r = mon_43B_CloseFile(&ctx);
    check(r == MON_SUCCESS && !mon_file_table_get(0100)->in_use && mon_file_table_get(0117)->in_use,
          "N543 20: 43B 117B from the ND-500 program closes slot 100B and leaves slot 117B open");
    if (ctx.halt_requested) printf("43B stopped: %s\n", ctx.halt_reason);
    (void)mon_file_close(0117);
    (void)mon_file_close(0100);
}

int main(void) {
    printf("File table tests\n");
    setup();

    test_path_owner();
    test_terminal_is_file_1();

    test_seq_write_shortens();
    test_seq_write_nothing_empties();
    test_read_open_never_truncates();
    test_segment_mapped_is_left_alone();
    test_console_pushback_is_reclaimable();
    test_reservations_of_two_sessions();
    test_session_end();
    test_feed_typed_line();
    test_type_ahead();
    test_unknown_user_is_047();
    test_shortened_user_opens();
    test_shortened_user_rule();
    test_read_block_last_page();
    test_error24_closes_files();
    test_252B_numbers_as_43B();
    test_nd500_two_numbers_m24();
    test_nd500_numbers_overlap();
    test_nd500_43B_close_after_convert();

    teardown();

    printf("%s\n", test_failures == 0 ? "All file table tests passed" : "FAILURES PRESENT");
    return test_failures == 0 ? 0 : 1;
}
