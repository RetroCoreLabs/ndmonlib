/*
 * test_file_info.c - mon_file_info (include/ndmon/mon_file_table.h) and the dates and open count
 * the file layer keeps, against what FILE-STATISTICS printed under SINTRAN III VSX/500 L on lane 2,
 * logged in as LANE2 (nd-lang docs/measurements/sintran-commands-2026-12-02.md section 5, runs r1,
 * r2 and r3; the names of the files are those of the runs).
 */

#define _XOPEN_SOURCE 700
#include "ndmon/mon.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_command.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_xat.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;
static char root[256];
static char why[1300];
static MonFileInfo fi;

static void check(int ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static void put(void* c, int ch) { (void)c; (void)ch; }
static ConsoleIO console = { NULL, put, NULL, NULL, NULL, NULL, NULL };

static void host(const char* user, const char* name, char* path, size_t n) {
    snprintf(path, n, "%s/%s/%s", root, user, name);
}

static void file(const char* user, const char* name, size_t bytes) {
    char path[512];
    FILE* f;
    host(user, name, path, sizeof path);
    f = fopen(path, "wb");
    if (!f) { printf("FAIL cannot make %s\n", path); failures++; return; }
    while (bytes--) fputc('A', f);
    fclose(f);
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
    static const char* const users[] = {"SYSTEM", "RONNY", "LANE2"};
    char path[512];
    FILE* f;
    size_t i;
    snprintf(root, sizeof root, "/tmp/ndmon-file-info-%d", (int)getpid());
    mkdir(root, 0700);
    atexit(teardown);
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    f = fopen(path, "w");
    if (!f) { printf("FAIL cannot make %s\n", path); exit(1); }
    fputs("{ \"users\": [\n"
          " { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
          " { \"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 7 },\n"
          " { \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 9,\n"
          "   \"ndfs.pages_reserved\": 6000, \"ndfs.pages_used\": 0 }\n"
          "] }\n", f);
    fclose(f);
    for (i = 0; i < 3; i++) { snprintf(path, sizeof path, "%s/%s", root, users[i]); mkdir(path, 0700); }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("LANE2");
    mon_init();
    mon_file_table_init();
    mon_file_table_set_console(&console);
}

static int info(const char* user, const char* name_type) {
    why[0] = '\0';
    return mon_file_info(user, name_type, &fi, why, sizeof why);
}

/* The clock pinned to 1988-12-16 at the given time (UTC) */
#define DAY 598233600L /* 1988-12-16 00:00:00 UTC */
static void at(int h, int m, int s) {
    mon_clock_set_deterministic((time_t)(DAY + h * 3600L + m * 60L + s));
}

static int is_time(const MonFileFact* f, int h, int m, int s) {
    MonNdDate d;
    if (f->state != MON_FACT_KNOWN) return 0;
    mon_nd_date_unpack(f->value, &d);
    return d.year == 1988 && d.month == 12 && d.day == 16 && d.hour == h && d.minute == m && d.second == s;
}

static int known(const MonFileFact* f, uint32_t v) {
    return f->state == MON_FACT_KNOWN && f->value == v && !f->why;
}

static int unknown(const MonFileFact* f) { return f->state == MON_FACT_UNKNOWN && f->why && f->why[0]; }

static void create(const char* params) {
    check(mon_command_create_file(params, why, sizeof why) == MON_COMMAND_DONE, params);
}

static void test_new_files(void) {
    printf("== CREATE-FILE (r1) ==\n");
    at(9, 35, 24);
    create(" NEW0:DATA,0");
    check(info("LANE2", "NEW0:DATA") == 0 && is_time(&fi.created, 9, 35, 24), "NEW0 CREATED 09.35.24");
    check(known(&fi.times_opened, 0) && fi.last_read.state == MON_FACT_NEVER &&
              fi.last_written.state == MON_FACT_NEVER, "NEW0 OPENED 0 TIMES, no other date");
    check(known(&fi.bytes, 0) && fi.version == 1u, "NEW0 0 BYTES, ;1");
    at(9, 35, 26);
    create(" CONT:DATA,10");
    check(info("LANE2", "CONT:DATA") == 0 && is_time(&fi.created, 9, 35, 26) && known(&fi.pages, 10) &&
              known(&fi.bytes, 0), "CONT 10 PAGES , 0 BYTES");
    check(fi.object_index == 1u, "CONT is the second file asked for: object index 1");
}

static void one_open(const char* name, const char* name_type, int code, int reads, int writes) {
    char params[64], what[96];
    int no;
    at(10, 0, 0);
    snprintf(params, sizeof params, " %s,0", name_type);
    create(params);
    at(10, 0, 30);
    no = mon_file_open_ex(name, "DATA", (uint8_t)code, 0);
    at(10, 1, 0);
    if (no > 0) mon_file_close(no);
    snprintf(what, sizeof what, "access code %d: OPENED 1 TIME, the dates of the open", code);
    check(no > 0 && info("LANE2", name_type) == 0 && known(&fi.times_opened, 1) &&
              is_time(&fi.created, 10, 0, 0) &&
              (reads ? is_time(&fi.last_read, 10, 0, 30) : fi.last_read.state == MON_FACT_NEVER) &&
              (writes ? is_time(&fi.last_written, 10, 0, 30) : fi.last_written.state == MON_FACT_NEVER),
          what);
}

static void test_opens(void) {
    int no;
    printf("== opens (r2) ==\n");
    one_open("FW", "FW:DATA", 0, 0, 1);
    one_open("FR", "FR:DATA", 1, 1, 0);
    one_open("FWX", "FWX:DATA", 2, 1, 1);
    one_open("FRX", "FRX:DATA", 3, 1, 0);
    one_open("FRW", "FRW:DATA", 4, 1, 1);
    one_open("FWA", "FWA:DATA", 5, 0, 1);
    one_open("CWC", "CWC:DATA", 6, 1, 1);
    one_open("CRC", "CRC:DATA", 7, 1, 0);
    create(" FD:DATA,0");
    no = mon_file_open_ex("FD", "DATA", 8, 0);
    if (no > 0) mon_file_close(no);
    check(no > 0 && info("LANE2", "FD:DATA") == 0 && unknown(&fi.times_opened) &&
              unknown(&fi.last_read) && unknown(&fi.last_written) && fi.created.state == MON_FACT_KNOWN,
          "access code 10B was not measured: the dates and the count are not known after it");
    at(10, 2, 0);
    no = mon_file_open_ex("\"NEWQ\"", "DATA", 0, 0);
    check(no > 0 && info("LANE2", "NEWQ:DATA") == 0 && is_time(&fi.created, 10, 2, 0) &&
              is_time(&fi.last_written, 10, 2, 0) && known(&fi.times_opened, 1),
          "a quoted name: made and opened once");
    check(unknown(&fi.bytes), "open for writing: the bytes are not known");
    if (no > 0) mon_file_close(no);
    check(info("LANE2", "NEWQ:DATA") == 0 && known(&fi.bytes, 0), "closed: 0 bytes");
}

static void test_copy(void) {
    int side;
    printf("== COPY-FILE (r1) ==\n");
    file("LANE2", "FIVE.DATA", 5000);
    at(9, 36, 42);
    check(mon_file_copy("CP:DATA", 1, "FIVE:DATA", &side, why, sizeof why) == 0, "COPY-FILE \"CP:DATA\",FIVE:DATA");
    check(info("LANE2", "CP:DATA") == 0 && is_time(&fi.created, 9, 36, 42) &&
              is_time(&fi.last_written, 9, 36, 42) && fi.last_read.state == MON_FACT_NEVER &&
              known(&fi.times_opened, 1) && known(&fi.bytes, 5000), "CP made and OPENED 1 TIME for write");
    at(9, 38, 2);
    check(mon_file_copy("NEW0:DATA", 0, "CP:DATA", &side, why, sizeof why) == 0, "COPY-FILE NEW0:DATA,CP:DATA");
    check(info("LANE2", "CP:DATA") == 0 && is_time(&fi.last_read, 9, 38, 2) &&
              is_time(&fi.last_written, 9, 36, 42) && known(&fi.times_opened, 2), "CP OPENED 2 TIMES, read 09.38.02");
    check(info("LANE2", "NEW0:DATA") == 0 && is_time(&fi.created, 9, 35, 24) &&
              is_time(&fi.last_written, 9, 38, 2) && known(&fi.times_opened, 1) && known(&fi.bytes, 5000),
          "NEW0 written over: CREATED kept, written 09.38.02");
}

static void test_not_held(void) {
    char path[512];
    uint32_t v = 0;
    int no;
    printf("== what is not held ==\n");
    check(info("LANE2", "FIVE:DATA") == 0 && known(&fi.bytes, 5000) && unknown(&fi.created) &&
              unknown(&fi.last_read) && unknown(&fi.last_written) && unknown(&fi.times_opened),
          "a file put in by hand: the bytes; no host time given as a date");
    check(unknown(&fi.pages), "an indexed file's pages are not known");
    no = mon_file_open_ex("FIVE", "DATA", 1, 0);
    if (no > 0) mon_file_close(no);
    host("LANE2", "FIVE.DATA", path, sizeof path);
    check(no > 0 && mon_xat_get_u32(path, MON_XAT_OPEN_COUNT_KEY, &v, why, sizeof why) == 0,
          "an open gives it no keys");
    /* copied off the pack with its properties: FMAC-1408D, created 1998-07-07 08.34.48 */
    file("SYSTEM", "FMAC-1408D.PROG", 28791);
    host("SYSTEM", "FMAC-1408D.PROG", path, sizeof path);
    v = (48u << 26) | (7u << 22) | (7u << 17) | (8u << 12) | (34u << 6) | 48u;
    check(mon_xat_set_u32(path, MON_XAT_DATE_CREATED_KEY, v, why, sizeof why) == 0 &&
              mon_xat_set_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_INDEXED, why, sizeof why) == 0 &&
              mon_xat_set_u32(path, MON_XAT_PAGES_IN_FILE_KEY, 15u, why, sizeof why) == 0, "the side file");
    {
        MonNdDate d;
        check(info("SYSTEM", "FMAC-1408D:PROG") == 0 && known(&fi.created, v), "SYSTEM's file, read as LANE2");
        mon_nd_date_unpack(fi.created.value, &d);
        check(d.year == 1998 && d.month == 7 && d.day == 7 && d.hour == 8 && d.minute == 34 &&
                  d.second == 48, "1998-07-07 08.34.48");
        check(unknown(&fi.pages), "an indexed file's old page count is not given");
        check(unknown(&fi.last_read) && unknown(&fi.times_opened), "a :PROG: loads are not counted");
    }
    check(mon_xat_set_string(path, MON_XAT_LAST_READ_KEY, "yesterday", why, sizeof why) == 0 &&
              info("SYSTEM", "FMAC-1408D:PROG") == MON_FILE_DELETE_STOP && strstr(why, "ndfs.last_read_date"),
          "a date that is no number stops by name");
    file("LANE2", "CONT.DATA", 30000);
    check(info("LANE2", "CONT:DATA") == 0 && unknown(&fi.pages), "longer than its contiguous pages");
}

static void test_refusals(void) {
    char path[512];
    printf("== refusals ==\n");
    check(info("LANE2", "NOSUCH:DATA") == MON_ERR_NO_SUCH_FILE_NAME, "NOSUCH:DATA");
    check(info("LANE2", "FIV:DATA") == MON_ERR_NO_SUCH_FILE_NAME, "a shortened name is not taken");
    check(info("NOUSER", "X:DATA") == MON_ERR_NO_SUCH_USER_MAIN, "(NOUSER)X:DATA");
    check(info("LANE2", "FIVE") == MON_FILE_DELETE_STOP && why[0], "no type");
    check(info("LANE2", "../X:DATA") == MON_FILE_DELETE_STOP && why[0], "a host path");
    file("RONNY", "TEST.SYMB", 6);
    host("RONNY", "TEST.SYMB", path, sizeof path);
    check(mon_xat_set_number(path, MON_XAT_RIGHTS_KEY, (long)MON_RIGHTS_WORD(0, 0, 0x1F), why, sizeof why) == 0 &&
              info("RONNY", "TEST:SYMB") == MON_ERR_NOT_READ_ACCESS, "(RONNY)TEST:SYMB may not be read");
    file("LANE2", "low.data", 3);
    check(info("LANE2", "LOW:DATA") == 0 && known(&fi.bytes, 3), "a host name in small letters");
}

int main(void) {
    setup();
    test_new_files();
    test_opens();
    test_copy();
    test_not_held();
    test_refusals();
    teardown();
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
