/*
 * test_terminal_types.c - the VTM reader and the SET-/GET-TERMINAL-TYPE shell commands
 * (src/support/mon_terminal_types.c), and MON 16B giving the type they set.
 *
 * The real VTM file is not in this repository (it is a Norsk Data file). The test reads it
 * from the path in NDMON_TEST_VTM, e.g. DDBTABLES-G06.VTM from the vendor floppy
 * ND-disk-00047.img; without it that part reports NOT RUN and the program exits 77, which
 * ctest shows as Skipped, never as passed.
 */
#include "ndmon/mon.h"
#include "ndmon/mon_calling_gen.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_terminal_state.h"
#include "ndmon/mon_terminal_types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_failed = 0;
static int s_passed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            s_passed++;                                                        \
        } else {                                                               \
            printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);         \
            s_failed++;                                                        \
        }                                                                      \
    } while (0)

static int has(const MonVtmList *v, int num, const char *name)
{
    for (int i = 0; i < v->count; i++) {
        if (v->num[i] == num && strcmp(v->name[i], name) == 0) return 1;
    }
    return 0;
}

/* The parser on bytes laid out as the VTM menu is: two columns padded with spaces, rows
 * ended by CR LF, and words around it that are not entries. */
static void test_parse_bytes(void)
{
    printf("== VTM parser on menu-shaped bytes ==\n");
    static const char menu[] =
        "\x01\x02Available terminal types are:\r\n"
        "  2: Teletype ASR 33                     3: Tandberg TDV 2115                 \r\n"
        "  6: DEC VT100 (80 columns)             93: Tandberg TDV 2200/9S ND-NOTIS     \r\n"
        "x12: not an entry  1234: too long  7:   \r\n";
    MonVtmList v;
    int n = mon_vtm_parse((const unsigned char *)menu, sizeof menu - 1, &v);
    CHECK(n == 4, "four entries");
    CHECK(has(&v, 2, "Teletype ASR 33"), "2: Teletype ASR 33");
    CHECK(has(&v, 3, "Tandberg TDV 2115"), "3: Tandberg TDV 2115");
    CHECK(has(&v, 6, "DEC VT100 (80 columns)"), "6: DEC VT100 (80 columns)");
    CHECK(has(&v, 93, "Tandberg TDV 2200/9S ND-NOTIS"), "93: Tandberg TDV 2200/9S ND-NOTIS");
}

/* The real file: 6 and 93 named as the G06 menu names them. Returns 0 when not run. */
static int test_real_vtm(const char *path)
{
    printf("== VTM reader on the real file %s ==\n", path);
    MonVtmList v;
    int n = mon_vtm_load_file(path, &v);
    CHECK(n > 0, "the real VTM file has entries");
    CHECK(strcmp(v.path, path) == 0, "path kept");
    CHECK(has(&v, 6, "DEC VT100 (80 columns)"), "type 6 is DEC VT100 (80 columns)");
    CHECK(has(&v, 93, "Tandberg TDV 2200/9S ND-NOTIS"), "type 93 is Tandberg TDV 2200/9S ND-NOTIS");
    CHECK(has(&v, 2, "Teletype ASR 33"), "type 2 is Teletype ASR 33");
    printf("  %d entries\n", n);
    return 1;
}

/* SET-TERMINAL-TYPE through the shell command, then MON 16B from both CPUs gives it. */
static void test_set_then_16b(const char *vtm)
{
    printf("== SET-TERMINAL-TYPE, GET-TERMINAL-TYPE and 16B ==\n");
    char root[] = "/tmp/ndmon-vtm-XXXXXX";
    if (!mkdtemp(root)) {
        CHECK(0, "temp root");
        return;
    }
    char sys[64];
    snprintf(sys, sizeof sys, "%s/SYSTEM", root);
    mkdir(sys, 0700);
    char copy[96] = "";
    if (vtm) { /* the real file as the system's VTM, so the names come from it */
        snprintf(copy, sizeof copy, "%s/DDBTABLES-G06.VTM", sys);
        FILE *in = fopen(vtm, "rb");
        FILE *out = fopen(copy, "wb");
        int ch;
        while (in && out && (ch = fgetc(in)) != EOF) fputc(ch, out);
        if (in) fclose(in);
        if (out) fclose(out);
    }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("SYSTEM");
    mon_vtm_invalidate();

    /* No type set and no variable: 16B gives A = 0, as SINTRAN III did (nd-lang tests/moncall M16
     * cases 01 and 02, BUGS M24). */
    unsetenv("NDMON_TERMINAL_TYPE");
    unsetenv("ND500X_TERMINAL_TYPE");
    mon_set_terminal_type(1, 0);
    {
        MonContext c0;
        memset(&c0, 0, sizeof c0);
        c0.mon_number = 016;
        MonNd100 n0;
        memset(&n0, 0, sizeof n0);
        n0.t = 1;
        n0.a = 0777;
        MonResult r0 = mon_nd100_16B(&c0, &n0);
        CHECK(r0 == MON_SUCCESS && n0.skip == 1 && n0.a == 0, "16B with no type set: skip, A = 0 (M24)");
        CHECK(mon_get_terminal_type(1) == 0, "16B with no type set stores nothing");
    }

    char out[512];
    FILE *f = fmemopen(out, sizeof out, "w");
    /* This helper takes the last word it is given as the type (BUGS M101). On SINTRAN III the own terminal is set
     * with SET-TERMINAL-TYPE,,6 or SET-TERMINAL-TYPE ,6; SET-TERMINAL-TYPE ,,6 (a space first) sets 0 (lane 2, nd-lang
     * docs/measurements/set-terminal-type-forms-2026-12-09.md). */
    char *argv6[] = {"SET-TERMINAL-TYPE", "", "", "6"};
    mon_shell_set_terminal_type(f, 4, argv6, 1);
    fclose(f);
    CHECK(mon_get_terminal_type(1) == 6, "SET-TERMINAL-TYPE,,6 stores 6 for device 1");
    if (vtm) CHECK(strstr(out, "Terminal type set to 6 (DEC VT100 (80 columns)).") != NULL,
                   "the name from the VTM file");

    /* 16B from an ND-100 program: T = 1, skip return, A = the type */
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 016;
    MonNd100 c;
    memset(&c, 0, sizeof c);
    c.t = 1;
    MonResult r = mon_nd100_16B(&ctx, &c);
    CHECK(r == MON_SUCCESS && c.skip == 1 && c.a == 6, "16B on the ND-100: skip, A = 6");

    f = fmemopen(out, sizeof out, "w");
    char *argv93[] = {"SET-TERMINAL-TYPE", "93"};
    mon_shell_set_terminal_type(f, 2, argv93, 1);
    fclose(f);
    memset(&c, 0, sizeof c);
    memset(&ctx, 0, sizeof ctx);
    c.t = 1;
    r = mon_nd100_16B(&ctx, &c);
    CHECK(r == MON_SUCCESS && c.skip == 1 && c.a == 93, "16B on the ND-100: skip, A = 93");
    memset(&c, 0, sizeof c);
    memset(&ctx, 0, sizeof ctx);
    c.t = 0; /* device 0 is the own terminal too */
    r = mon_nd100_16B(&ctx, &c);
    CHECK(r == MON_SUCCESS && c.a == 93, "16B device 0: A = 93");

    f = fmemopen(out, sizeof out, "w");
    mon_shell_get_terminal_type(f, 1);
    fclose(f);
    if (vtm) {
        CHECK(strcmp(out, "TERMINAL TYPE: 93 (Tandberg TDV 2200/9S ND-NOTIS)\n") == 0,
              "GET-TERMINAL-TYPE prints 93 with its VTM name");
    } else {
        CHECK(strcmp(out, "TERMINAL TYPE: 93\n") == 0, "GET-TERMINAL-TYPE prints 93");
    }

    /* A device that is no terminal: an error, P+1, nothing written as a type */
    memset(&c, 0, sizeof c);
    memset(&ctx, 0, sizeof ctx);
    c.t = 0777;
    r = mon_nd100_16B(&ctx, &c);
    CHECK(r != MON_SUCCESS && c.skip == 0, "16B device 777B: error return");

    if (copy[0]) unlink(copy);
    rmdir(sys);
    rmdir(root);
}

static void test_default(void)
{
    printf("== startup default ==\n");
    unsetenv("NDMON_TERMINAL_TYPE");
    unsetenv("ND500X_TERMINAL_TYPE");
    CHECK(mon_terminal_type_default() == 0, "no variable: 0, not set (M24, owner 2026-12-12)");
    setenv("ND500X_TERMINAL_TYPE", "93", 1);
    CHECK(mon_terminal_type_default() == 93, "ND500X_TERMINAL_TYPE still read");
    setenv("NDMON_TERMINAL_TYPE", "53", 1);
    CHECK(mon_terminal_type_default() == 53, "NDMON_TERMINAL_TYPE wins");
    unsetenv("NDMON_TERMINAL_TYPE");
    unsetenv("ND500X_TERMINAL_TYPE");
}

int main(void)
{
    mon_init();
    test_parse_bytes();
    test_default();
    const char *vtm = getenv("NDMON_TEST_VTM");
    if (vtm && access(vtm, R_OK) != 0) {
        printf("FAIL: NDMON_TEST_VTM=%s cannot be read\n", vtm);
        s_failed++;
        vtm = NULL;
    }
    int real = vtm ? test_real_vtm(vtm) : 0;
    test_set_then_16b(vtm);

    printf("\n%d passed, %d failed\n", s_passed, s_failed);
    if (s_failed) return 1;
    if (!real) {
        printf("NOT RUN: the real VTM file (set NDMON_TEST_VTM to a *.VTM file)\n");
        return 77;
    }
    return 0;
}
