/*
 * Even parity in bit 7 (src/support/mon_parity.c): the byte rule for all 256 values, the
 * round trip, a converted buffer left unchanged by a second conversion, the kinds CHECK
 * reports, and ADD / STRIP / COPY-IN / COPY-OUT on real files under a temporary SINTRAN root.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ndmon/mon_config.h"
#include "ndmon/mon_parity.h"

static int g_failed = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static unsigned ones(unsigned v)
{
    unsigned n = 0;
    for (; v; v >>= 1) n += v & 1u;
    return n;
}

static char g_root[256];
static FILE *g_null;

static void put_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

/* bytes of a file into buf; returns the count, or (size_t)-1 */
static size_t get_file(const char *path, uint8_t *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return (size_t)-1;
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

int main(void)
{
    g_null = fopen("/dev/null", "w");

    /* The byte rule, every value: even number of ones, low 7 bits kept */
    int all_even = 1;
    for (unsigned b = 0; b < 256; b++) {
        uint8_t e = mon_parity_even_byte((uint8_t)b);
        if ((ones(e) & 1u) || (e & 0x7Fu) != (b & 0x7Fu)) all_even = 0;
    }
    check(all_even, "every byte value: even parity, low 7 bits kept");
    check(mon_parity_even_byte('A') == 0x41, "'A' (two ones) keeps bit 7 clear");
    check(mon_parity_even_byte('C') == 0xC3, "'C' (three ones) gets bit 7: 0xC3");
    check(mon_parity_even_byte('\r') == 0x8D, "CR 0x0D (three ones) gets bit 7: 0x8D");
    check(mon_parity_even_byte('\n') == 0x0A, "LF 0x0A (two ones) keeps bit 7 clear");

    /* Round trip over all 128 plain bytes, and a second add / strip changes nothing */
    uint8_t plain[128], buf[128];
    for (int i = 0; i < 128; i++) plain[i] = (uint8_t)i;
    memcpy(buf, plain, sizeof buf);
    size_t c1 = mon_parity_add_buf(buf, sizeof buf);
    check(c1 == 64, "add on 0..127 changes the 64 bytes with odd ones");
    check(mon_parity_check_buf(buf, sizeof buf, NULL) == MON_PARITY_EVEN, "after add: EVEN");
    uint8_t once[128];
    memcpy(once, buf, sizeof once);
    check(mon_parity_add_buf(buf, sizeof buf) == 0 && memcmp(buf, once, sizeof buf) == 0,
          "add on an even-parity buffer changes nothing");
    check(mon_parity_strip_buf(buf, sizeof buf) == 64, "strip changes the 64 bytes back");
    check(memcmp(buf, plain, sizeof buf) == 0, "round trip gives the plain bytes back exactly");
    check(mon_parity_strip_buf(buf, sizeof buf) == 0, "strip on a plain buffer changes nothing");

    /* The kinds */
    MonParityCount c;
    check(mon_parity_check_buf(NULL, 0, &c) == MON_PARITY_EMPTY && c.bytes == 0, "empty");
    check(mon_parity_check_buf((const uint8_t *)"HELLO", 5, &c) == MON_PARITY_PLAIN &&
              c.odd == 4 && c.bit7_set == 0,
          "HELLO: plain; E, L, L, O have odd ones (H 0x48 has two), so 4 odd");
    check(mon_parity_check_buf((const uint8_t *)"AAA", 3, NULL) == MON_PARITY_BOTH, "AAA: both");
    const uint8_t mixed[] = {0xC3, 'C'};
    check(mon_parity_check_buf(mixed, 2, &c) == MON_PARITY_MIXED && c.bit7_set == 1 && c.odd == 1,
          "0xC3 'C': mixed, 1 with bit 7, 1 odd");

    MonParityAction a;
    check(mon_parity_action_from_word("copy-in", &a) == 0 && a == MON_PARITY_COPY_IN,
          "copy-in word, lower case");
    check(mon_parity_action_from_word("COPY", &a) != 0, "COPY alone is not a word");

    /* Files under a temporary SINTRAN root with user TEST */
    snprintf(g_root, sizeof g_root, "/tmp/ndmon-parity-XXXXXX");
    if (!mkdtemp(g_root)) {
        printf("FAIL: no temporary folder\n");
        return 1;
    }
    mon_config_set_sintran_root(g_root);
    mon_config_set_current_user("TEST");
    char dir[512], pc[512], pc2[512], host[1024], why[512];
    snprintf(dir, sizeof dir, "%s/TEST", g_root);
    mkdir(dir, 0755);
    snprintf(pc, sizeof pc, "%s/pc.txt", g_root);
    snprintf(pc2, sizeof pc2, "%s/back.txt", g_root);

    const char text[] = "PROGRAM HELLO\r\nEND\r\n";
    const size_t tn = sizeof text - 1;
    uint8_t want[64], got[64];
    memcpy(want, text, tn);
    mon_parity_add_buf(want, tn);

    put_file(pc, text, tn);
    check(mon_parity_file(g_null, MON_PARITY_ADD, pc, NULL) == 0 &&
              get_file(pc, got, sizeof got) == tn && memcmp(got, want, tn) == 0,
          "ADD on a file: every byte even parity, same length");
    check(mon_parity_file(g_null, MON_PARITY_ADD, pc, NULL) == 0 &&
              get_file(pc, got, sizeof got) == tn && memcmp(got, want, tn) == 0,
          "ADD on an already converted file leaves it unchanged");
    check(mon_parity_file(g_null, MON_PARITY_STRIP, pc, NULL) == 0 &&
              get_file(pc, got, sizeof got) == tn && memcmp(got, text, tn) == 0,
          "STRIP gives the PC text back byte for byte");

    put_file(pc, mixed, 2);
    check(mon_parity_file(g_null, MON_PARITY_ADD, pc, NULL) == 1 &&
              get_file(pc, got, sizeof got) == 2 && memcmp(got, mixed, 2) == 0,
          "ADD refuses a mixed file and leaves it as it was");
    check(mon_parity_file(g_null, MON_PARITY_CHECK, pc, NULL) == 0, "CHECK on a mixed file is 0");

    put_file(pc, text, tn);
    check(mon_parity_copy(g_null, MON_PARITY_COPY_IN, pc, "(TEST)HELLO:SYMB") == 0,
          "COPY-IN to (TEST)HELLO:SYMB");
    snprintf(host, sizeof host, "%s/TEST/HELLO.SYMB", g_root);
    check(get_file(host, got, sizeof got) == tn && memcmp(got, want, tn) == 0,
          "COPY-IN wrote TEST/HELLO.SYMB with parity added");
    check(get_file(pc, got, sizeof got) == tn && memcmp(got, text, tn) == 0,
          "COPY-IN left the PC file as it was");
    check(mon_parity_copy(g_null, MON_PARITY_COPY_OUT, "hello:symb", pc2) == 0 &&
              get_file(pc2, got, sizeof got) == tn && memcmp(got, text, tn) == 0,
          "COPY-OUT of hello:symb (current user TEST) gives the PC text back");
    check(mon_parity_sintran_host_path("(NOBODY)X:SYMB", host, sizeof host, why, sizeof why) != 0,
          "a user with no folder is refused, not made");
    check(mon_parity_sintran_host_path("(TEST)HELLO", host, sizeof host, why, sizeof why) != 0,
          "a name with no type is refused");
    check(mon_parity_sintran_host_path("(TEST)../X:SYMB", host, sizeof host, why, sizeof why) != 0,
          "a name with ../ is refused");

    /* The command form, as the shells call it */
    char *argv_bad[] = {"FLIP", pc};
    check(mon_parity_command(g_null, "T", 2, argv_bad, 0) == 2, "unknown action: usage, 2");
    char *argv_chk[] = {"CHECK", "(TEST)HELLO:SYMB"};
    check(mon_parity_command(g_null, "T", 2, argv_chk, 1) == 0, "CHECK of a SINTRAN name");

    snprintf(host, sizeof host, "%s/TEST/HELLO.SYMB", g_root);
    unlink(host);
    unlink(pc);
    unlink(pc2);
    rmdir(dir);
    rmdir(g_root);
    fclose(g_null);
    printf("%s\n", g_failed ? "FAILED" : "ALL PASSED");
    return g_failed ? 1 : 0;
}
