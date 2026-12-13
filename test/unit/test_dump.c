/*
 * test_dump.c - the dump of an ended program (include/ndmon/mon_dump.h, docs/dump-files.md):
 * written, read back, damaged, listed, the older ones deleted, the rings behind it.
 *
 *   test_dump GOLDEN          compares a dump of fixed input with the file, byte for byte
 *   test_dump --write GOLDEN  writes the file anew
 */
#define _DEFAULT_SOURCE
#include "ndmon/mon.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_dump.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_xat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int failures = 0;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static char root[64];

static void path_of(char *out, size_t size, const char *name)
{
    /* the dump folder of RONNY: beside the SINTRAN root, outside every user's folder */
    (void)snprintf(out, size, "%s-DUMPS/RONNY/%s", root, name);
}

static void write_file(const char *name, const void *p, size_t n)
{
    char path[200];
    path_of(path, sizeof path, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    (void)fwrite(p, 1, n, f);
    (void)fclose(f);
}

static int there(const char *name)
{
    char path[200];
    path_of(path, sizeof path, name);
    return access(path, F_OK) == 0;
}

static uint8_t *read_file(const char *path, size_t *n)
{
    uint8_t *p = NULL;
    if (mon_file_host_load(path, 64u * 1024u * 1024u, &p, n) != 0) return NULL;
    return p;
}

/* A dump with something in every part, the same each time. */
static MonDump *make(const char *kind, unsigned pages)
{
    MonDump *d = mon_dump_new(kind);
    uint8_t page[2048];
    mon_dump_pin_time(d, 1796212800);
    mon_dump_set(d, "VERS", "ndmonlib", "fixed for the test");
    mon_dump_set(d, "STOP", "text", "protect violation \"quoted\"\r\nsecond line");
    mon_dump_say(d, MON_DUMP_WHY, "[STOP] protect violation");
    mon_dump_say(d, MON_DUMP_WHERE, "1 15052B");
    mon_dump_say(d, MON_DUMP_INSTRUCTION, "call 02000000000B");
    mon_dump_register(d, "P", 0x08001A2Au, true);
    mon_dump_register(d, "B", 0x0801D698u, true);
    mon_dump_register(d, "L", 1u, true);
    mon_dump_register(d, "R", 2u, true);
    mon_dump_register(d, "W1", 3u, true);
    mon_dump_register(d, "HIDDEN", 4u, false);
    mon_dump_frame(d, 0x08001A2Au, 0x0801D698u, "MAIN");
    mon_dump_frame(d, 0x08001000u, 0x0801D000u, NULL);
    for (uint32_t i = 0; i < 4u; i++) mon_dump_last_address(d, 0x08000000u + i);
    (void)mon_dump_binary(d, "XYZ", 7, "unknown to a reader", 19);
    mon_dump_not_made(d, "MAP ", "the tables are bad");
    mon_dump_memory(d, sizeof page);
    for (unsigned i = 0; i < pages; i++) {
        for (size_t k = 0; k < sizeof page; k++) page[k] = (uint8_t)(k + i + 1u);
        (void)mon_dump_page(d, 'D', i, 100u + i, page);
    }
    memset(page, 0, sizeof page);
    (void)mon_dump_page(d, 'D', 900000u, 99u, page);              /* zeros */
    (void)mon_dump_page(d, 'P', 5u, 100u, page);                  /* the physical page of D 0 */
    (void)mon_dump_page(d, 'D', 0u, 100u, page);                  /* given again */
    return d;
}

/* All the steps. The bytes are left in *bytes (copied) when wanted. */
static int whole(MonDump *d, MonSession *s, MonDumpResult *res, uint8_t **bytes, size_t *n)
{
    int r = mon_dump_begin(d, s, res);
    if (r == 0) r = mon_dump_assemble(d, res);
    if (r == 0 && bytes) {
        const uint8_t *p = mon_dump_bytes(d, n);
        *bytes = (uint8_t *)malloc(*n);
        memcpy(*bytes, p, *n);
    }
    while (r == 0) {
        const int more = mon_dump_write_piece(d, res);
        if (more != 1) {
            r = more;
            break;
        }
    }
    mon_dump_end(d, res);
    mon_dump_free(d);
    return r;
}

/* Every block read; the number of good ones, -1 when the reader says it is damaged. */
static int read_all(const uint8_t *p, size_t n)
{
    char why[256];
    MonDumpFile f;
    MonDumpBlock b;
    int good = 0;
    if (mon_dump_file_open(&f, p, n, why, sizeof why) != 0) return -1;
    for (;;) {
        const int r = mon_dump_file_next(&f, &b, why, sizeof why);
        if (r < 0) return -1;
        if (r == 0) return good;
        if (b.crc_ok) good++;
        else good += 1000;
        if (memcmp(b.name, "MEM ", 4) == 0) {
            const uint8_t *data;
            uint32_t size;
            bool zero;
            (void)mon_dump_memory_page(&b, 'D', 1u, &data, &size, &zero);
            (void)mon_dump_memory_page(&b, 'P', 5u, &data, &size, &zero);
        }
    }
}

static void fixed_session(MonSession *s)
{
    mon_session_init(s);
    (void)snprintf(s->user, sizeof s->user, "RONNY");
    MonSession *before = mon_session_serve(s);
    mon_set_command_buffer("TEST 1,2");
    mon_program_load(MON_CPU_ND500, "/x/LED-NEW-LONG-NAME.DOM", 0);
    s->program.started = 1796212700;
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 050;
    ctx.instruction_address = 0x08000100u;
    ctx.arg_count = 2;
    ctx.arg_addresses[0] = 0x08002000u;
    ctx.arg_addresses[1] = 0x08002004u;
    const uint32_t k = mon_call_ring_begin(&ctx, NULL);
    (void)mon_call_ring_value(1, 3);
    ctx.error_code = 046;
    mon_call_ring_end(k, &ctx, MON_ERROR, NULL);
    const uint16_t regs[6] = { 1, 2, 3, 4, 5, 6 };
    ctx.mon_number = 2;
    (void)mon_call_ring_begin(&ctx, regs);
    static const char said[] = "FIRST LINE\r\nSECOND \033LINE\r\n";
    for (const char *p = said; *p; p++) mon_console_ring_put((uint8_t)*p);
    s->open_files[1].in_use = true;
    (void)snprintf(s->open_files[1].host_path, sizeof s->open_files[1].host_path, "/x/A-FILE.DATA");
    s->open_files[1].current_position = 512;
    (void)mon_session_serve(before);
}

static void test_golden(const char *golden, int rewrite)
{
    static MonSession s;
    MonDumpResult res;
    uint8_t *p = NULL, *want = NULL;
    size_t n = 0, wn = 0;
    fixed_session(&s);
    check(whole(make(MON_DUMP_KIND_ND500, 3), &s, &res, &p, &n) == 0, "a dump is written");
    check(strcmp(res.name, "LED-NEW-LO-001:DUMP") == 0, "its name: 10 characters of the program's and a number");
    printf("     name \"%s\" why \"%s\"\n", res.name, res.why);
    if (!p) return;
    if (rewrite) {
        FILE *f = fopen(golden, "wb");
        if (f) {
            (void)fwrite(p, 1, n, f);
            (void)fclose(f);
        }
    }
    want = read_file(golden, &wn);
    check(want && wn == n && memcmp(p, want, n) == 0, "it is the golden file, byte for byte");
    char path[200];
    path_of(path, sizeof path, "LED-NEW-LO-001.DUMP");
    size_t fn = 0;
    uint8_t *file = read_file(path, &fn);
    check(file && fn == n && memcmp(file, p, n) == 0, "the file holds the bytes");
    free(file);
    struct stat st;
    check(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600, "host mode 0600");
    char why[256], other[300];
    (void)snprintf(other, sizeof other, "%s.xat", path);
    check(access(other, F_OK) != 0, "no SINTRAN side file beside it");
    (void)snprintf(other, sizeof other, "%s/RONNY/LED-NEW-LO-001.DUMP", root);
    check(access(other, F_OK) != 0, "nothing in the user's SINTRAN folder");
    (void)snprintf(other, sizeof other, "%s-DUMPS", root);
    check(stat(other, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700, "the dump folder, mode 0700");
    (void)snprintf(other, sizeof other, "%s-DUMPS/RONNY", root);
    check(stat(other, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700,
          "the user's dump folder, mode 0700");
    check(p[n - 16] == 'E' && memcmp(p, "NDDUMP 1 500 0", 14) == 0, "the first line and END");

    MonDumpFile f;
    MonDumpBlock b;
    check(mon_dump_file_open(&f, p, n, why, sizeof why) == 0 && strcmp(f.kind, "500") == 0, "the reader opens it");
    check(read_all(p, n) == 13, "13 blocks, all good, an unknown one among them");
    printf("     %d blocks\n", read_all(p, n));
    check(mon_dump_file_find(&f, "MAP ", &b, why, sizeof why) == 1 && (b.flags & MON_DUMP_FLAG_NOT_MADE) &&
              memcmp(b.data, "the tables are bad", 18) == 0,
          "a block that could not be made holds the reason");
    while (mon_dump_file_next(&f, &b, why, sizeof why) == 1) { }
    check(mon_dump_file_find(&f, "MEM ", &b, why, sizeof why) == 1, "MEM is found also from the end");
    const uint8_t *data;
    uint32_t size = 0;
    bool zero;
    check(mon_dump_memory_page(&b, 'D', 2, &data, &size, &zero) == 1 && size == 2048 && data && data[0] == 3, "page D 2");
    check(mon_dump_memory_page(&b, 'D', 900000, &data, &size, &zero) == 1 && !data && zero, "a page of zeros");
    check(mon_dump_memory_page(&b, 'P', 5, &data, &size, &zero) == 1 && data && data[0] == 1,
          "a page whose physical page stands elsewhere");
    check(mon_dump_memory_page(&b, 'D', 77, &data, &size, &zero) == 0, "a page not in the dump");

    /* Damaged files. Each copy has exactly its own size, so a sanitizer sees a read past it. */
    int cut_ok = 1;
    for (size_t k = 0; k < n; k++) {
        uint8_t *c = (uint8_t *)malloc(k ? k : 1);
        memcpy(c, p, k);
        if (read_all(c, k) != -1) cut_ok = 0;
        free(c);
    }
    check(cut_ok, "cut off at every length: each is damaged");
    uint8_t *c = (uint8_t *)malloc(n);
    int seen_damage = 0;
    for (size_t k = 0; k < n; k++) {
        static const uint8_t with[2] = { 0xFF, 0x01 };
        for (int w = 0; w < 2; w++) {
            memcpy(c, p, n);
            c[k] ^= with[w];
            const int r = read_all(c, n);
            if (r < 0 || r >= 1000) seen_damage++;
        }
    }
    unsigned seed = 1;
    for (int round = 0; round < 4000; round++) {
        memcpy(c, p, n);
        for (int w = 0; w < 8; w++) {
            seed = seed * 1103515245u + 12345u;
            c[(seed >> 8) % n] = (uint8_t)(seed >> 20);
        }
        (void)read_all(c, n);
    }
    printf("     %d of %zu single byte changes seen as damage\n", seen_damage, 2 * n);
    check(seen_damage > 0, "every byte changed, and many at random: no crash");
    memcpy(c, p, n);
    c[f.text_end + 2 + 18] ^= 1u; /* inside the data of the first block */
    check(read_all(c, n) > 1000, "a changed byte of a block is seen by its CRC");
    free(c);
    uint8_t *longer = (uint8_t *)calloc(1, n + 3);
    memcpy(longer, p, n);
    check(read_all(longer, n + 3) == -1, "bytes after END are seen");
    free(longer);
    free(want);
    free(p);
}

static void test_ring(void)
{
    static MonSession s;
    mon_session_init(&s);
    MonContext ctx;
    for (unsigned i = 0; i < 100u; i++) {
        memset(&ctx, 0, sizeof ctx);
        ctx.session = &s;
        ctx.mon_number = 0776; /* none */
        ctx.instruction_address = i;
        (void)mon_dispatch(&ctx);
    }
    check(s.call_count == 100 && s.calls[99 % MON_CALL_RING].at == 99 && s.calls[100 % MON_CALL_RING].at == 36 &&
              s.calls[99 % MON_CALL_RING].done,
          "the last 64 monitor calls are kept");
    for (unsigned i = 0; i < MON_CONSOLE_RING + 10u; i++) {
        MonSession *before = mon_session_serve(&s);
        mon_console_ring_put((uint8_t)('A' + i % 26u));
        (void)mon_session_serve(before);
    }
    check(s.console_out_count == MON_CONSOLE_RING + 10u, "the last 4096 bytes of output are kept");
}

static void set_time(const char *name, time_t t)
{
    char path[200];
    path_of(path, sizeof path, name);
    struct timeval tv[2] = { { t, 0 }, { t, 0 } };
    if (utimes(path, tv) != 0) perror(path);
}

static void test_keep(void)
{
    static MonSession s;
    MonDumpResult res;
    char name[64];
    const time_t now = time(NULL);
    set_time("LED-NEW-LO-001.DUMP", now - 5000); /* of test_golden */
    fixed_session(&s);
    (void)snprintf(s.program.name, sizeof s.program.name, "KEEP.DOM");
    /* the user's own files */
    write_file("MINE.DUMP", "my own", 6);
    write_file("KEEP-005.DUMP", "not a dump of ours, but its name is", 35);
    write_file("OLDSTYLE-001.DUMP", "NDDUMP 1 500 0000000000", 23);
    set_time("OLDSTYLE-001.DUMP", now); /* a dump being written now */
    write_file("CUTOFF-001.DUMP", "NDDUMP 1 500 0000000000", 23);
    set_time("CUTOFF-001.DUMP", now - 2 * MON_DUMP_CUT_OFF_SECONDS);
    for (int i = 0; i < 14; i++) {
        (void)whole(make(MON_DUMP_KIND_ND500, 1), &s, &res, NULL, NULL);
        const char *colon = strchr(res.name, ':');
        if (!colon) {
            printf("     %s\n", res.why);
            continue;
        }
        (void)snprintf(name, sizeof name, "%.*s.DUMP", (int)(colon - res.name), res.name);
        set_time(name, now - 1000 + i); /* one after another */
    }
    check(strcmp(res.name, "KEEP-015:DUMP") == 0, "the numbers go on, past a file of the user's");
    printf("     %s\n", res.name);
    int have = 0;
    for (int i = 1; i <= 15; i++) {
        (void)snprintf(name, sizeof name, "KEEP-%03d.DUMP", i);
        have += there(name);
    }
    check(have == 11 && there("KEEP-015.DUMP") && there("KEEP-006.DUMP") && there("KEEP-005.DUMP") &&
              !there("KEEP-004.DUMP") && !there("LED-NEW-LO-001.DUMP"),
          "the last 10 of the user are kept, whatever the program");
    check(there("MINE.DUMP") && there("KEEP-005.DUMP"), "a :DUMP file of the user's own is never deleted");
    check(there("OLDSTYLE-001.DUMP"), "one being written is not deleted, and does not count");
    check(!there("CUTOFF-001.DUMP"), "one that was cut off is deleted at the next dump");
    check(!there("KEEP-004.DUMP.xat") && !there("KEEP-015.DUMP.xat"), "no side files in the dump folder");
}

static void test_pieces(void)
{
    static MonSession s, other;
    MonDumpResult res;
    fixed_session(&s);
    (void)snprintf(s.program.name, sizeof s.program.name, "PIECES.DOM");
    mon_session_init(&other);
    MonDump *d = make(MON_DUMP_KIND_ND500, 500); /* a megabyte */
    check(mon_dump_begin(d, &s, &res) == 0 && mon_dump_assemble(d, &res) == 0, "a dump of a megabyte");
    size_t n;
    (void)mon_dump_bytes(d, &n);
    int pieces = 0, more = 1, between = 0;
    while (more == 1) {
        more = mon_dump_write_piece(d, &res);
        pieces++;
        if (more == 1) {
            /* a call of another session, between two pieces */
            MonContext ctx;
            memset(&ctx, 0, sizeof ctx);
            ctx.session = &other;
            ctx.mon_number = 0776;
            (void)mon_dispatch(&ctx);
            char path[200];
            path_of(path, sizeof path, "PIECES-001.DUMP");
            size_t have = 0;
            uint8_t *p = read_file(path, &have);
            if (p && have == (size_t)pieces * MON_DUMP_PIECE && read_all(p, have) == -1 &&
                other.call_count == (uint32_t)pieces)
                between++;
            free(p);
        }
    }
    check(more == 0 && pieces == (int)((n + MON_DUMP_PIECE - 1) / MON_DUMP_PIECE) && between == pieces - 1 && between > 2,
          "written in pieces; another session's calls run between them; half of it is seen as damaged");
    printf("     %d pieces\n", pieces);
    mon_dump_end(d, &res);
    mon_dump_free(d);
    check(strcmp(res.name, "PIECES-001:DUMP") == 0, "and complete at the end");

    /* the file taken away between two pieces */
    d = make(MON_DUMP_KIND_ND500, 500);
    (void)mon_dump_begin(d, &s, &res);
    (void)mon_dump_assemble(d, &res);
    (void)mon_dump_write_piece(d, &res);
    char path[200];
    path_of(path, sizeof path, "PIECES-002.DUMP");
    (void)remove(path);
    check(mon_dump_write_piece(d, &res) == -1 && res.why[0], "a dump whose file was deleted meanwhile is given up");
    mon_dump_end(d, &res);
    mon_dump_free(d);
    check(!res.name[0] && !there("PIECES-002.DUMP"), "... with no name and no file");
    printf("     %s\n", res.why);
}

static void test_refused(void)
{
    static MonSession s;
    MonDumpResult res;
    fixed_session(&s);
    (void)snprintf(s.user, sizeof s.user, "NOBODY");
    check(whole(make("500", 1), &s, &res, NULL, NULL) != 0 && !res.name[0] && strstr(res.why, "NOBODY"),
          "no dump for a user that is not in the list");
    printf("     %s\n", res.why);
    (void)snprintf(s.user, sizeof s.user, "NOFOLDER");
    check(whole(make("500", 1), &s, &res, NULL, NULL) == 0 && res.name[0],
          "a user with no folder yet gets it, as for any new file");
    printf("     %s%s\n", res.name, res.why);
}

/* The loader gives the host path of the file; on macOS the temporary folder alone is some 50
 * characters, so the path is longer than a short field and its last part, the name the dump is
 * called after, must still be there (sintranx BUGS S100: the dumps were S-001 and SY-001, cut
 * from "SYSTEM/"). */
static void test_long_path(void)
{
    static MonSession s;
    MonDumpResult res;
    char path[400];
    fixed_session(&s);
    (void)snprintf(path, sizeof path, "/var/folders/2b/abcdefghijklmnopqrstuvwxyz0123456789ab/T/"
                                      "sxrun1234abcdef/SYSTEM/LONGPATH.BPUN");
    MonSession *before = mon_session_serve(&s);
    mon_program_load(MON_CPU_ND100, path, 0);
    (void)mon_session_serve(before);
    check(strcmp(s.program.name, path) == 0, "a long host path is kept whole");
    (void)whole(make(MON_DUMP_KIND_ND500, 1), &s, &res, NULL, NULL);
    check(strcmp(res.name, "LONGPATH-001:DUMP") == 0, "the dump is named after the file at the path's end");
    printf("     %s%s\n", res.name, res.why);
}

static void test_limit(void)
{
    static MonSession s;
    MonDumpResult res;
    uint8_t *p = NULL, page[2048];
    size_t n = 0;
    fixed_session(&s);
    (void)snprintf(s.program.name, sizeof s.program.name, "BIG.DOM");
    MonDump *d = make("500", 1);
    int refused = 0;
    memset(page, 0x55, sizeof page);
    for (uint32_t i = 0; i < 20000u; i++) refused += mon_dump_page(d, 'D', 1000u + i, 1000u + i, page) != 0;
    check(whole(d, &s, &res, &p, &n) == 0 && n <= MON_DUMP_MAX_BYTES && n > MON_DUMP_MAX_BYTES - 2u * 1024u * 1024u &&
              refused > 0,
          "at most 32 MB");
    MonDumpFile f;
    MonDumpBlock b;
    char why[256];
    check(p && mon_dump_file_open(&f, p, n, why, sizeof why) == 0 &&
              mon_dump_file_find(&f, "MEM ", &b, why, sizeof why) == 1 && (b.flags & MON_DUMP_FLAG_CUT),
          "the memory block says it is cut");
    free(p);
}

static void test_command(void)
{
    char text[4096];
    FILE *out = tmpfile();
    char a0[] = "SHELL-DUMP", a1[] = "BIG-001", a2[] = "NOT-THERE", a3[] = "MINE";
    char *list[] = { a0 }, *one[] = { a0, a1 }, *none[] = { a0, a2 }, *other[] = { a0, a3 };
    mon_config_set_current_user("RONNY");
    check(mon_dump_command(out, 1, list) == 0, "SHELL-DUMPS");
    rewind(out);
    size_t n = fread(text, 1, sizeof text - 1, out);
    text[n] = '\0';
    check(strstr(text, "BIG-001:DUMP") && strstr(text, "BIG.DOM") && !strstr(text, "MINE"), "... lists the dumps");
    (void)fclose(out);
    out = tmpfile();
    check(mon_dump_command(out, 2, one) == 0, "SHELL-DUMP BIG-001");
    rewind(out);
    n = fread(text, 1, sizeof text - 1, out);
    text[n] = '\0';
    check(strncmp(text, "Program        BIG.DOM\n", 23) == 0 && strstr(text, "[STOP] protect violation"), "... prints the report");
    rewind(out);
    check(mon_dump_command(out, 2, none) == 1, "a name that is not there");
    (void)fflush(out);
    rewind(out);
    n = fread(text, 1, sizeof text - 1, out);
    text[n] = '\0';
    check(strstr(text, "NO SUCH FILE NAME") != NULL, "... says NO SUCH FILE NAME, as SINTRAN does");
    check(mon_dump_command(out, 2, other) == 1, "a file that is no dump");
    (void)fclose(out);
}

int main(int argc, char **argv)
{
    const int rewrite = argc == 3 && strcmp(argv[1], "--write") == 0;
    const char *golden = argc > 1 ? argv[argc - 1] : "";
    char cmd[200], dir[96];
    (void)setenv("TZ", "UTC", 1);
    tzset();
    (void)snprintf(root, sizeof root, "/tmp/ndmon-dump-XXXXXX");
    if (!mkdtemp(root)) return 1;
    (void)snprintf(dir, sizeof dir, "%s/RONNY", root);
    (void)mkdir(dir, 0755);
    (void)snprintf(dir, sizeof dir, "%s/USERS.JSON", root);
    FILE *f = fopen(dir, "w");
    if (!f) return 1;
    fputs("{\"users\": [{\"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 1},"
          "{\"name\": \"NOFOLDER\", \"directory_index\": 0, \"user_index\": 2}]}", f);
    (void)fclose(f);
    mon_init();
    mon_config_set_sintran_root(root);
    test_golden(golden, rewrite);
    test_ring();
    test_keep();
    test_pieces();
    test_refused();
    test_limit();
    test_long_path();
    test_command();
    (void)snprintf(cmd, sizeof cmd, "rm -rf '%s' '%s-DUMPS'", root, root);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", root);
    printf("%s\n", failures ? "FAILURES" : "all passed");
    return failures ? 1 : 0;
}
