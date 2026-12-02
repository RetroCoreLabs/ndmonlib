/*
 * The parity flag of a host file (owner's decision 2026-12-01): a file on the PC stays plain
 * text, its side file NAME.TYPE.xat says "ndfs.parity": true when SINTRAN keeps it with even
 * parity in bit 7 (the key of RetroIO NdfsPropertyBagKeys.Parity). The file layer
 * (src/support/mon_file_table.c) adds the bit on every read and strips it on every write; a new
 * file is flagged at close when every byte has even parity; the side files are never SINTRAN
 * files (src/support/mon_xat.c); ndparity FLAG and UNFLAG set and clear the key
 * (src/support/mon_parity.c).
 *
 * Only calls the file layer had before the flag are used, so the test also runs against that
 * code and shows what it did wrong.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_parity.h"

static int g_failed = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static char g_root[256];
static char g_user[512];

static void path_of(char *out, size_t n, const char *name)
{
    snprintf(out, n, "%s/%s", g_user, name);
}

static void put(const char *name, const void *data, size_t n)
{
    char p[1024];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    if (n) fwrite(data, 1, n, f);
    fclose(f);
}

static void put_text(const char *name, const char *text)
{
    put(name, text, strlen(text));
}

/* bytes of a file into buf, NUL after them; the count, or -1 when it is not there */
static long get(const char *name, char *buf, size_t cap)
{
    char p[1024];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (long)n;
}

/* the side file of a file with every space, tab and line end taken out, into buf */
static void get_xat(const char *name, char *buf, size_t cap)
{
    char raw[512], xat[300];
    snprintf(xat, sizeof xat, "%s.xat", name);
    buf[0] = 0;
    if (get(xat, raw, sizeof raw) < 0) return;
    size_t k = 0;
    for (size_t i = 0; raw[i] && k + 1 < cap; i++) {
        if (raw[i] != ' ' && raw[i] != '\t' && raw[i] != '\n' && raw[i] != '\r') buf[k++] = raw[i];
    }
    buf[k] = 0;
}

static int exists(const char *name)
{
    char p[1024];
    struct stat st;
    path_of(p, sizeof p, name);
    return stat(p, &st) == 0;
}

static uint8_t ev(char c)
{
    return mon_parity_even_byte((uint8_t)c);
}

/* A plain file with a side file that flags it, read back with parity, written back with
 * parity: the host file stays the same plain text and keeps its flag. */
static void test_round_trip(void)
{
    put_text("RT.SYMB", "ABC\r\n");
    put_text("RT.SYMB.xat", "{ \"ndfs.parity\": true }\n");
    int fno = mon_file_open("RT", "SYMB", ACCESS_RAND_RDWR);
    check(fno >= 64, "round trip: a flagged file opens");
    if (fno < 64) return;
    OpenFileEntry *e = mon_file_table_get(fno);
    uint8_t buf[8];
    uint32_t got = 0;
    int rc = mon_file_read_at(e, 0, 5, buf, 5, &got);
    const uint8_t want[5] = {0x41, 0x42, 0xC3, 0x8D, 0x0A};
    check(rc == 0 && got == 5 && memcmp(buf, want, 5) == 0,
          "round trip: a program reads A B C CR LF as 41 42 C3 8D 0A (even parity added)");
    rc = mon_file_write_at(e, 0, 5, buf, 5);
    check(rc == 0, "round trip: the same bytes written back");
    mon_file_close(fno);
    char text[64];
    check(get("RT.SYMB", text, sizeof text) == 5 && strcmp(text, "ABC\r\n") == 0,
          "round trip: the host file is the same plain text");
    get_xat("RT.SYMB", text, sizeof text);
    check(strstr(text, "\"ndfs.parity\":true") != NULL,
          "round trip: the file is still flagged");
}

/* Reads and writes at odd positions of a flagged file: one byte in, one byte out. */
static void test_random_access(void)
{
    put_text("RA.SYMB", "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    put_text("RA.SYMB.xat", "{ \"ndfs.parity\": true }\n");
    int fno = mon_file_open("RA", "SYMB", ACCESS_RAND_RDWR);
    check(fno >= 64, "random access: a flagged file opens");
    if (fno < 64) return;
    OpenFileEntry *e = mon_file_table_get(fno);
    uint8_t buf[4];
    uint32_t got = 0;
    int rc = mon_file_read_at(e, 7, 1, buf, 3, &got);
    check(rc == 0 && got == 3 && buf[0] == ev('H') && buf[1] == ev('I') && buf[2] == ev('J'),
          "random access: 3 bytes from position 7 are H I J with parity");
    rc = mon_file_read_at(e, 2, 1, buf, 1, &got);
    check(rc == 0 && got == 1 && buf[0] == 0xC3, "random access: position 2 is C as C3");
    const uint8_t xy[2] = {ev('x'), ev('y')};
    rc = mon_file_write_at(e, 13, 1, xy, 2);
    check(rc == 0, "random access: x y with parity written at position 13");
    rc = mon_file_read_at(e, 12, 1, buf, 4, &got);
    check(rc == 0 && got == 4 && buf[0] == ev('M') && buf[1] == ev('x') && buf[2] == ev('y') &&
              buf[3] == ev('P'),
          "random access: read back from 12: M x y P, with parity");
    mon_file_close(fno);
    char text[64];
    check(get("RA.SYMB", text, sizeof text) == 26 &&
              strcmp(text, "ABCDEFGHIJKLMxyPQRSTUVWXYZ") == 0,
          "random access: the host file holds x y plain at 13, the rest unchanged");
}

/* A new file a program writes with even parity in every byte: plain on the host, flagged. */
static void test_new_even_file_flagged(void)
{
    int fno = mon_file_open("\"NEWE\"", "SYMB", ACCESS_SEQ_WRITE);
    check(fno >= 64, "new even file: created by a quoted open");
    if (fno < 64) return;
    OpenFileEntry *e = mon_file_table_get(fno);
    const char *t = "HELLO\r\n";
    uint8_t buf[8];
    for (size_t i = 0; i < 7; i++) buf[i] = ev(t[i]);
    check(mon_file_write_at(e, -1, 512, buf, 7) == 0, "new even file: 7 bytes with parity written");
    mon_file_close(fno);
    char text[512];
    check(get("NEWE.SYMB", text, sizeof text) == 7 && strcmp(text, "HELLO\r\n") == 0,
          "new even file: the host file is plain HELLO CR LF");
    get_xat("NEWE.SYMB", text, sizeof text);
    check(strstr(text, "\"ndfs.parity\":true") != NULL,
          "new even file: its side file says ndfs.parity true");
}

/* A new file with a byte of odd parity: left raw, not flagged. (Its side file holds the access
 * word and creator a new file gets, src/support/mon_file_rights.c.) */
static void test_new_mixed_file_not_flagged(void)
{
    int fno = mon_file_open("\"NEWM\"", "DATA", ACCESS_SEQ_WRITE);
    check(fno >= 64, "new mixed file: created by a quoted open");
    if (fno < 64) return;
    OpenFileEntry *e = mon_file_table_get(fno);
    const uint8_t buf[3] = {0xC3, 0x43, 0x80}; /* C with parity, C without, a lone bit 7 */
    check(mon_file_write_at(e, -1, 512, buf, 3) == 0, "new mixed file: 3 bytes written");
    mon_file_close(fno);
    char text[16];
    check(get("NEWM.DATA", text, sizeof text) == 3 && memcmp(text, buf, 3) == 0,
          "new mixed file: the host bytes are as written (C3 43 80)");
    get_xat("NEWM.DATA", text, sizeof text);
    check(!strstr(text, "ndfs.parity"), "new mixed file: not flagged ndfs.parity");
}

/* A program writes a byte with odd parity to a flagged file: the parity goes back into the
 * file, the key goes, and the other keys of the side file stay. */
static void test_other_keys_kept(void)
{
    put_text("KEEP.SYMB", "AC");
    put_text("KEEP.SYMB.xat",
             "{ \"rights\": 1279, \"acorn.access\": 7, \"ndfs.parity\": true, \"ndfs.type\": \"SYMB\" }\n");
    int fno = mon_file_open("KEEP", "SYMB", ACCESS_RAND_RDWR);
    check(fno >= 64, "other keys: a flagged file opens");
    if (fno < 64) return;
    OpenFileEntry *e = mon_file_table_get(fno);
    const uint8_t odd = 0x43; /* C without its parity */
    check(mon_file_write_at(e, 2, 1, &odd, 1) == 0, "other keys: a byte with odd parity written");
    mon_file_close(fno);
    char text[256];
    check(get("KEEP.SYMB", text, sizeof text) == 3 && (uint8_t)text[0] == 0x41 &&
              (uint8_t)text[1] == 0xC3 && (uint8_t)text[2] == 0x43,
          "other keys: the file is raw now: 41 C3 (parity put back) 43 (as written)");
    get_xat("KEEP.SYMB", text, sizeof text);
    check(!strstr(text, "ndfs.parity"), "other keys: ndfs.parity is gone");
    check(strstr(text, "\"rights\":1279") && strstr(text, "\"acorn.access\":7") &&
              strstr(text, "\"ndfs.type\":\"SYMB\""),
          "other keys: rights, acorn.access and ndfs.type are kept");

    /* ndparity FLAG on a file whose side file has other keys keeps them too */
    put(  "FLAGK.SYMB", "\xC3\x8D\x0A", 3);
    put_text("FLAGK.SYMB.xat", "{ \"rights\": 5 }\n");
    char p[1024];
    path_of(p, sizeof p, "FLAGK.SYMB");
    char *argv[] = {"FLAG", p};
    FILE *out = fopen("/dev/null", "w");
    int rc = mon_parity_command(out, "ndparity", 2, argv, 0);
    check(rc == 0, "ndparity FLAG: an even-parity file is flagged");
    get("FLAGK.SYMB", text, sizeof text);
    check(strcmp(text, "C\r\n") == 0, "ndparity FLAG: bit 7 stripped (C CR LF)");
    get_xat("FLAGK.SYMB", text, sizeof text);
    check(strstr(text, "\"ndfs.parity\":true") && strstr(text, "\"rights\":5"),
          "ndparity FLAG: ndfs.parity set, rights kept");
    char *argv2[] = {"UNFLAG", p};
    rc = mon_parity_command(out, "ndparity", 2, argv2, 0);
    check(rc == 0, "ndparity UNFLAG: done");
    get("FLAGK.SYMB", text, sizeof text);
    check(memcmp(text, "\xC3\x8D\x0A", 3) == 0, "ndparity UNFLAG: parity back in the file");
    get_xat("FLAGK.SYMB", text, sizeof text);
    check(!strstr(text, "ndfs.parity") && strstr(text, "\"rights\":5"),
          "ndparity UNFLAG: ndfs.parity gone, rights kept");
    /* a mixed file is never flagged */
    put("MIX.DATA", "\xC3\x43", 2);
    path_of(p, sizeof p, "MIX.DATA");
    char *argv3[] = {"FLAG", p};
    rc = mon_parity_command(out, "ndparity", 2, argv3, 0);
    check(rc == 1 && !exists("MIX.DATA.xat"), "ndparity FLAG: a mixed file is refused, no side file");
    fclose(out);
}

/* A flagged file with a byte that has bit 7 set is refused: adding parity would lose it. */
static void test_flagged_eight_bit_refused(void)
{
    put("BAD.SYMB", "A\xC3", 2);
    put_text("BAD.SYMB.xat", "{ \"ndfs.parity\": true }\n");
    int fno = mon_file_open("BAD", "SYMB", ACCESS_SEQ_READ);
    check(fno == -104, "a flagged file with bit 7 set in a byte is refused at open");
    if (fno >= 64) mon_file_close(fno);
}

/* The side files are never SINTRAN files: not in an abbreviation, not in a listing match. */
static void test_side_files_hidden(void)
{
    put_text("FOO.DATA", "x");
    put_text("FOO.DATA.xat", "{ \"rights\": 1 }\n");
    put_text("FOO.DATA.xat.bad", "");
    char want[1024], found[1024];
    snprintf(want, sizeof want, "%s/FO", g_user);
    int rc = mon_resolve_abbrev(want, found, sizeof found);
    char exp[1024];
    path_of(exp, sizeof exp, "FOO.DATA");
    check(rc == 0 && strcmp(found, exp) == 0,
          "hidden: abbreviation FO finds FOO.DATA alone, not its side files");
    check(!mon_sintran_name_matches("FOO", "FOO.DATA.xat"), "hidden: FOO does not match FOO.DATA.xat");
    check(!mon_sintran_name_matches(":XAT", "FOO.DATA.xat"), "hidden: :XAT does not match FOO.DATA.xat");
    check(!mon_sintran_name_matches(NULL, "FOO.DATA.xat.bad"), "hidden: no pattern does not list FOO.DATA.xat.bad");
    check(mon_sintran_name_matches("FOO", "FOO.DATA"), "hidden: FOO still matches FOO.DATA");
    int fno = mon_file_open("FO", "", ACCESS_SEQ_READ);
    check(fno >= 64, "hidden: open of FO finds FOO:DATA");
    if (fno >= 64) mon_file_close(fno);
}

/* A host file whose type part is longer than any type the abbreviation code holds (31 bytes)
 * is skipped, not cut: cut to 31 bytes it matched a wanted type it is not (the gcc
 * -Wformat-truncation warning on mon_file_table.c). */
static void test_long_host_type_not_cut(void)
{
    const char* t31 = "ABCDEFGHIJKLMNOPQRSTUVWXYZABCDE";             /* 31 bytes */
    char name[128], want[1024], found[1024];
    snprintf(name, sizeof name, "LNG.%sXYZ", t31);                    /* type of 34 bytes */
    put_text(name, "x");
    snprintf(want, sizeof want, "%s/LNG.%s", g_user, t31);
    int rc = mon_resolve_abbrev(want, found, sizeof found);
    check(rc == -46, "long type: a 34-byte host type is not taken for the 31-byte type wanted");
    snprintf(want, sizeof want, "%s/LNG.%sXYZW", g_user, t31);
    rc = mon_resolve_abbrev(want, found, sizeof found);
    check(rc == -46, "long type: a wanted type of 35 bytes finds no file");
}

int main(void)
{
    snprintf(g_root, sizeof g_root, "/tmp/ndmon-xat-parity-%d", (int)getpid());
    snprintf(g_user, sizeof g_user, "%s/TESTUSER", g_root);
    mkdir(g_root, 0700);
    mkdir(g_user, 0700);
    mon_config_set_sintran_root(g_root);
    mon_config_set_current_user("TESTUSER");
    mon_file_table_init();

    test_round_trip();
    test_random_access();
    test_new_even_file_flagged();
    test_new_mixed_file_not_flagged();
    test_other_keys_kept();
    test_flagged_eight_bit_refused();
    test_long_host_type_not_cut();
    test_side_files_hidden();

    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("note: could not remove %s\n", g_root);
    printf("%s: %d failed\n", g_failed ? "FAILED" : "PASSED", g_failed);
    return g_failed ? 1 : 0;
}
