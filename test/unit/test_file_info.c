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

#include "ndmon/mon_parity.h"

#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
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
    /* probe G50V (nd-lang sintran-commands-2026-12-02 section 6): 10B to 13B */
    one_open("C8", "C8:DATA", 8, 1, 1);
    one_open("C9", "C9:DATA", 9, 1, 1);
    one_open("EA", "EA:DATA", 10, 1, 1);
    one_open("EB", "EB:DATA", 11, 1, 0);
    at(10, 2, 0);
    no = mon_file_open_ex("\"QB\"", "DATA", 11, 0);
    if (no > 0) mon_file_close(no);
    check(no > 0 && info("LANE2", "QB:DATA") == 0 && is_time(&fi.created, 10, 2, 0) &&
              is_time(&fi.last_read, 10, 2, 0) && fi.last_written.state == MON_FACT_NEVER &&
              known(&fi.times_opened, 1), "a quoted name with 13B: made, OPENED FOR READ");
    {   /* the count is a word: an open past 65535 was not measured, and nothing is lost */
        char path[512];
        uint32_t v = 0;
        host("LANE2", "EB.DATA", path, sizeof path);
        check(mon_xat_set_u32(path, MON_XAT_OPEN_COUNT_KEY, 65535u, why, sizeof why) == 0, "count 65535");
        at(10, 5, 0);
        no = mon_file_open_ex("EB", "DATA", 1, 0);
        check(no == MON_OPEN_SIDE_FILE_BAD && mon_xat_get_u32(path, MON_XAT_OPEN_COUNT_KEY, &v, why, sizeof why) == 1 &&
                  v == 65535u && info("LANE2", "EB:DATA") == 0 && is_time(&fi.last_read, 10, 0, 30),
              "open 65536 stops; the count and the dates stay");
    }
    at(10, 2, 0);
    no = mon_file_open_ex("\"NEWQ\"", "DATA", 0, 0);
    check(no > 0 && info("LANE2", "NEWQ:DATA") == 0 && is_time(&fi.created, 10, 2, 0) &&
              is_time(&fi.last_written, 10, 2, 0) && known(&fi.times_opened, 1),
          "a quoted name: made and opened once");
    check(unknown(&fi.bytes), "open for writing: the bytes are not known");
    if (no > 0) mon_file_close(no);
    check(info("LANE2", "NEWQ:DATA") == 0 && known(&fi.bytes, 0), "closed: 0 bytes");
}

static unsigned be16(const uint8_t* b, int i) { return ((unsigned)b[i] << 8) | b[i + 1]; }
static uint32_t be32(const uint8_t* b, int i) { return ((uint32_t)be16(b, i) << 16) | be16(b, i + 2); }
static int is_word(uint32_t word, int h, int m, int s) {
    MonFileFact f = {MON_FACT_KNOWN, word, NULL};
    return is_time(&f, h, m, s);
}

/* 41B (probe G50V): what a program gets on a file it has open */
static void test_object_entry(void) {
    uint8_t b[64];
    unsigned oi;
    int no;
    printf("== 41B (G50V) ==\n");
    at(11, 0, 0);
    create(" I0:DATA,0");
    at(11, 0, 10);
    no = mon_file_open_ex("I0", "DATA", 0, 0);
    check(no > 0 && mon_file_object_entry(no, b, why, sizeof why) == 0 && be16(b, 0) == 0xD001u,
          "code 0: header 150001B");
    check(is_word(be32(b, 40), 11, 0, 0) && be32(b, 44) == 0u && is_word(be32(b, 48), 11, 0, 10),
          "created at the create, no read date, written at the open");
    check(be32(b, 52) == 0u && be32(b, 56) == 0xFFFFFFFFu, "0 pages, 0 bytes: 37777777777B");
    check(be16(b, 26) == 0x04FFu && be16(b, 28) == 8u && be16(b, 36) == 1u && be16(b, 38) == 1u,
          "access 002377B, indexed, open now 1, opened 1");
    check(info("LANE2", "I0:DATA") == 0, "I0");
    oi = (9u << 8) | fi.object_index;
    check(be16(b, 22) == oi && be16(b, 24) == oi && be16(b, 34) == oi && be16(b, 32) == 9u,
          "user index and object index in the three words, the user index");
    if (no > 0) mon_file_close(no);
    create(" CB:DATA,10");
    no = mon_file_open_ex("CB", "DATA", 11, 0);
    check(no > 0 && mon_file_object_entry(no, b, why, sizeof why) == 0 && be16(b, 0) == 0x8001u &&
              be16(b, 28) == 16u && be32(b, 52) == 10u && be32(b, 56) == 0xFFFFFFFFu,
          "13B on a contiguous file never written: header 100001B, contiguous, 10 pages, 0 bytes");
    if (no > 0) mon_file_close(no);
    file("LANE2", "F5.DATA", 5000);
    create(" K0:DATA,0");
    at(11, 1, 0);
    {
        int side;
        check(mon_file_copy("K0:DATA", 0, "F5:DATA", &side, why, sizeof why) == 0, "COPY-FILE");
    }
    at(11, 2, 0);
    no = mon_file_open_ex("K0", "DATA", 1, 0);
    check(no > 0 && mon_file_object_entry(no, b, why, sizeof why) == 0 && be16(b, 0) == 0x9001u &&
              be32(b, 56) == 4999u && be32(b, 52) == 3u && be16(b, 38) == 2u &&
              is_word(be32(b, 44), 11, 2, 0) && is_word(be32(b, 48), 11, 1, 0),
          "code 1 on a file that was written: header 110001B, 4999, 3 pages, both dates");
    if (no > 0) mon_file_close(no);
    no = mon_file_open_ex("K0", "DATA", 0, 0);
    check(no > 0 && mon_file_object_entry(no, b, why, sizeof why) == 0 && be32(b, 56) == 4999u,
          "code 0: the old byte count until the close (case 17)");
    if (no > 0) mon_file_close(no);
    check(mon_file_object_entry(0121, b, why, sizeof why) == -2, "a number not open");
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
    /* COPY-FILE of an indexed file with known pages, no hole (NOTIS lane, boot 389: the NOTIS-DS D04 installer's copy
     * of DS-SERVICE-D04:PROG showed 84 PAGES , 172032 BYTES IN FILE, as its source; BUGS M246) */
    {
        char sp[512];
        int64_t mt = 0;
        file("LANE2", "PGSRC.DATA", 5000);
        host("LANE2", "PGSRC.DATA", sp, sizeof sp);
        check(mon_xat_set_u32(sp, MON_XAT_FILE_TYPE_FLAGS_KEY, 8u, why, sizeof why) == 0 &&
                  mon_xat_set_u32(sp, MON_XAT_PAGES_IN_FILE_KEY, 3u, why, sizeof why) == 0 &&
                  mon_xat_host_mtime(sp, &mt) == 0 && mon_xat_set_time(sp, MON_XAT_HOST_WRITTEN_KEY, mt, why, sizeof why) == 0 &&
                  info("LANE2", "PGSRC:DATA") == 0 &&
                  known(&fi.pages, 3),
              "a source of 5000 bytes, indexed, 3 pages");
        check(mon_file_copy("PGDST:DATA", 1, "PGSRC:DATA", &side, why, sizeof why) == 0 &&
                  info("LANE2", "PGDST:DATA") == 0 && known(&fi.pages, 3) && known(&fi.bytes, 5000),
              "COPY-FILE \"PGDST:DATA\",PGSRC:DATA: 3 PAGES , 5000 BYTES (boot 389)");
        /* a source with more pages than its bytes fill (one with a hole, or emptied): not measured */
        check(mon_xat_set_u32(sp, MON_XAT_PAGES_IN_FILE_KEY, 5u, why, sizeof why) == 0 &&
                  mon_file_copy("PGDS2:DATA", 1, "PGSRC:DATA", &side, why, sizeof why) == 0 &&
                  info("LANE2", "PGDS2:DATA") == 0 && unknown(&fi.pages),
              "a source of 5 pages and 5000 bytes: the copy's pages not known");
    }
}

static void test_not_held(void) {
    char path[512];
    uint32_t v = 0;
    printf("== what is not held ==\n");
    file("LANE2", "HAND.DATA", 5000);
    check(info("LANE2", "HAND:DATA") == 0 && known(&fi.bytes, 5000) && fi.created.state == MON_FACT_KNOWN &&
              fi.last_read.state == MON_FACT_NEVER && fi.last_written.state == MON_FACT_KNOWN &&
              known(&fi.times_opened, 0),
          "a file put in by hand: the bytes; the dates stored by the listing as a first open stores "
          "them (sintranx BUGS S70, owner's decision 2026-12-09); opened 0 times");
    check(unknown(&fi.pages), "an indexed file's pages are not known");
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
        check(fi.last_read.state == MON_FACT_NEVER && known(&fi.times_opened, 0),
              "a :PROG's loads are counted (nd-lang docs/measurements/program-load-object-entry-2026-12-09.md): "
              "with no count in its side file, opened 0 times and never read, as any other file");
    }
    check(mon_xat_set_string(path, MON_XAT_LAST_READ_KEY, "yesterday", why, sizeof why) == 0 &&
              info("SYSTEM", "FMAC-1408D:PROG") == MON_FILE_DELETE_STOP && strstr(why, "ndfs.last_read_date"),
          "a date that is no number stops by name");
    file("LANE2", "CONT.DATA", 30000);
    check(info("LANE2", "CONT:DATA") == 0 && unknown(&fi.pages), "longer than its contiguous pages");
}

/* ------------------------------------------------------------------
 * The date rule (nd-lang docs/analysis-sintran-dates.md section 6): the PC's date 30 years back,
 * the dates of a file put in by hand stored at its first open, the true PC time kept beside.
 * The clock is not pinned here; the test runs with TZ=UTC.
 * ------------------------------------------------------------------ */
#define HOST_CREATED "ndfs.host_created"
#define HOST_WRITTEN "ndfs.host_written"

/* The date word of a UTC time, 0 years moved: what SINTRAN III would hold for that calendar date. */
static uint32_t word(int y, int mo, int d, int h, int m, int s) {
    return ((uint32_t)(y - 1950) << 26) | ((uint32_t)mo << 22) | ((uint32_t)d << 17) |
           ((uint32_t)h << 12) | ((uint32_t)m << 6) | (uint32_t)s;
}

static void set_mtime(const char* path, long long t) {
    struct timespec ts[2];
    ts[0].tv_sec = ts[1].tv_sec = (time_t)t;
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    if (utimensat(AT_FDCWD, path, ts, 0) != 0) { printf("FAIL utimensat %s\n", path); failures++; }
}

static long long mtime_of(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long long)st.st_mtime : -1LL;
}

static uint32_t key(const char* path, const char* k) {
    uint32_t v = 0;
    return mon_xat_get_u32(path, k, &v, why, sizeof why) == 1 ? v : 0xFFFFFFFFu;
}

static int host_is(const MonHostTime* h, long long t) { return h->state == MON_FACT_KNOWN && h->value == t && !h->why; }

/* One open with the access code and the close. */
static int touch(const char* name, int code) {
    const int no = mon_file_open_ex(name, "DATA", (uint8_t)code, 0);
    if (no > 0) mon_file_close(no);
    return no > 0;
}

#define T_2026 1772705472LL /* 2026-03-05 10:11:12 UTC */

static void test_hand_files(void) {
    char path[512];
    uint8_t b[64];
    int no;
    printf("== a file put in by hand ==\n");
    mon_clock_clear_deterministic();
    file("LANE2", "H1.DATA", 10);
    host("LANE2", "H1.DATA", path, sizeof path);
    set_mtime(path, T_2026);
    check(touch("H1", 1), "open for read");
    check(key(path, MON_XAT_DATE_CREATED_KEY) == word(1996, 3, 5, 10, 11, 12), "created: the PC date 30 years back");
    check(key(path, MON_XAT_LAST_WRITE_KEY) == word(1996, 3, 5, 10, 11, 12), "written: the same");
    check(key(path, MON_XAT_OPEN_COUNT_KEY) == 1u, "opened 1 time, counted from 0");
    {
        const uint32_t r = key(path, MON_XAT_LAST_READ_KEY);
        time_t t = time(NULL);
        struct tm* g = gmtime(&t);
        check((int)(r >> 26) + 1950 == g->tm_year + 1900 - 30, "read: the open, 30 years back");
    }
    check(key(path, HOST_CREATED) == (uint32_t)T_2026 && key(path, HOST_WRITTEN) == (uint32_t)T_2026 &&
              info("LANE2", "H1:DATA") == 0 && host_is(&fi.host_created, T_2026) && host_is(&fi.host_written, T_2026),
          "the true PC time beside");
    no = mon_file_open_ex("H1", "DATA", 1, 0);
    check(no > 0 && mon_file_object_entry(no, b, why, sizeof why) == 0 &&
              be32(b, 40) == word(1996, 3, 5, 10, 11, 12) && be32(b, 48) == word(1996, 3, 5, 10, 11, 12) &&
              be16(b, 38) == 2u, "41B gives the stored values");
    if (no > 0) mon_file_close(no);
    check(touch("H1", 3) && key(path, MON_XAT_LAST_WRITE_KEY) == word(1996, 3, 5, 10, 11, 12),
          "not edited: the written date stays");

    file("LANE2", "H2.DATA", 3);
    host("LANE2", "H2.DATA", path, sizeof path);
    set_mtime(path, 788918400LL); /* 1995-01-01 */
    check(touch("H2", 1) && key(path, MON_XAT_DATE_CREATED_KEY) == word(1982, 1, 1, 0, 0, 0) &&
              key(path, HOST_CREATED) == 788918400u, "a PC date before 2012: 1 January 1982, the true date kept");
    file("LANE2", "H3.DATA", 3);
    host("LANE2", "H3.DATA", path, sizeof path);
    set_mtime(path, 1709164800LL + 3600LL); /* 2024-02-29 01:00 */
    check(touch("H3", 1) && key(path, MON_XAT_DATE_CREATED_KEY) == word(1994, 2, 28, 1, 0, 0),
          "29 February 2024: 28 February 1994");
    file("LANE2", "H4.DATA", 3);
    host("LANE2", "H4.DATA", path, sizeof path);
    set_mtime(path, 2335219200LL); /* 2044-01-01: SINTRAN's 2014, the year modulo 64 is 1950 */
    check(touch("H4", 1) && key(path, MON_XAT_DATE_CREATED_KEY) == word(1950, 1, 1, 0, 0, 0),
          "1 January 2044: 2014, held as 1950 (lane 2)");
}

/* A listing of a file no SINTRAN program has opened stores its dates as a first open would
 * (file_dates_sync), and they stay (sintranx BUGS S70, owner's decision 2026-12-09). */
static void test_listing_stores(void) {
    char path[512], twin[512];
    uint8_t w[64];
    printf("== a listing stores the dates of a never-opened file ==\n");
    mon_clock_clear_deterministic();
    file("LANE2", "L1.DATA", 10);
    host("LANE2", "L1.DATA", path, sizeof path);
    set_mtime(path, T_2026);
    file("LANE2", "L2.DATA", 10);
    host("LANE2", "L2.DATA", twin, sizeof twin);
    set_mtime(twin, T_2026);
    check(info("LANE2", "L1:DATA") == 0 && known(&fi.created, word(1996, 3, 5, 10, 11, 12)) &&
              known(&fi.last_written, word(1996, 3, 5, 10, 11, 12)) && fi.last_read.state == MON_FACT_NEVER &&
              known(&fi.times_opened, 0) && host_is(&fi.host_created, T_2026),
          "listed once: the PC date 30 years back, never read, opened 0 times, the true PC time");
    check(key(path, MON_XAT_DATE_CREATED_KEY) == word(1996, 3, 5, 10, 11, 12) &&
              key(path, MON_XAT_LAST_WRITE_KEY) == word(1996, 3, 5, 10, 11, 12) &&
              key(path, MON_XAT_LAST_READ_KEY) == 0u && key(path, MON_XAT_OPEN_COUNT_KEY) == 0u &&
              key(path, HOST_CREATED) == (uint32_t)T_2026 && key(path, HOST_WRITTEN) == (uint32_t)T_2026,
          "stored in the side file");
    check(touch("L2", 1) && key(twin, MON_XAT_DATE_CREATED_KEY) == key(path, MON_XAT_DATE_CREATED_KEY) &&
              key(twin, MON_XAT_LAST_WRITE_KEY) == key(path, MON_XAT_LAST_WRITE_KEY) &&
              key(twin, HOST_CREATED) == key(path, HOST_CREATED),
          "the same dates as a first open of a twin file stores");
    set_mtime(path, T_2026 + 86400LL);
    check(info("LANE2", "L1:DATA") == 0 && known(&fi.created, word(1996, 3, 5, 10, 11, 12)) &&
              key(path, MON_XAT_DATE_CREATED_KEY) == word(1996, 3, 5, 10, 11, 12) &&
              key(path, HOST_CREATED) == (uint32_t)T_2026,
          "listed again after a host edit: the created date does not change");
    file("LANE2", "L3.DATA", 10);
    host("LANE2", "L3.DATA", path, sizeof path);
    set_mtime(path, T_2026);
    why[0] = '\0';
    check(mon_file_walk_entry("LANE2", "L3:DATA", w, why, sizeof why) == 0 &&
              key(path, MON_XAT_DATE_CREATED_KEY) == word(1996, 3, 5, 10, 11, 12),
          "the file server's walk entry of a never-opened file stores the dates too");
}

static void test_host_edit(void) {
    char path[512];
    long long t;
    int no, no2;
    const uint32_t mark = word(1996, 1, 2, 3, 4, 5);
    printf("== a file edited on the PC ==\n");
    create(" E1:DATA,0");
    host("LANE2", "E1.DATA", path, sizeof path);
    check(key(path, HOST_WRITTEN) == (uint32_t)mtime_of(path) && key(path, HOST_CREATED) >= (uint32_t)T_2026 &&
              key(path, HOST_CREATED) != 0xFFFFFFFFu, "a file SINTRAN made keeps the true PC time");
    /* With the clock pinned, the PC time of the making is the pinned clock too, as its CREATED date is: one
     * clock for both (owner's decision 2026-12-19, sintranx BUGS S111), so a disc that keeps the PC time as
     * the created date gets the same date. */
    {
        char pinned[512];
        at(9, 35, 24);
        create(" E1P:DATA,0");
        host("LANE2", "E1P.DATA", pinned, sizeof pinned);
        check(key(pinned, HOST_CREATED) == (uint32_t)(DAY + 9 * 3600L + 35 * 60L + 24),
              "pinned clock: the PC time of the making is the pinned instant");
        mon_clock_clear_deterministic();
    }
    check(touch("E1", 0), "open for write");
    check(mon_xat_set_u32(path, MON_XAT_LAST_WRITE_KEY, mark, why, sizeof why) == 0 && touch("E1", 1) &&
              key(path, MON_XAT_LAST_WRITE_KEY) == mark, "its own write is no edit");
    set_mtime(path, (long long)mtime_of(path) + 100LL);
    t = mtime_of(path);
    {
        time_t tt = (time_t)t;
        struct tm* g = gmtime(&tt);
        uint32_t want = word(g->tm_year + 1870, g->tm_mon + 1,
                             (g->tm_mon == 1 && g->tm_mday == 29) ? 28 : g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec);
        check(info("LANE2", "E1:DATA") == 0 && known(&fi.last_written, want), "mon_file_info shows the edit");
        check(touch("E1", 1) && key(path, MON_XAT_LAST_WRITE_KEY) == want && key(path, HOST_WRITTEN) == (uint32_t)t,
              "an edit counts as a write at the next open");
    }
    /* a file system with coarse times: the kept time is the one read back after the close */
    no = mon_file_open_ex("E1", "DATA", 0, 0);
    if (no > 0) { mon_file_close(no); }
    set_mtime(path, (long long)mtime_of(path) / 2LL * 2LL);
    check(mon_xat_set_u32(path, MON_XAT_LAST_WRITE_KEY, mark, why, sizeof why) == 0 && touch("E1", 1) &&
              key(path, MON_XAT_LAST_WRITE_KEY) == mark, "a time cut to 2 seconds is no edit");
    /* a writer that has it open: its bytes are no edit */
    no = mon_file_open_ex("E1", "DATA", 4, 0);
    check(no > 0 && mon_xat_set_u32(path, MON_XAT_LAST_WRITE_KEY, mark, why, sizeof why) == 0, "open for write");
    set_mtime(path, (long long)mtime_of(path) + 50LL);
    no2 = mon_file_open_ex("E1", "DATA", 1, 0);
    check(key(path, MON_XAT_LAST_WRITE_KEY) == mark, "open for write meanwhile: no edit seen");
    if (no2 > 0) mon_file_close(no2);
    if (no > 0) mon_file_close(no);
    check(key(path, HOST_WRITTEN) == (uint32_t)mtime_of(path), "kept at the close");
    /* COPY-FILE onto a file put in by hand */
    file("LANE2", "E2.DATA", 5);
    host("LANE2", "E2.DATA", path, sizeof path);
    set_mtime(path, T_2026);
    {
        int side;
        check(mon_file_copy("E2:DATA", 0, "E1:DATA", &side, why, sizeof why) == 0 &&
                  key(path, MON_XAT_DATE_CREATED_KEY) == word(1996, 3, 5, 10, 11, 12) &&
                  key(path, HOST_CREATED) == (uint32_t)T_2026 && key(path, MON_XAT_OPEN_COUNT_KEY) == 1u &&
                  key(path, HOST_WRITTEN) == (uint32_t)mtime_of(path), "COPY-FILE onto it: the old dates first");
        check(mon_xat_set_u32(path, MON_XAT_LAST_WRITE_KEY, mark, why, sizeof why) == 0 && touch("E2", 1) &&
                  key(path, MON_XAT_LAST_WRITE_KEY) == mark, "the copy is no edit");
    }
    /* parity conversion of the host file is ours too */
    set_mtime(path, T_2026);
    check(mon_xat_set_u32(path, HOST_WRITTEN, (uint32_t)T_2026, why, sizeof why) == 0, "kept time");
    check(mon_parity_flag_if_even(path, why, sizeof why) >= 0, "parity flag");
    {
        FILE* f = fopen(path, "wb");
        if (f) { fputs("ABC", f); fclose(f); }
        set_mtime(path, T_2026);
        check(mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 1, why, sizeof why) == 0 &&
                  mon_parity_unflag_path(path, why, sizeof why) == 0 && mtime_of(path) > T_2026 &&
                  key(path, HOST_WRITTEN) == (uint32_t)mtime_of(path), "a parity conversion is no edit");
    }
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

/* Two programs open the same file at once (nd-lang BUGS B39: two real-compiler runs sharing one SYSTEM folder,
 * one stopped with "cannot write ...LINKER-B01.INIT.xat"). SINTRAN III lets several processes have one file open
 * (manual ND-860228.2 EN, 412B FileAsSegment: "A file may be connected to several processes simultaneously"), and
 * its object entry, here the side file, counts every open: 2 x OPENS opens give the count 2 x OPENS up, and no
 * open is refused. Two host processes stand for the two programs. */
#define OPENS 300
static void test_two_programs(void) {
    char path[512];
    pid_t kid[2];
    int bad = 0;
    printf("== two programs open one file at once (B39) ==\n");
    file("LANE2", "SHARED.DATA", 10);
    host("LANE2", "SHARED.DATA", path, sizeof path);
    check(touch("SHARED", 1), "first open");
    const uint32_t before = key(path, MON_XAT_OPEN_COUNT_KEY);
    fflush(stdout);
    for (int k = 0; k < 2; k++) {
        kid[k] = fork();
        if (kid[k] == 0) {
            int failed = 0;
            for (int i = 0; i < OPENS; i++) failed += !touch("SHARED", 1);
            _exit(failed > 255 ? 255 : failed); /* _exit: the parent's atexit would remove the root */
        }
    }
    for (int k = 0; k < 2; k++) {
        int st = 0;
        if (kid[k] < 0 || waitpid(kid[k], &st, 0) != kid[k] || !WIFEXITED(st) || WEXITSTATUS(st) != 0) bad++;
    }
    check(bad == 0, "no open refused in either program");
    check(key(path, MON_XAT_OPEN_COUNT_KEY) == before + 2u * OPENS, "the open count holds every open of both");
}

/* The pages of a contiguous file whose side file gives no ndfs.pages_in_file but the disc's own count,
 * ndfs.disc_pages_in_file: a file on an entered disc image, which sintranx serves from its object entry
 * (sintranx src/host/sx_discs.c refuses ndfs.pages_in_file there). App lane, 2026-12-27: LOAD of
 * (ND-COBOL:FLOPPY-USER)COBOL-1B-H03PRE from the floppy stopped sintranx m34 in 117B with "a file that is
 * not indexed with no pages in its side file"; real SINTRAN read the file (boots 639, 642: "Brl message:
 * File does not contain BRF-code"). */
static void test_disc_pages(void) {
    char path[512];
    uint32_t pages = 0;
    host("LANE2", "DISCCONT.BRF", path, sizeof path);
    file("LANE2", "DISCCONT.BRF", 5000);
    check(mon_xat_set_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_CONTIGUOUS, why, sizeof why) == 0,
          "a contiguous file's flags kept");
    why[0] = '\0';
    check(mon_file_host_pages(path, &pages, why, sizeof why) != 0 && why[0],
          "a contiguous file with no page count of either kind still stops by name");
    check(mon_xat_set_u32(path, MON_XAT_DISC_PAGES_KEY, 7u, why, sizeof why) == 0, "the disc's page count kept");
    pages = 0;
    why[0] = '\0';
    check(mon_file_host_pages(path, &pages, why, sizeof why) == 0 && pages == 7u,
          "a contiguous file on a disc holds the pages its entry gives (ndfs.disc_pages_in_file)");
    check(mon_xat_set_u32(path, MON_XAT_PAGES_IN_FILE_KEY, 9u, why, sizeof why) == 0, "the host page count kept");
    pages = 0;
    check(mon_file_host_pages(path, &pages, why, sizeof why) == 0 && pages == 9u,
          "ndfs.pages_in_file, when kept, is the count");
}

int main(void) {
    setenv("TZ", "UTC", 1);
    tzset();
    setup();
    test_new_files();
    test_opens();
    test_object_entry();
    test_copy();
    test_not_held();
    test_refusals();
    test_hand_files();
    test_listing_stores();
    test_host_edit();
    test_two_programs();
    test_disc_pages();
    teardown();
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
