/*
 * A temporary file in ndmonlib (mon_file_set_temporary, the close of a temporary file in
 * mon_file_table.c): SET-TEMPORARY-FILE and MON 233B SetTemporaryFile. Every expected answer is what
 * SINTRAN III VSX/500 L gave on lane 2 (nd-lang docs/measurements/set-temporary-file-lane2-2026-12-13.md;
 * at the @ prompt tools/image/lane2-commands/STF1.cmds and STF2.cmds, from an ND-100 program the probes
 * tools/image/nd100-probes/MOYR.MAC and MOYS.MAC); the case is named beside each check. The mark itself
 * is bit 8 of the file type word, set with the indexed bit (L07 carve, S3FS 120376B; NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/233B-SetTemporaryFile/README.md).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mon_config.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_xat.h"
#include "mon_file_rights.h"
#include "mon.h"
#include "mon_calling_gen.h"

static int g_failed = 0;
static char g_root[256];

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static void host(char *out, size_t n, const char *rel)
{
    snprintf(out, n, "%s/%s", g_root, rel);
}

static void put_text(const char *rel, const char *text)
{
    char p[600];
    host(p, sizeof p, rel);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static long size_of(const char *rel)
{
    char p[600];
    struct stat st;
    host(p, sizeof p, rel);
    if (stat(p, &st) != 0) return -1;
    return (long)st.st_size;
}

/* The file type word in the side file, or -1 when there is none. */
static long type_word(const char *rel)
{
    char p[600], why[600];
    uint32_t v = 0;
    host(p, sizeof p, rel);
    if (mon_xat_get_u32(p, MON_XAT_FILE_TYPE_FLAGS_KEY, &v, why, sizeof why) != 1) return -1;
    return (long)v;
}

static int set_temp(const char *spec)
{
    char why[600];
    int r = mon_file_set_temporary(spec, why, sizeof why);
    if (r == MON_FILE_DELETE_STOP) printf("  (stop: %s)\n", why);
    return r;
}

/* Open with an access code, then close; the open's answer (a file number from 64 up) or its error. */
static int open_close(const char *name, unsigned access)
{
    int fno = mon_file_open(name, "DATA", (uint8_t)access);
    if (fno >= 64) mon_file_close(fno);
    return fno;
}

static void test_mark(void)
{
    /* STF1: CREATE-FILE TMPA:DATA,0, then SET-TEMPORARY-FILE TMPA:DATA: nothing printed, and
     * FILE-STATISTICS showed (INDEXED FILE)(TEMPORARY FILE) with 0 pages. */
    put_text("TESTUSER/TMPA.DATA", "");
    check(set_temp("TMPA:DATA") == 0, "STF1: an empty new file is made temporary");
    check(type_word("TESTUSER/TMPA.DATA") == (FILETYPE_TEMPORARY | FILETYPE_INDEXED),
          "STF1: its type word is temporary and indexed (000410B)");
    /* STF1: the same again: FILE TYPE ALREADY DEFINED */
    check(set_temp("TMPA:DATA") == MON_ERR_FILE_TYPE_DEFINED, "STF1: again gives 103B");
    /* STF1: a contiguous file (CREATE-FILE CONT:DATA,2) and an indexed file with 7 bytes in one page */
    {
        /* the side file of a contiguous file as CREATE-FILE NAME,2 leaves it (mon_file_create_pages) */
        char p[600], why[600];
        put_text("TESTUSER/CONT.DATA", "");
        host(p, sizeof p, "TESTUSER/CONT.DATA");
        check(mon_xat_set_number(p, MON_XAT_FILE_TYPE_FLAGS_KEY, (long)FILETYPE_CONTIGUOUS, why, sizeof why) == 0 &&
                  mon_xat_set_number(p, MON_XAT_PAGES_IN_FILE_KEY, 2L, why, sizeof why) == 0,
              "a contiguous file of 2 pages put");
    }
    check(set_temp("CONT:DATA") == MON_ERR_FILE_TYPE_DEFINED, "STF1: a contiguous file gives 103B");
    put_text("TESTUSER/WRIT.DATA", "HELLO\r\n");
    check(set_temp("WRIT:DATA") == MON_ERR_FILE_TYPE_DEFINED, "STF1: an indexed file with a page gives 103B");
    check(type_word("TESTUSER/WRIT.DATA") == -1, "STF1: the refused file keeps its side file as it was");
    /* STF1: a name that is not there */
    check(set_temp("NOSUCHF:DATA") == MON_ERR_NO_SUCH_FILE_NAME, "STF1: no such file gives 056B");
}

static void test_names(void)
{
    /* STF2: a name with no type is NAME:SYMB: TS marked TS:SYMB; TD (only TD:DATA there) 056B */
    put_text("TESTUSER/TS.SYMB", "");
    put_text("TESTUSER/TD.DATA", "");
    check(set_temp("TS") == 0 && type_word("TESTUSER/TS.SYMB") == (FILETYPE_TEMPORARY | FILETYPE_INDEXED),
          "STF2: TS marks TS:SYMB");
    check(set_temp("TD") == MON_ERR_NO_SUCH_FILE_NAME && type_word("TESTUSER/TD.DATA") == -1,
          "STF2: TD with only TD:DATA there gives 056B");
    check(set_temp("(NOUSER)X:DATA") == MON_ERR_NO_SUCH_USER_MAIN, "STF2: (NOUSER)X:DATA gives 047B");
    check(set_temp("T#D:DATA") == MON_ERR_ILLEGAL_CHARACTER, "STF2: T#D:DATA gives 021B");
    check(set_temp("TD:DATA") == 0, "STF2: TD:DATA is marked");
}

static void test_close(void)
{
    /* STF1: COPY-FILE TMPA:DATA,WRIT:DATA wrote 7 bytes (1 page) into the temporary file and the mark
     * stayed (here the 7 bytes are put on the host, as that write left them); COPY-FILE OUTB:DATA,TMPA:DATA
     * read it: afterwards TMPA:DATA 0 pages 0 bytes, still (INDEXED FILE)(TEMPORARY FILE). */
    put_text("TESTUSER/TMPA.DATA", "HELLO\r\n");
    check(open_close("TMPA", 1) >= 64, "the temporary file opens for sequential read");
    check(size_of("TESTUSER/TMPA.DATA") == 0, "STF1: read and closed, its contents are gone");
    check(type_word("TESTUSER/TMPA.DATA") == (FILETYPE_TEMPORARY | FILETYPE_INDEXED),
          "STF1: the object entry stays, still temporary");
    /* the same read of a file that is not temporary keeps it (OUTB:DATA in STF1 kept its 7 bytes) */
    put_text("TESTUSER/OUTB.DATA", "HELLO\r\n");
    check(open_close("OUTB", 1) >= 64 && size_of("TESTUSER/OUTB.DATA") == 7,
          "STF1: a file that is not temporary keeps its bytes after a read");
}

static void test_close_codes(void)
{
    /* MOYS, MOYV, MOYW: 4852 bytes in each temporary file, then MON 50B with the code and MON 43B:
     * code 3 emptied it, codes 2, 4 and 5 kept the bytes */
    static const struct { const char* name; int code; long want; } c[] = {
        {"TG", 3, 0}, {"TH", 2, 7}, {"TI", 4, 7}, {"TJ", 5, 7}};
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        char host[64], spec[16], what[96];
        snprintf(host, sizeof host, "TESTUSER/%s.DATA", c[i].name);
        snprintf(spec, sizeof spec, "%s:DATA", c[i].name);
        put_text(host, "");
        check(set_temp(spec) == 0, "the file is marked");
        put_text(host, "HELLO\r\n");
        snprintf(what, sizeof what, "MOYS/MOYV/MOYW: access code %d, closed: %ld bytes", c[i].code, c[i].want);
        check(open_close(c[i].name, c[i].code) >= 64 && size_of(host) == c[i].want, what);
    }
}

static void test_close_codes_8_9_and_end(void)
{
    /* MOYX (lane 2, SYSTEM, nd-lang docs/measurements/set-temporary-file-lane2-2026-12-13.md section 6): TG and
     * TH filled with 4880 bytes (3 pages), marked. MON 50B code 8 (10B) on TG, an indexed file: P+1, A 102B, the
     * file not opened, 4880 bytes after. Code 9 (11B) on TH: opened (101B), MON 43B skip, 4880 bytes after. */
    put_text("TESTUSER/T8.DATA", "");
    check(set_temp("T8:DATA") == 0, "MOYX: T8 is marked");
    put_text("TESTUSER/T8.DATA", "HELLO\r\n");
    {
        /* TG's access on the pack afterwards (ndtool --stat): public R, friend RWA, own RWAD - SYSTEM's
         * CREATE-FILE gave no C; without C an indexed file refuses code 8 (mon_file_rights.c, MONDB) */
        char p[600], why[300];
        host(p, sizeof p, "TESTUSER/T8.DATA");
        mon_xat_set_number(p, MON_XAT_RIGHTS_KEY,
                           (long)MON_RIGHTS_WORD(MON_RIGHT_R, MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A,
                                                 MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_D),
                           why, sizeof why);
    }
    int r8 = open_close("T8", 8);
    check(r8 == MON_OPEN_NO_RIGHT_BASE - 0102 && size_of("TESTUSER/T8.DATA") == 7,
          "MOYX 07: access code 8 on an indexed temporary file: 102B, the bytes stay");
    put_text("TESTUSER/T9.DATA", "");
    check(set_temp("T9:DATA") == 0, "MOYX: T9 is marked");
    put_text("TESTUSER/T9.DATA", "HELLO\r\n");
    check(open_close("T9", 9) >= 64 && size_of("TESTUSER/T9.DATA") == 7,
          "MOYX 10: access code 9, closed: the bytes stay");
    /* MOYY: TI and TJ marked and filled, MON 50B code 1 on each (101B, 102B), no MON 43B: after MON 0B both
     * 0 bytes, 0 pages. The program's end closes them as MON 43B does. */
    put_text("TESTUSER/TE.DATA", "");
    check(set_temp("TE:DATA") == 0, "MOYY: TE is marked");
    put_text("TESTUSER/TE.DATA", "HELLO\r\n");
    int fno = mon_file_open("TE", "DATA", 1);
    check(fno >= 64 && size_of("TESTUSER/TE.DATA") == 7, "MOYY 07: open for sequential read, bytes still there");
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    mon_file_table_close_all_for_exit(&ctx);
    check(size_of("TESTUSER/TE.DATA") == 0, "MOYY: not closed by the program, emptied when the program ends");
}

/* ---- MON 233B from an ND-100 program: a fake ND-100 of 64K words ---- */
static uint16_t nd100_mem[65536];
static uint16_t fake_read(void *cpu, uint16_t a) { (void)cpu; return nd100_mem[a]; }
static void fake_write(void *cpu, uint16_t a, uint16_t v) { (void)cpu; nd100_mem[a] = v; }

static void call_233(const char *text, MonNd100 *c)
{
    MonContext ctx;
    size_t n = strlen(text);
    memset(c, 0, sizeof *c);
    c->read_word = fake_read;
    c->write_word = fake_write;
    c->skip = -1;
    for (size_t i = 0; i < n; i += 2)
        nd100_mem[01000 + i / 2] = (uint16_t)(((uint8_t)text[i] << 8) | (i + 1 < n ? (uint8_t)text[i + 1] : 0));
    c->a = 011; c->d = 022; c->t = 033; c->x = 01000;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0233;
    (void)mon_nd100_dispatch(&ctx, c);
}

static void test_nd100(void)
{
    /* MOYR (as SYSTEM; here the test user, whose own files these are): A 11B D 22B T 33B X the text */
    MonNd100 c;
    put_text("TESTUSER/T233A.DATA", "");
    put_text("TESTUSER/T233B.SYMB", "");
    call_233("T233A:DATA'", &c);
    check(c.skip == 1 && c.a == 011 && c.d == 022 && c.t == 033 && c.x == 01000, "MOYR 04: T233A:DATA skip, A D T X kept");
    call_233("T233A:DATA'", &c);
    check(c.skip == 0 && c.a == 0103 && c.d == 022 && c.t == 033, "MOYR 05: again 103B at P+1");
    call_233("T233B'", &c);
    check(c.skip == 1, "MOYR 06: T233B (T233B:SYMB there) skip");
    call_233("NOSUCH:DATA'", &c);
    check(c.skip == 0 && c.a == 056, "MOYR 07: NOSUCH:DATA 056B");
    call_233("T2#3:DATA'", &c);
    check(c.skip == 0 && c.a == 021, "MOYR 11: T2#3:DATA 021B");
}

int main(void)
{
    char cmd[600];
    snprintf(g_root, sizeof g_root, "/tmp/ndmon-temporary-file-%d", (int)getpid());
    mkdir(g_root, 0700);
    snprintf(cmd, sizeof cmd, "%s/TESTUSER", g_root);
    mkdir(cmd, 0700);
    snprintf(cmd, sizeof cmd, "%s/SYSTEM", g_root);
    mkdir(cmd, 0700);
    put_text("USERS.JSON",
             "{ \"users\": [\n"
             "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
             "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 9 }\n"
             "] }\n");
    mon_config_set_sintran_root(g_root);
    mon_config_set_current_user("TESTUSER");
    mon_file_table_init();

    test_mark();
    test_names();
    test_close();
    test_close_codes();
    test_close_codes_8_9_and_end();
    test_nd100();

    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("note: could not remove %s\n", g_root);
    printf("%s\n", g_failed ? "FAILED" : "ALL PASSED");
    return g_failed ? 1 : 0;
}
