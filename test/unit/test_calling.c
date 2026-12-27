/*
 * test_calling.c - the generated per-CPU entries (mon_calling_gen.h) for 2B, 22B, 162B, 0B,
 * 312B, 262B, 200B XFDUM and the 16B errors (0B to 16B below main's list: nd-lang probe MONP7 and M16),
 * end to end: the generated fetch, the shared work part and the generated return, on a fake
 * ND-100 and on the ND-500 path (the mock memory of test_utils).
 *
 * The ND-100 cases are what SINTRAN III VSX/500 L did for an ND-100 MAC program under nd100x
 * (nd-lang probe MONP1, docs/measurements/moncalls-nd100-first-2026-11-30.md):
 *   2B  T=1, A=101B   prints A, SKIP return, A and T unchanged                (test 1)
 *   22B T=1, A..X 'ABCDEFGH'  prints ABCDEFGH, skip, registers unchanged       (test 4)
 *   22B 'XY',0,'ZWVUT'        prints XY, skip                                  (test 9)
 *   162B A -> (1, 'KLMNOPQ', 5)  prints KLMNO, NO skip, 0 in A                 (test 6)
 *   error cases: no skip, a code in A                                          (tests 2, 3, 5)
 * The error CODES ndmonlib gives differ from SINTRAN's in those error cases; that is written in
 * ndmonlib docs/BUGS.md (M10) and not asserted here as if it were right.
 */
#include "mon_wait.h"
#include "vectors/xfabr_lane2.h"   /* libxmsg extras/tests: the blocks XMSG-COMMAND M read on lane 2 */
#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_segments.h"
#include "mon_clock.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_terminal_state.h"
#include "mon_xmsg.h"
#include "mon_rt.h"
#include "test_utils.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

/* ---- a fake ND-100: 64K words, the registers in MonNd100 ---------------------------------- */
static uint16_t nd100_mem[65536];
static uint16_t fake_read_word(void *cpu, uint16_t a) { (void)cpu; return nd100_mem[a]; }
static void fake_write_word(void *cpu, uint16_t a, uint16_t v) { (void)cpu; nd100_mem[a] = v; }
/* The words behind the alternative page table (read_list_word): page table 2 after MON 33B. */
static uint16_t nd100_alt[0100000];
static uint16_t fake_alt_read(void *cpu, uint16_t a)
{
    (void)cpu;
    return nd100_alt[a & 077777u];
}

static void fake_alt_write(void *cpu, uint16_t a, uint16_t v)
{
    (void)cpu;
    nd100_alt[a & 077777u] = v;
}

static void nd100_init(MonNd100 *c)
{
    memset(c, 0, sizeof *c);
    c->read_word = fake_read_word;
    c->write_word = fake_write_word;
    c->skip = -1;                    /* the return must set it */
}

/* MAC text: two bytes a word, left byte first */
static void nd100_put_text(uint16_t at, const char *s)
{
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i += 2) {
        uint16_t hi = (uint8_t)s[i], lo = (i + 1 < n) ? (uint8_t)s[i + 1] : 0;
        nd100_mem[at + i / 2] = (uint16_t)((hi << 8) | lo);
    }
}

/* ---- the console ----------------------------------------------------------------------- */
static char out_text[128];
static size_t out_len;
static void capture_char(void *c, int ch)
{
    (void)c;
    if (out_len + 1 < sizeof out_text) { out_text[out_len++] = (char)ch; out_text[out_len] = '\0'; }
}
static ConsoleIO capture_console = { NULL, capture_char, NULL, NULL, NULL, NULL, NULL };

static MonResult run_nd100(MonContext *ctx, MonNd100 *c, uint32_t mon)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->mon_number = mon;
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_nd100_dispatch(ctx, c);
    mon_file_table_set_console(NULL);
    return r;
}

static uint32_t last_i1;
static void mock_set_i1(void *cpu, uint32_t v) { (void)cpu; last_i1 = v; }

static MonResult run_nd500(MonContext *ctx)
{
    out_len = 0; out_text[0] = '\0';
    mon_file_table_set_console(&capture_console);
    MonResult r = mon_dispatch(ctx);       /* the registry: mon_2B_OutByte and the rest */
    mon_file_table_set_console(NULL);
    return r;
}

static void test_2B(void)
{
    MonContext ctx; MonNd100 c; char nd100_out[128];
    printf("== 2B OutByte ==\n");
    nd100_init(&c); c.t = 1; c.a = 0101;
    check(run_nd100(&ctx, &c, 02) == MON_SUCCESS, "ND-100 2B T=1 A=101B succeeds");
    check(strcmp(out_text, "A") == 0, "ND-100 2B prints A (MONP1 test 1)");
    check(c.skip == 1, "ND-100 2B success is the skip return (MONP1 test 1)");
    check(c.a == 0101 && c.t == 1, "ND-100 2B leaves A and T as they were (MONP1 test 1)");
    strcpy(nd100_out, out_text);

    nd100_init(&c); c.t = 0777; c.a = 0102;
    check(run_nd100(&ctx, &c, 02) == MON_ERROR, "ND-100 2B T=777B fails");
    check(c.skip == 0 && c.a == 0123,
          "ND-100 2B T=777B: no skip, 123B in A (MONP1 test 2)");
    check(out_len == 0, "ND-100 2B to 777B prints nothing");

    nd100_init(&c); c.t = 0100; c.a = 0103;
    check(run_nd100(&ctx, &c, 02) == MON_ERROR && c.skip == 0 && c.a == 0123 && out_len == 0,
          "ND-100 2B T=100B (the scratch file, open for random access): no skip, 123B in A, nothing printed (MONP1 test 3)");
    nd100_init(&c); c.t = 0101; c.a = 01102;
    check(run_nd100(&ctx, &c, 02) == MON_ERROR && c.skip == 0 && c.a == 0123 && out_len == 0,
          "ND-100 2B T=101B, no file open: no skip, 123B in A (MONP4 test 1)");
    nd100_init(&c); c.t = 0777; c.a = 01102;
    check(run_nd100(&ctx, &c, 02) == MON_ERROR && c.skip == 0 && c.a == 0123,
          "ND-100 2B T=777B, 1102B in A: no skip, 123B in A (MONP2 test 1)");

    /* ND-500, PLANC-500 MONITOR_CALL(2B, dev, 65) with ON ROUTINEERROR: K set, ERRCODE 83 */
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0777u); mock_write_word(NULL, 0x104, 65u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == 0123 && out_len == 0,
          "ND-500 2B to 777B: K set, 123B, nothing printed (MC47 test 1)");
    for (int k = 0; k < 2; k++) {   /* MC47 test 2 (100B, the scratch file), MC48 test 2 (101B) */
        mock_init_ctx(&ctx);
        mock_write_word(NULL, 0x100, k == 0 ? 0100u : 0101u); mock_write_word(NULL, 0x104, 65u);
        ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
        check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == 0123 && out_len == 0,
              k == 0 ? "ND-500 2B to 100B, the scratch file: K set, 123B, nothing printed (MC47 test 2)"
                     : "ND-500 2B to 101B, no file open: K set, 123B, nothing printed (MC48 test 2)");
    }

    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 1u); mock_write_word(NULL, 0x104, 0101u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0, "ND-500 2B (1, 101B) succeeds");
    check(strcmp(out_text, nd100_out) == 0, "ND-500 2B prints the same as the ND-100 entry");

    /* nd-lang tests/moncall M2 (moncall-t1-2b-2026-11-30.md), both runs the same:
     * case 05 device 0 takes the byte, prints nothing, normal return on both CPUs;
     * case 06 device -1 is 127B on the ND-500 and 123B on the ND-100, nothing printed. */
    nd100_init(&c); c.t = 0; c.a = 0105;
    check(run_nd100(&ctx, &c, 02) == MON_SUCCESS && c.skip == 1 && c.a == 0105 && c.t == 0 && out_len == 0,
          "ND-100 2B T=0: skip, A and T as they were, nothing printed (M2 case 05)");
    nd100_init(&c); c.t = 0177777; c.a = 0106;
    check(run_nd100(&ctx, &c, 02) == MON_ERROR && c.skip == 0 && c.a == 0123 && c.t == 0177777 && out_len == 0,
          "ND-100 2B T=177777B: no skip, 123B in A, nothing printed (M2 case 06)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0u); mock_write_word(NULL, 0x104, 0105u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0 && out_len == 0,
          "ND-500 2B to device 0: normal return, nothing printed (M2 case 05)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0xFFFFFFFFu); mock_write_word(NULL, 0x104, 0106u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == 0127 && out_len == 0,
          "ND-500 2B to device -1 (37777777777B): K set, 127B, nothing printed (M2 case 06)");

    mock_init_ctx(&ctx); ctx.arg_count = 1; ctx.arg_addresses[0] = 0x100; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_MISSING_PARAMETER,
          "ND-500 2B with one CALLG argument is 157B, as before");

    /* Bit 7 of an output byte is the parity bit SINTRAN III sets on a terminal (TYPRING bit 5
     * 5TERM, SETPARITY; ND-60.062.01): the terminal shows bits 0-6. After 336B function 12B
     * (8-bit unmodified) the byte goes out as it is. */
    nd100_init(&c); c.t = 1; c.a = 0301;
    check(run_nd100(&ctx, &c, 02) == MON_SUCCESS && strcmp(out_text, "A") == 0,
          "ND-100 2B T=1 A=301B: the terminal shows A (bit 7 is the parity bit)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 1u); mock_write_word(NULL, 0x104, 0302u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    check(run_nd500(&ctx) == MON_SUCCESS && strcmp(out_text, "B") == 0,
          "ND-500 2B (1, 302B): the terminal shows B");
    mon_set_eight_bit_io(1, true);
    nd100_init(&c); c.t = 1; c.a = 0301;
    check(run_nd100(&ctx, &c, 02) == MON_SUCCESS && out_len == 1 && (uint8_t)out_text[0] == 0301,
          "ND-100 2B T=1 A=301B in 8-bit unmodified mode: 301B goes out as it is");
    mon_set_eight_bit_io(1, false);
}

static void test_22B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 22B OutUpTo8Bytes ==\n");
    nd100_init(&c); c.t = 1;
    c.a = ('A' << 8) | 'B'; c.d = ('C' << 8) | 'D'; c.l = ('E' << 8) | 'F'; c.x = ('G' << 8) | 'H';
    check(run_nd100(&ctx, &c, 022) == MON_SUCCESS, "ND-100 22B 'ABCDEFGH' in A, D, L, X succeeds");
    check(strcmp(out_text, "ABCDEFGH") == 0, "ND-100 22B prints ABCDEFGH (MONP1 test 4)");
    check(c.skip == 1, "ND-100 22B success is the skip return (MONP1 test 4)");
    check(c.a == 040502 && c.d == 041504 && c.x == 043510 && c.t == 1,
          "ND-100 22B leaves A, D, T, X as they were (MONP1 test 4)");

    nd100_init(&c); c.t = 1; c.a = 054131; c.d = 000132; c.l = 053526; c.x = 052524;
    check(run_nd100(&ctx, &c, 022) == MON_SUCCESS && strcmp(out_text, "XY") == 0 && c.skip == 1,
          "ND-100 22B 'XY',0,'ZWVUT' prints XY and skips (MONP1 test 9)");

    nd100_init(&c); c.t = 0777; c.a = 040502;
    check(run_nd100(&ctx, &c, 022) == MON_ERROR && c.skip == 0 && c.a == 0240 && out_len == 0,
          "ND-100 22B T=777B: no skip, 240B in A, nothing printed (MONP1 test 5)");
    nd100_init(&c); c.t = 0100; c.a = 040502;
    check(run_nd100(&ctx, &c, 022) == MON_ERROR && c.skip == 0 && c.a == 0240 && out_len == 0,
          "ND-100 22B T=100B: no skip, 240B in A, nothing printed (MONP2 test 0)");

    for (int k = 0; k < 3; k++) {   /* MC47 tests 3 (777B) and 4 (100B), MC48 test 4 (101B) */
        static const uint32_t dv[3] = {0777u, 0100u, 0101u};
        mock_init_ctx(&ctx);
        memcpy(&mock_mem[0x400], "ABCDEFGH", 8);
        mock_write_word(NULL, 0x300, dv[k]);
        mock_write_word(NULL, 0x310, 8u); mock_write_word(NULL, 0x314, 0x400u);
        ctx.arg_count = 2; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310; ctx.mon_number = 022;
        check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == 0240 && out_len == 0,
              k == 0 ? "ND-500 22B to 777B: K set, 240B, nothing printed (MC47 test 3)"
              : k == 1 ? "ND-500 22B to 100B: K set, 240B, nothing printed (MC47 test 4)"
                       : "ND-500 22B to 101B: K set, 240B, nothing printed (MC48 test 4)");
    }

    mock_init_ctx(&ctx);
    memcpy(&mock_mem[0x400], "ABCDEFGHIJKL", 12);
    mock_write_word(NULL, 0x300, 1u); mock_write_word(NULL, 0x310, 12u); mock_write_word(NULL, 0x314, 0x400u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310; ctx.mon_number = 022;
    check(run_nd500(&ctx) == MON_SUCCESS && strcmp(out_text, "ABCDEFGH") == 0,
          "ND-500 22B through the descriptor prints ABCDEFGH, the same as the ND-100 entry");
}

static void test_162B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 162B OutString ==\n");
    /* PAR at 01000: DEVNO, TEXT, COUNT (addresses); DEVNO at 01010 = 1, COUNT at 01011 = 5 */
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_mem[01000] = 01010; nd100_mem[01001] = 01020; nd100_mem[01002] = 01011;
    nd100_mem[01010] = 1; nd100_mem[01011] = 5;
    nd100_put_text(01020, "KLMNOPQ'");
    nd100_init(&c); c.a = 01000; c.t = 0123; c.x = 0456;
    check(run_nd100(&ctx, &c, 0162) == MON_SUCCESS, "ND-100 162B A -> (1, 'KLMNOPQ', 5) succeeds");
    check(strcmp(out_text, "KLMNO") == 0, "ND-100 162B prints KLMNO (MONP1 test 6)");
    check(c.skip == 0, "ND-100 162B has no skip return (MONP1 test 6)");
    check(c.a == 0, "ND-100 162B gives status 0 in A (MONP1 test 6)");
    check(c.t == 0123 && c.x == 0456, "ND-100 162B leaves T and X alone");

    /* the apostrophe ends the text before the count does */
    nd100_mem[01011] = 40;
    nd100_init(&c); c.a = 01000;
    check(run_nd100(&ctx, &c, 0162) == MON_SUCCESS && strcmp(out_text, "KLMNOPQ") == 0,
          "ND-100 162B with count 40 stops at the apostrophe (the work part, as on the ND-500)");

    mock_init_ctx(&ctx);
    memcpy(&mock_mem[0x400], "KLMNOPQ'", 8);
    mock_write_word(NULL, 0x300, 1u); mock_write_word(NULL, 0x310, 5u); mock_write_word(NULL, 0x314, 0x400u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310; ctx.mon_number = 0162;
    ctx.set_i1 = mock_set_i1; last_i1 = 0xF8000072u;
    check(run_nd500(&ctx) == MON_SUCCESS && strcmp(out_text, "KLMNO") == 0,
          "ND-500 162B (two arguments, descriptor count 5) prints KLMNO, the same as the ND-100 entry");
    check(last_i1 == 0u, "ND-500 162B sets W1 to 0 on success, as before");

    mock_init_ctx(&ctx);
    memcpy(&mock_mem[0x400], "KLMNOPQ'", 8);
    mock_write_word(NULL, 0x300, 0100u); mock_write_word(NULL, 0x308, 5u); mock_write_word(NULL, 0x30C, 0xABCDu);
    ctx.arg_count = 4; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x400;
    ctx.arg_addresses[2] = 0x308; ctx.arg_addresses[3] = 0x30C; ctx.mon_number = 0162;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == 0123 && out_len == 0,
          "ND-500 162B to file 100B with four arguments: K set, 123B, nothing printed (MC47 test 6)");
    check(mock_read_word(NULL, 0x30C) == 0xABCDu,
          "ND-500 162B on an error leaves the fourth argument alone (written on success only)");

    /* ND-500, the two-argument form PLANC-500 makes: MC47 tests 5 (777B) and 6 (100B) */
    for (int k = 0; k < 3; k++) {   /* and MC48 test 6 (101B) */
        static const uint32_t dv[3] = {0777u, 0100u, 0101u};
        mock_init_ctx(&ctx);
        memcpy(&mock_mem[0x400], "KLMNOPQR", 8);
        mock_write_word(NULL, 0x300, dv[k]);
        mock_write_word(NULL, 0x310, 5u); mock_write_word(NULL, 0x314, 0x400u);
        ctx.arg_count = 2; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x310; ctx.mon_number = 0162;
        ctx.set_i1 = mock_set_i1; last_i1 = 0x12345u;
        check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == 0123 && out_len == 0,
              k == 0 ? "ND-500 162B to 777B: K set, 123B, nothing printed (MC47 test 5)"
              : k == 1 ? "ND-500 162B to 100B: K set, 123B, nothing printed (MC47 test 6)"
                       : "ND-500 162B to 101B: K set, 123B, nothing printed (MC48 test 6)");
    }

    /* ND-100: devices 777B and 100B, counts 5, 3 and 0: no skip, 140002B in A, nothing printed
     * (MONP1 tests 7, 8; MONP3 tests 0, 2); device 2 prints (MONP3 test 1) */
    static const uint16_t devs[4] = {0777, 0100, 0777, 0100};
    static const uint16_t cnts[4] = {5, 5, 3, 0};
    for (int k = 0; k < 4; k++) {
        nd100_mem[01010] = devs[k]; nd100_mem[01011] = cnts[k];
        nd100_init(&c); c.a = 01000;
        check(run_nd100(&ctx, &c, 0162) == MON_ERROR && c.skip == 0 && c.a == 0140002 && out_len == 0,
              "ND-100 162B to a refused device: no skip, 140002B in A, nothing printed (MONP1 7, 8; MONP3 0, 2)");
    }
    nd100_mem[01010] = 2; nd100_mem[01011] = 3;
    nd100_put_text(01020, "RSTUV");
    nd100_init(&c); c.a = 01000;
    check(run_nd100(&ctx, &c, 0162) == MON_SUCCESS && c.skip == 0 && c.a == 0 && strcmp(out_text, "RST") == 0,
          "ND-100 162B to device 2, count 3: prints RST, 0 in A (MONP3 test 1)");
}

static void test_no_form(void)
{
    MonContext ctx; MonNd100 c;
    printf("== a call with no ND-100 calling form ==\n");
    nd100_init(&c); c.a = 7;
    check(run_nd100(&ctx, &c, 0111) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "111B") != NULL,
          "ND-100 111B (no calling block) stops by name");
    /* A call with a calling.nd100 block and no work part: the screen says the call is not built from
     * an ND-100 program (the log names the missing work part), not a missing block
     * (sintranx BUGS S44: 214B was stopped as having no block). 100B was the example until its work part
     * came (BUGS M12, probe RTLA); the call is now looked up in the generated table, and with none left in
     * that state the check says so. */
    unsigned waiting = 0;
    for (unsigned n = 1; n < MON_ND100_CALLS && waiting == 0; n++)
        if (mon_nd100_form_waiting[n]) waiting = n;
    if (waiting != 0) {
        char want[64];
        snprintf(want, sizeof want, "MON %oB from an ND-100 program is not built", waiting);
        nd100_init(&c); c.a = 7;
        check(run_nd100(&ctx, &c, waiting) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
                  && strstr(ctx.halt_reason, want) != NULL,
              "ND-100 call with a block and no work part stops by name");
        check(c.a == 7 && c.skip == -1, "and leaves the registers and the return alone");
    } else {
        printf("     no call has a block without a work part now (the generator lists none)\n");
    }
    check(run_nd100(&ctx, &c, 0400) == MON_ERROR && ctx.halt_requested,
          "a number above 377B stops by name (the MON instruction holds 8 bits)");
}

/* A call the host program carries out itself (mon_nd100_set_host_call): 175B UserDef5. */
static int host_calls;
static MonSession *host_session;
static MonResult host_175B(MonContext *ctx, MonNd100 *c)
{
    (void)ctx;
    host_calls++;
    host_session = mon_session();
    c->a = (uint16_t)(c->a + 1u);
    c->skip = 1;
    return MON_SUCCESS;
}
/* waits: not committed, the front end makes the MON again */
static MonResult host_175B_waits(MonContext *ctx, MonNd100 *c)
{
    (void)c;
    ctx->wait_requested = 1;
    ctx->wait_device = 1;
    return MON_SUCCESS;
}

static void test_host_call(void)
{
    static MonSession own;
    MonContext ctx; MonNd100 c;
    printf("== a call of the host program ==\n");
    check(mon_nd100_set_host_call(0175, host_175B) == 0, "175B has no generated entry: taken");
    nd100_init(&c); c.a = 7;
    check(run_nd100(&ctx, &c, 0175) == MON_SUCCESS && host_calls == 1 && c.a == 8 && c.skip == 1 &&
              !ctx.halt_requested,
          "MON 175B runs the host's entry, which sets A and the skip");
    check(run_nd100(&ctx, &c, 0176) == MON_ERROR && ctx.halt_requested && host_calls == 1,
          "176B still stops by name");
    mon_session_init(&own);
    mock_init_ctx(&ctx);
    ctx.mon_number = 0175;
    ctx.session = &own;
    nd100_init(&c);
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && host_session == &own && mon_session() != &own,
          "the host's entry runs with the call's own session served, as any other call");
    check(mon_nd100_set_host_call(0175, host_175B_waits) == 0, "another entry takes its place");
    nd100_init(&c); c.a = 7;
    check(run_nd100(&ctx, &c, 0175) == MON_SUCCESS && ctx.wait_requested && ctx.wait_device == 1 &&
              c.a == 7 && c.skip == -1,
          "an entry that waits: wait_requested reaches the front end, nothing committed");
    check(mon_nd100_set_host_call(02, host_175B) == -1, "2B has a generated entry: refused");
    nd100_init(&c); c.t = 1; c.a = 0101;
    check(run_nd100(&ctx, &c, 02) == MON_SUCCESS && host_calls == 2 && strcmp(out_text, "A") == 0,
          "and 2B is as before");
    check(mon_nd100_set_host_call(0400, host_175B) == -1, "a number above 377B: refused");
    check(mon_nd100_set_host_call(0175, NULL) == 0, "NULL takes the entry out");
    nd100_init(&c);
    check(run_nd100(&ctx, &c, 0175) == MON_ERROR && ctx.halt_requested && ctx.halt_reason &&
              strstr(ctx.halt_reason, "175B") != NULL,
          "then 175B stops by name again");
    check(mon_nd100_set_host_call(0175, host_175B) == 0, "taken again");
    mon_init();
    nd100_init(&c);
    check(run_nd100(&ctx, &c, 0175) == MON_ERROR && ctx.halt_requested,
          "mon_init takes the host's entries out, as it does with mon_register's");
}

/* 0B on the ND-100: the generated no_return form; the work part stops the program. */
static void test_0B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 0B ExitFromProgram ==\n");
    nd100_init(&c); c.a = 5; c.t = 6;
    check(run_nd100(&ctx, &c, 0) == MON_SUCCESS && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "MON 0B") != NULL,
          "ND-100 0B stops the program (no longer 'no ND-100 calling form')");
    check(c.skip == 0 && c.a == 5 && c.t == 6, "ND-100 0B leaves the registers alone");

    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.halt_requested && ctx.error_flag == 0,
          "ND-500 0B stops the program with K clear, as before");
}

/* 255B PIOCFunction on the ND-100 as lane 2 answered (nd-lang probe MPIO, SYSTEM on terminal 1,
 * SINTRAN III VSX/500 L on nd100x, 2026-12-14): A and X the logical device, T the function; for
 * 2240B with T 7 and T 5, and 2241B with T 7, back at P+1 with T 177746B (-32B, Illegal LDN), A and X
 * as loaded. These are the calls of (TCP-IP)PO-STOP-D02. Another user, an RT program and the other
 * functions were not measured and stop by name. */
static void test_255B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 255B PIOCFunction (MPIO) ==\n");
    MonSession *ses = mon_session();
    char saved_user[sizeof ses->user];
    memcpy(saved_user, ses->user, sizeof saved_user);
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    static const uint16_t cases[][2] = { {02240, 7}, {02240, 5}, {02241, 7} };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        nd100_init(&c);
        c.a = cases[i][0]; c.x = cases[i][0]; c.t = cases[i][1]; c.d = 02331;
        MonResult r = run_nd100(&ctx, &c, 0255);
        check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 0177746 && c.a == cases[i][0]
                  && c.x == cases[i][0] && c.d == 02331,
              "ND-100 255B of a device that is no PIOC: P+1, T 177746B, A D X as loaded (MPIO)");
    }
    nd100_init(&c);
    c.a = 02240; c.t = 2;
    check(run_nd100(&ctx, &c, 0255) == MON_ERROR && ctx.halt_requested,
          "ND-100 255B function 2 (not measured) stops by name");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "GUEST");
    nd100_init(&c);
    c.a = 02240; c.t = 7;
    check(run_nd100(&ctx, &c, 0255) == MON_ERROR && ctx.halt_requested,
          "ND-100 255B by another user than SYSTEM (not measured) stops by name");
    memcpy(ses->user, saved_user, sizeof saved_user);
}

/* 312B: the ND-100 answers of probe MONP7 cases 04 to 08 (SINTRAN III VSX/500 L, nd100x). */
/* 322B GetSegmentNo on the ND-100 as lane 2 answered (nd-lang probe MONSG, 2026-12-04): back at
 * P+1, A 177777B, T and X as loaded, for the manual form with 'EXSEG' and for the registers
 * NOTIS-DS-NO-D04 loads (A=3 D=23447 X=2; sintranx BUGS S45). */
static void test_322B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 322B GetSegmentNo ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_mem[01000] = 01010;              /* PAR, SEGNAM */
    nd100_put_text(01010, "EXSEG'");
    c.a = 01000; c.t = 02222; c.x = 03333;
    check(run_nd100(&ctx, &c, 0322) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0177777
              && c.t == 02222 && c.x == 03333,
          "ND-100 322B 'EXSEG': P+1, A 177777B, T and X as loaded (MONSG 2)");
    nd100_init(&c);
    nd100_mem[3] = 0;
    c.a = 3; c.d = 023447; c.x = 2;
    check(run_nd100(&ctx, &c, 0322) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0177777
              && c.x == 2,
          "ND-100 322B with NOTIS-DS's registers: P+1, A 177777B (MONSG 1)");
    /* A name a segment has (probes MONSG2 and MONSG3, lane 2): the skip return, A the number, D T X
     * as loaded; the same name in small letters: P+1, A 177777B. */
    check(mon_segment_set("DS1D", 0132) == 0, "DS1D made segment 132B for the test");
    nd100_init(&c);
    nd100_mem[01000] = 01010;
    nd100_put_text(01010, "DS1D'");
    c.a = 01000; c.d = 01111; c.t = 02222; c.x = 03333;
    check(run_nd100(&ctx, &c, 0322) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0132
              && c.d == 01111 && c.t == 02222 && c.x == 03333,
          "ND-100 322B 'DS1D': the skip return, A 132B, D T X as loaded (MONSG3 1)");
    nd100_init(&c);
    nd100_put_text(01010, "ds1d'");
    c.a = 01000;
    check(run_nd100(&ctx, &c, 0322) == MON_ERROR && c.skip == 0 && c.a == 0177777,
          "ND-100 322B 'ds1d': P+1, A 177777B (MONSG3 4)");
    /* Bytes 0 in the name (nd-lang probes MONSG4 and MONSG5 on lane 2, core round 37, with S3CP): SINTRAN III
     * compares the name as the RT loader keeps it, each character AND 77B, base 64, at most 8 characters, so
     * bytes 0 in front add nothing. A word 0 in front: the skip return; one byte 0 in front: the skip return;
     * three words 0 in front (10 characters): P+1; a byte 0 inside the name: P+1; 0, 0, 0, 0, 0, 17B in front
     * (the shape (NOTIS)WP-MAIN-N09 hands over when run from its :PROG file): P+1; a byte 0 and a blank in
     * front: P+1. */
    {
        static const struct { uint16_t w[8]; int found; const char *what; } cases[] = {
            {{0, 042123, 030504, 023400}, 1, "a word 0 before 'DS1D': the skip return, A 132B (MONSG4 2)"},
            {{0104, 051461, 042047}, 1, "a byte 0 before 'DS1D': the skip return, A 132B (MONSG5 5)"},
            {{0, 0, 0, 042123, 030504, 023400}, 0, "three words 0 before 'DS1D': P+1 (MONSG5 3)"},
            {{042123, 0, 030504, 023400}, 0, "a word 0 inside 'DS1D': P+1 (MONSG5 1)"},
            {{0, 0, 0, 0, 0, 017, 042123, 030504}, 0, "0 0 0 0 0 17B before 'DS1D': P+1 (MONSG4 1)"},
            {{040, 042123, 030504, 023400}, 0, "a byte 0 and a blank before 'DS1D': P+1 (MONSG5 4)"},
        };
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
            nd100_init(&c);
            memset(nd100_mem, 0, sizeof nd100_mem);
            nd100_mem[01000] = 01010;
            for (size_t k = 0; k < 8; k++) nd100_mem[01010 + k] = cases[i].w[k];
            if (cases[i].w[7] != 0) nd100_mem[01010 + 8] = 023447; /* the apostrophe after a full 8 words */
            c.a = 01000; c.d = 01111; c.t = 02222; c.x = 03333;
            const MonResult r = run_nd100(&ctx, &c, 0322);
            if (cases[i].found)
                check(r == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0132 && c.d == 01111
                          && c.t == 02222 && c.x == 03333, cases[i].what);
            else
                check(r == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0177777 && c.x == 03333,
                      cases[i].what);
        }
    }
    /* After MON 33B SINTRAN reads every parameter through the alternative page table, the name as well
     * as the list word (nd-lang probe M2SGR on lane 2, 2026-12-22: after MON 33B, the list and the name
     * written behind page table 2 only, 'OREDITO'' there and 'ORJULIE'' in the program's own page at
     * the same address: found as OREDITO; probe M2SGQ: after MON 33B the names in the program's own
     * pages were not found). Here the list hook's memory holds 'DS1D'', read_word's memory 'XXXX''. */
    {
        nd100_init(&c);
        memset(nd100_mem, 0, sizeof nd100_mem);
        memset(nd100_alt, 0, sizeof nd100_alt);
        nd100_mem[01000] = 01010;
        nd100_put_text(01010, "XXXX'");
        nd100_alt[01000] = 01020;
        nd100_alt[01020] = 042123;
        nd100_alt[01021] = 030504;
        nd100_alt[01022] = 023400; /* 'DS1D'' */
        c.read_list_word = fake_alt_read;
        c.a = 01000;
        c.d = 01111;
        c.t = 02222;
        c.x = 03333;
        check(run_nd100(&ctx, &c, 0322) == MON_SUCCESS && c.skip == 1 && c.a == 0132,
              "ND-100 322B: the list word and the name are read through read_list_word (M2SGR 1)");
    }
    mon_segments_forget();
}

/* 56B SetUserParam after MON 33B: the five words are read through the alternative page table (nd-lang
 * probe M2SGU case 1 on lane 2, 2026-12-22: PAR held 1 2 3 4 5 in the program's own page and 11B 12B 13B
 * 14B 15B behind page table 2; 57B then gave back 11B..15B). Here the list hook's memory holds 11B..15B,
 * read_word's memory 1..5; 57B, with one page table, gives the five words back. */
static void test_56B_alt(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== 56B after MON 33B ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    nd100_mem[01000] = 01010;
    nd100_alt[01000] = 01010;
    for (unsigned k = 0; k < 5u; k++)
    {
        nd100_mem[01010 + k] = (uint16_t)(1u + k);
        nd100_alt[01010 + k] = (uint16_t)(011u + k);
    }
    c.read_list_word = fake_alt_read;
    c.a = 01000;
    (void)run_nd100(&ctx, &c, 056);
    nd100_init(&c);
    nd100_mem[01100] = 01110;
    for (unsigned k = 0; k < 5u; k++)
        nd100_mem[01110 + k] = 0;
    c.a = 01100;
    (void)run_nd100(&ctx, &c, 057);
    int same = 1;
    for (unsigned k = 0; k < 5u; k++)
        if (nd100_mem[01110 + k] != (uint16_t)(011u + k))
            same = 0;
    check(same, "ND-100 56B: the five words are read through read_list_word (M2SGU 1)");
}

/* 221B CreateFile after MON 33B: T the address of the page count, a double word. Lane 2 (nd-lang probe M2SGX case 1,
 * 2026-12-22): the program's own page held 0 0 and page table 2 held 0 2 at that address, A D 0 060000B; the file
 * made, M2X1:DATA, had 2 pages, so the double word is read through page table 2. Here the list hook's memory holds
 * 0 2, read_word's memory 0 0. */
static void test_221B_alt(void)
{
    MonNd100 c;
    MonArgs_221B a;
    printf("== 221B after MON 33B ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    nd100_alt[01200] = 0;
    nd100_alt[01201] = 2;
    c.read_list_word = fake_alt_read;
    c.t = 01200;
    memset(&a, 0, sizeof a);
    (void)mon_fetch_nd100_221B(&c, &a);
    check(a.NoOfPages == 2u,
          "ND-100 221B: the page count is read through read_list_word (M2SGX 1)");
}

/* 10B WriteBlock after MON 33B: X the block. Lane 2 (nd-lang probe M2SGX case 2, 2026-12-22): words 2000B-2377B held
 * 1111B in the program's own pages and 2222B behind page table 2; block 0 of the file then held 2222B, so the area is
 * read through page table 2. Here: mon_area_get on the fetched area, the list hook's memory 2222B, read_word's 1111B. */
static void test_10B_alt(void)
{
    MonNd100 c;
    MonArgs_10B a;
    printf("== 10B after MON 33B ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    for (unsigned k = 0; k < 4u; k++)
    {
        nd100_mem[02000 + k] = 01111;
        nd100_alt[02000 + k] = 02222;
    }
    c.read_list_word = fake_alt_read;
    c.x = 02000;
    memset(&a, 0, sizeof a);
    (void)mon_fetch_nd100_10B(&c, &a);
    uint8_t got[8];
    mon_area_get(&a.Buffer, got, sizeof got);
    int same = 1;
    for (unsigned k = 0; k < 8u; k += 2u)
        if (got[k] != 04 || got[k + 1u] != 0222)
            same = 0;
    check(same, "ND-100 10B: the block is read through read_list_word (M2SGX 2)");
}

/* Input buffers at a register address after MON 33B (nd-lang probes M2IB and M2IC on lane 2, 2026-12-22): 3B's
 * and 4B's tables and 25B's block are read behind page table 2. M2IB: TAB 0 in the own pages, 177777B behind page
 * table 2; after 3B and 4B with strategy 7 no typed character echoed and each broke on its own. M2IC: 25B with D 2
 * on a block of 1000B (own) and 5000B (page table 2) left word 2 005001B behind page table 2. */
static void test_inbuf_alt(void)
{
    MonNd100 c;
    MonArgs_3B a3;
    MonArgs_4B a4;
    MonArgs_25B a25;
    printf("== input buffers after MON 33B ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    for (unsigned k = 0; k < 8u; k++)
        nd100_alt[02000 + k] = 0177777;
    for (unsigned k = 0; k < 5u; k++)
    {
        nd100_mem[02100 + k] = 01000;
        nd100_alt[02100 + k] = 05000;
    }
    c.read_list_word = fake_alt_read;
    c.x = 02000;
    memset(&a3, 0, sizeof a3);
    memset(&a4, 0, sizeof a4);
    (void)mon_fetch_nd100_3B(&c, &a3);
    (void)mon_fetch_nd100_4B(&c, &a4);
    int ones = 1;
    for (unsigned k = 0; k < 16u; k++)
        if (a3.Table[k] != 0377u || a4.Table[k] != 0377u)
            ones = 0;
    check(ones, "ND-100 3B and 4B: the table is read through read_list_word (M2IB)");
    c.x = 02100;
    memset(&a25, 0, sizeof a25);
    (void)mon_fetch_nd100_25B(&c, &a25);
    check(a25.Block[0] == 012u && a25.Block[1] == 0u,
          "ND-100 25B: the block is read through read_list_word (M2IC 4)");
}

/* Outputs after MON 33B go behind page table 2 (write_list_word), the program's own pages untouched. Measured on
 * lane 2 (2026-12-22): M2SGU 57B's five words (an array at a list address) and 262B's buffer (at X); M2IC 25B's block
 * (at X, read and written there); M2WB 7B's block (an area at X: 2222B there, 0 in the own pages) and 256B's text
 * (at A: "(P" there). */
static void test_out_alt(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== outputs after MON 33B ==\n");
    memset(&ctx, 0, sizeof ctx);
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    c.read_list_word = fake_alt_read;
    c.write_list_word = fake_alt_write;
    /* 57B: the list entry is behind page table 2 too (M2SGU: the list written to both tables alike; here only there) */
    MonArgs_57B a57;
    for (unsigned k = 0; k < 5u; k++)
        a57.Buff[k] = 011u + k;
    nd100_alt[01000] = 01100;
    c.a = 01000;
    mon_return_nd100_57B(&ctx, &c, &a57, MON_SUCCESS);
    check(
        nd100_alt[01100] == 011 && nd100_alt[01104] == 015 && nd100_mem[01100] == 0,
        "ND-100 57B: the five words go behind page table 2, at the list entry read there (M2SGU)");
    MonArgs_262B a262;
    memset(&a262, 0, sizeof a262);
    a262.Buffer[0] = 01;
    a262.Buffer[1] = 02;
    a262.Buffer_len = 24u;
    c.x = 02000;
    mon_return_nd100_262B(&ctx, &c, &a262, MON_SUCCESS);
    check(nd100_alt[02000] == 0402 && nd100_mem[02000] == 0,
          "ND-100 262B: the buffer goes behind page table 2 (M2SGU)");
    MonArgs_25B a25;
    memset(&a25, 0, sizeof a25);
    a25.Block[4] = 012;
    a25.Block[5] = 01;
    a25.Block_len = 10u;
    c.x = 02100;
    mon_return_nd100_25B(&ctx, &c, &a25, MON_SUCCESS);
    check(nd100_alt[02102] == 05001 && nd100_mem[02102] == 0,
          "ND-100 25B: the block goes behind page table 2 (M2IC 4)");
    MonArgs_256B a256;
    memset(&a256, 0, sizeof a256);
    a256.FileName[0] = '(';
    a256.FileName[1] = 'P';
    a256.FileName_len = 2u;
    c.a = 03100;
    mon_return_nd100_256B(&ctx, &c, &a256, MON_SUCCESS);
    check(nd100_alt[03100] == 024120 && nd100_mem[03100] == 0,
          "ND-100 256B: the text goes behind page table 2 (M2WB 4)");
    MonArea area;
    area.ctx = NULL;
    area.c = &c;
    area.addr = 02400;
    const uint8_t blk[2] = {04, 0222};
    mon_area_put(&area, blk, 2u);
    check(nd100_alt[02400] == 02222 && nd100_mem[02400] == 0,
          "ND-100 7B: an area goes behind page table 2 (M2WB 2)");
}

/* A host that gives read_list_word but no write_list_word (nd100x and sintranx today, nd-lang plan Question 40): an
 * output word written into the program's own pages that read_list_word does not then see is a word SINTRAN would
 * have written behind page table 2 (M183). That must not pass silently: the word is put back and the call stops by
 * name. Where both tables show the word (no MON 33B: the same pages), the write stands. */
static uint16_t fake_same_read(void *cpu, uint16_t a)
{
    (void)cpu;
    return nd100_mem[a];
}

static void test_out_no_writer(void)
{
    MonContext ctx;
    MonNd100 c;
    printf("== outputs with read_list_word and no write_list_word ==\n");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(nd100_alt, 0, sizeof nd100_alt);
    for (unsigned k = 0; k < 5u; k++)
    {
        nd100_mem[02100 + k] = 01000;
        nd100_alt[02100 + k] = 05000;
    }
    c.read_list_word = fake_alt_read;
    c.x = 02100;
    c.d = 2;
    const MonResult r = run_nd100(&ctx, &c, 025);
    check(r == MON_ERROR && ctx.halt_requested && ctx.halt_reason != NULL &&
              strstr(ctx.halt_reason, "page table 2") != NULL && nd100_mem[02102] == 01000,
          "ND-100 25B, the tables differ, no writer: stops by name, the own word put back (M183)");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    for (unsigned k = 0; k < 5u; k++)
        nd100_mem[02100 + k] = 01000;
    c.read_list_word = fake_same_read;
    c.x = 02100;
    c.d = 2;
    check(run_nd100(&ctx, &c, 025) == MON_SUCCESS && !ctx.halt_requested &&
              nd100_mem[02102] == 01001,
          "ND-100 25B, the same pages in both tables, no writer: written (M183)");
}

/* 336B IOMTY on the ND-100 as lane 2 answered (nd-lang probes MONIB, MONIC, MONID, SINTRAN III
 * VSX/500 L on nd100x, 2026-12-05, nd-lang docs/measurements/moncall-336b-nd100-2026-12-05.md):
 * A = a list of three addresses (function code, array length, array), D T X not read and kept.
 * Function 301B/303B: the skip return, A 0, the array's words 2-4 the device's definition; a device
 * not in the manual's list P+1 A 174B; length 0 P+1 A 354B; function 77B P+1 A 201B. */
static void iomty_case(MonNd100 *c, uint16_t func, uint16_t len, uint16_t device)
{
    nd100_init(c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_mem[04440] = 04421; nd100_mem[04441] = 04422; nd100_mem[04442] = 04434;
    nd100_mem[04421] = func; nd100_mem[04422] = len;
    nd100_mem[04434] = device; nd100_mem[04435] = 0; nd100_mem[04436] = 5; nd100_mem[04437] = 044;
    c->a = 04440; c->d = 1; c->t = 0113; c->x = 3;   /* S3-CONFIG-E01's call 5 (sintranx S48) */
}

static void test_336B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 336B IOMTY ==\n");
    iomty_case(&c, 0301, 1, 02210);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0
              && c.d == 1 && c.t == 0113 && c.x == 3 && nd100_mem[04434] == 02210
              && nd100_mem[04435] == 1 && nd100_mem[04436] == 02202 && nd100_mem[04437] == 0,
          "ND-100 336B 301B device 2210B, S3-CONFIG's call: skip, A 0, 2210B 1 2202B 0 (MONIC K)");
    iomty_case(&c, 0303, 4, 02211);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && c.skip == 1 && c.a == 0
              && nd100_mem[04435] == 1 && nd100_mem[04436] == 0 && nd100_mem[04437] == 0,
          "ND-100 336B 303B device 2211B: skip, A 0, 2211B 1 0 0 (MONID Z)");
    iomty_case(&c, 0301, 4, 02220);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && c.skip == 1 && nd100_mem[04435] == 0
              && nd100_mem[04436] == 0 && nd100_mem[04437] == 0,
          "ND-100 336B 301B device 2220B: skip, 2220B 0 0 0 (MONID M)");
    /* MONNA (nd-lang docs/measurements/moncall-336b-nd100-2026-12-05.md, section MONNA, 2026-12-11):
     * 2206B and 2207B are SCSI devices of the lane-2 pack (1 0 0), with 303B as with 301B; 2200B-2205B,
     * 2226B-2231B, 2236B and 2237B give 174B. */
    iomty_case(&c, 0303, 4, 02206);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0
              && c.d == 1 && c.t == 0113 && c.x == 3 && nd100_mem[04434] == 02206
              && nd100_mem[04435] == 1 && nd100_mem[04436] == 0 && nd100_mem[04437] == 0,
          "ND-100 336B 303B device 2206B, the four S3-CONFIG programs' call: skip, A 0, 2206B 1 0 0 (MONNA G)");
    iomty_case(&c, 0301, 4, 02207);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0
              && nd100_mem[04435] == 1 && nd100_mem[04436] == 0 && nd100_mem[04437] == 0,
          "ND-100 336B 301B device 2207B: skip, A 0, 2207B 1 0 0 (MONNA V)");
    {
        static const uint16_t no_dev[] = {02200, 02201, 02202, 02203, 02204, 02205,
                                          02226, 02227, 02230, 02231, 02236, 02237};
        int ok = 1;
        for (size_t i = 0; i < sizeof no_dev / sizeof no_dev[0]; i++) {
            iomty_case(&c, 0303, 4, no_dev[i]);
            ok &= run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0
                  && c.a == 0174 && nd100_mem[04435] == 0 && nd100_mem[04436] == 5 && nd100_mem[04437] == 044;
            iomty_case(&c, 0301, 4, no_dev[i]);
            ok &= run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0
                  && c.a == 0174 && nd100_mem[04435] == 0 && nd100_mem[04436] == 5 && nd100_mem[04437] == 044;
        }
        check(ok, "ND-100 336B 301B and 303B, devices 2200B-2205B, 2226B-2231B, 2236B, 2237B: P+1, A 174B, "
                  "array kept (MONNA A-F, I-T, W and the five after it)");
    }
    {
        /* MONID (2026-12-05): every device number of the manual's list, with the lane-2 pack's definition, words 2-4
         * (the values of the 336B YAML, emulation.updates_2026_12_05; tested one by one only for three of them until
         * 2026-12-27) */
        static const uint16_t def[][4] = {
            {0560, 1, 0, 0},  {01111, 1, 0, 0}, {01224, 0, 0, 0}, {01231, 0, 0, 0}, {02210, 1, 02202, 0},
            {02211, 1, 0, 0}, {02212, 1, 0, 0}, {02213, 1, 0, 0}, {02214, 1, 0, 0}, {02215, 1, 0, 0},
            {02216, 1, 0, 0}, {02217, 1, 0, 0}, {02220, 0, 0, 0}, {02221, 0, 0, 0}, {02222, 0, 0, 0},
            {02223, 0, 0, 0}, {02224, 0, 0, 0}, {02225, 0, 0, 0}, {02232, 1, 0, 0}, {02233, 1, 0, 0},
            {02234, 0, 0, 0}, {02235, 0, 0, 0}};
        int ok = 1;
        for (size_t i = 0; i < sizeof def / sizeof def[0]; i++) {
            iomty_case(&c, 0301, 4, def[i][0]);
            ok &= run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0 &&
                  c.d == 1 && c.t == 0113 && c.x == 3 && nd100_mem[04434] == def[i][0] &&
                  nd100_mem[04435] == def[i][1] && nd100_mem[04436] == def[i][2] && nd100_mem[04437] == def[i][3];
        }
        check(ok, "ND-100 336B 301B, every device of the manual's list: skip, A 0, the pack's definition (MONID)");
    }
    iomty_case(&c, 0303, 4, 02210);
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 0 &&
              nd100_mem[04435] == 1 && nd100_mem[04436] == 02202 && nd100_mem[04437] == 0,
          "ND-100 336B 303B device 2210B: as 301B (MONID)");
    iomty_case(&c, 0303, 4, 07);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0174 &&
              nd100_mem[04435] == 0 && nd100_mem[04436] == 5 && nd100_mem[04437] == 044,
          "ND-100 336B 303B device 7: P+1, A 174B, array kept (MONID)");
    iomty_case(&c, 0301, 4, 07);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0174
              && c.d == 1 && c.t == 0113 && c.x == 3 && nd100_mem[04435] == 0 && nd100_mem[04436] == 5,
          "ND-100 336B 301B device 7: P+1, A 174B, array kept (MONID W)");
    iomty_case(&c, 0301, 0, 02210);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0354
              && nd100_mem[04436] == 5,
          "ND-100 336B 301B length 0: P+1, A 354B, array kept (MONIB E)");
    iomty_case(&c, 077, 4, 02210);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0201,
          "ND-100 336B function 77B: P+1, A 201B (MONIA 6)");
    /* Function 12B (set/reset 8-bit unmodified I/O), the call COS-CONN-TO-E02 makes (its words
     * 130542B-130623B: length 2, array 0 and the routine's argument, D=1). Lane 2, probe MONIF
     * (nd-lang docs/measurements/d100-copy-connect-to-2026-12-09.md section "Results"), on the
     * console, a line with 7-bit characters: every case P+1 with 356B NOT 8 BITS CHARACTER LENGTH,
     * D T X and the array kept; length 0 or 1 gave 354B. */
    iomty_case(&c, 012, 2, 0);
    nd100_mem[04435] = 0;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0356
              && c.d == 1 && c.t == 0113 && c.x == 3 && nd100_mem[04434] == 0 && nd100_mem[04435] == 0
              && nd100_mem[04436] == 5,
          "ND-100 336B 12B [0, 0] on a 7-bit line: P+1, A 356B, array kept (MONIF A)");
    iomty_case(&c, 012, 2, 1);
    nd100_mem[04435] = 1;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0356
              && nd100_mem[04434] == 1 && nd100_mem[04435] == 1,
          "ND-100 336B 12B [1, 1] on a 7-bit line: P+1, A 356B (MONIF D)");
    iomty_case(&c, 012, 2, 07);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.a == 0356,
          "ND-100 336B 12B [7, 0] on a 7-bit line: P+1, A 356B (MONIF I)");
    iomty_case(&c, 012, 1, 0);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0354,
          "ND-100 336B 12B length 1: P+1, A 354B (MONIF F)");
    mon_terminal_state_get(1)->tinfo |= TERM_TINFO_8BIT;
    iomty_case(&c, 012, 2, 0);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "336B") != NULL,
          "ND-100 336B 12B on a line with 8-bit characters (not measured): stopped by name");
    mon_terminal_state_get(1)->tinfo &= (uint16_t)~TERM_TINFO_8BIT;
    /* Functions 100B and 2B, the calls OWS-MAIN-A01 (100B, length 24B, array 1 106B, D=24B X=2) and
     * TCPIP-MONITOR (2B, length 2, array 0 0, D=1 T=1 X=0) stop at. Lane 2, probe MONNB (nd-lang
     * docs/measurements/moncall-336b-nd100-2026-12-05.md, section MONNB, 2026-12-11), the console: the
     * skip return with A as loaded (the list's address), D T X kept. 100B of 106B (character length,
     * parity): word 3 = 2, then memory, image, save each 1 1 (7-bit, even parity), the rest kept;
     * length 5 P+1 354B; function 3 asked for P+1 201B; device 7 P+1 240B. 2B: the array kept. */
    iomty_case(&c, 0100, 024, 1);
    nd100_mem[04435] = 0106;
    for (int i = 9; i < 024; i++) nd100_mem[04434 + i] = 07777;   /* words 10-24B; words 5-7 are the test's list */
    c.d = 024; c.t = 0; c.x = 2;
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 04440
              && c.d == 024 && c.x == 2 && nd100_mem[04434] == 1 && nd100_mem[04435] == 0106
              && nd100_mem[04436] == 2 && nd100_mem[04437] == 1 && nd100_mem[04440] == 1
              && nd100_mem[04441] == 1 && nd100_mem[04442] == 1 && nd100_mem[04443] == 1
              && nd100_mem[04444] == 1 && nd100_mem[04445] == 07777,
          "ND-100 336B 100B of 106B on device 1, OWS-MAIN-A01's call: skip, A kept, 2 1 1 1 1 1 1 (MONNB A)");
    iomty_case(&c, 0100, 024, 0);
    nd100_mem[04435] = 0106;
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && c.skip == 1 && c.a == 04440 && nd100_mem[04434] == 0
              && nd100_mem[04436] == 2 && nd100_mem[04443] == 1,
          "ND-100 336B 100B of 106B on device 0: as device 1 (MONNB E)");
    iomty_case(&c, 0100, 5, 1);
    nd100_mem[04435] = 0106;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0354
              && nd100_mem[04436] == 5,
          "ND-100 336B 100B of 106B, length 5: P+1, A 354B, array kept (MONNB F)");
    iomty_case(&c, 0100, 024, 1);
    nd100_mem[04435] = 3;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0201,
          "ND-100 336B 100B of function 3: P+1, A 201B (MONNB G)");
    iomty_case(&c, 0100, 024, 7);
    nd100_mem[04435] = 0106;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0240,
          "ND-100 336B 100B on device 7: P+1, A 240B (MONNB H)");
    iomty_case(&c, 0100, 024, 1);
    nd100_mem[04435] = 0101;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "336B") != NULL,
          "ND-100 336B 100B of 101B (terminal type, not kept in ndmonlib): stopped by name");
    iomty_case(&c, 02, 2, 0);
    nd100_mem[04435] = 0;
    c.d = 1; c.t = 1; c.x = 0;
    check(run_nd100(&ctx, &c, 0336) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 04440
              && c.d == 1 && c.t == 1 && c.x == 0 && nd100_mem[04434] == 0 && nd100_mem[04435] == 0
              && nd100_mem[04436] == 5,
          "ND-100 336B 2B device 0 mode 0, TCPIP-MONITOR's call: skip, A kept, array kept (MONNB I, R)");
    iomty_case(&c, 02, 1, 0);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0354,
          "ND-100 336B 2B length 1: P+1, A 354B (MONNB P)");
    iomty_case(&c, 02, 2, 0);
    nd100_mem[04435] = 1;
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "336B") != NULL,
          "ND-100 336B 2B mode 1 (upper case on device 0 reads, not built): stopped by name");
    iomty_case(&c, 0300, 4, 02210);
    check(run_nd100(&ctx, &c, 0336) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "336B") != NULL,
          "ND-100 336B function 300B (not measured): stopped by name");
}

/* 343B CONFG on the ND-100 as lane 2 answered user SYSTEM (nd-lang probe MONIE, SINTRAN III
 * VSX/500 L on nd100x, 2026-12-05, nd-lang docs/measurements/moncall-336b-nd100-2026-12-05.md):
 * A = a list of the addresses of the function, the index, the subindex and the value. A known value:
 * the skip return, A as loaded, the value written. Function 1 index 0: P+1 A 201B; index 56B and
 * above: P+1 A 3201B; the value word kept on an error. */
static void confg_case(MonNd100 *c, uint16_t func, uint16_t index)
{
    nd100_init(c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_mem[04462] = 04456; nd100_mem[04463] = 04457; nd100_mem[04464] = 04460; nd100_mem[04465] = 04461;
    nd100_mem[04456] = func; nd100_mem[04457] = index; nd100_mem[04460] = 0; nd100_mem[04461] = 0123456;
    c->a = 04462; c->x = 04470;   /* S3-CONFIG-E01's call 16 (sintranx S48) */
}

/* Each test_343B_<variant> is one row of variants: in 343B_Configuration.yaml. */
static void confg_case_sub(MonNd100 *c, uint16_t func, uint16_t index, uint16_t sub, uint16_t value)
{
    confg_case(c, func, index);
    nd100_mem[04460] = sub;
    nd100_mem[04461] = value;
}

/* MONMA as user RT on lane 2 (2026-12-11, nd-lang docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md):
 * 25B for every function the index allows, but function 2 of 51B (the one user function); 201B and
 * 3201B as for SYSTEM before that. */
static void test_343B_nd100_other_user(void)
{
    MonContext ctx; MonNd100 c;
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "RT");
    confg_case(&c, 2, 1);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 025 &&
              nd100_mem[04461] == 0123456, "ND-100 343B function 2 index 1 by user RT: P+1, A 25B, value kept (MONMA)");
    confg_case(&c, 5, 020);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 025,
          "ND-100 343B function 5 index 20B by user RT: 25B before the live count (MONMA)");
    confg_case(&c, 3, 015);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 025,
          "ND-100 343B function 3 index 15B by user RT: 25B, nothing written (MONMA)");
    confg_case(&c, 1, 0);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 0201,
          "ND-100 343B function 1 index 0 by user RT: 201B (MONMA)");
    confg_case(&c, 2, 051);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && c.skip == 1 && nd100_mem[04461] == 04100,
          "ND-100 343B function 2 index 51B by user RT: the user function, 4100B (MONMA)");
    confg_case(&c, 2, 056);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && c.a == 03201,
          "ND-100 343B index 56B by user RT: 3201B (MONMA)");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");   /* MONIE ran as SYSTEM */
}

/* Functions 0 and 7 (MONMA as SYSTEM): 201B below index 56B, 3201B from it. */
static void test_343B_nd100_f0_above_6(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 0, 1);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 0201,
          "ND-100 343B function 0 index 1: 201B (MONMA)");
    confg_case(&c, 7, 057);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 7 index 57B: 3201B (MONMA)");
}

/* Function 6 (MONMA as SYSTEM): 201B where the index has no special function, 3201B for 42B and 47B
 * with subindex 0; another subindex was not measured. */
static void test_343B_nd100_f6(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 6, 1);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 0201,
          "ND-100 343B function 6 index 1: 201B (MONMA)");
    confg_case(&c, 6, 047);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 6 index 47B subindex 0: 3201B (MONMA)");
    /* MONMW as SYSTEM (2026-12-11, nd-lang docs/measurements/moncall-343b-f6-hdlc-nd100-2026-12-11.md
     * section 3): DELOGNO over LPDESC gives 5 and 15B, 3201B for subindex 3. */
    confg_case_sub(&c, 6, 047, 1, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 04462 &&
              nd100_mem[04461] == 05, "ND-100 343B function 6 index 47B subindex 1: skip, 5 (MONMW)");
    confg_case_sub(&c, 6, 047, 2, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 015,
          "ND-100 343B function 6 index 47B subindex 2: 15B (MONMW)");
    confg_case_sub(&c, 6, 047, 3, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201 &&
              nd100_mem[04461] == 0123456, "ND-100 343B function 6 index 47B subindex 3: 3201B (MONMW)");
}

/* Function 6 of 42B (HDLC TYPE, DELOGNO over HDDESC in RP-P2-CONFG.NPL), nd-lang probes MONMT and MONMU on
 * lane 2 (2026-12-11, nd-lang docs/measurements/moncall-343b-f6-hdlc-nd100-2026-12-11.md): as SYSTEM the skip
 * return with the logical device number of the element in the value word for subindexes 1-14B, A and X as
 * loaded, D and T 0 as loaded; 15B gives P+1 A 3201B, the value kept. As user RT P+1 A 25B for every
 * subindex 1-15B, the value kept. */
static void test_343B_nd100_f6_hdlc(void)
{
    static const uint16_t lnum[014] = {01360, 01362, 01364, 01366, 01370, 01372,
                                       0700, 0702, 0704, 0706, 0710, 0712};
    MonContext ctx; MonNd100 c;
    for (uint16_t sub = 1; sub <= 014; sub++) {
        confg_case_sub(&c, 6, 042, sub, 0123456);
        check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
                  c.a == 04462 && c.x == 04470 && nd100_mem[04461] == lnum[sub - 1],
              "ND-100 343B function 6 index 42B subindex 1-14B: skip, the logical device number (MONMU)");
    }
    confg_case_sub(&c, 6, 042, 015, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201 &&
              nd100_mem[04461] == 0123456, "ND-100 343B function 6 index 42B subindex 15B: 3201B (MONMT, MONMU)");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "RT");
    confg_case_sub(&c, 6, 042, 1, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 025 &&
              nd100_mem[04461] == 0123456, "ND-100 343B function 6 index 42B subindex 1 by user RT: 25B (MONMU)");
    confg_case_sub(&c, 6, 042, 015, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 025,
          "ND-100 343B function 6 index 42B subindex 15B by user RT: 25B before the subindex check (MONMU)");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
}

/* A subindex: the plain entries ignore it (MONMB subindex 5), the descriptor entries read an element
 * (MONMB, MONMD), the arrays stop by name. */
static void test_343B_nd100_subindex(void)
{
    MonContext ctx; MonNd100 c;
    confg_case_sub(&c, 2, 1, 5, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 0100,
          "ND-100 343B function 2 index 1 subindex 5: 100B as with subindex 0 (MONMB)");
    confg_case_sub(&c, 2, 040, 013, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 0100014,
          "ND-100 343B function 2 index 40B subindex 13B: 100014B (MONMB, MONMD)");
    confg_case_sub(&c, 1, 053, 3, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && c.skip == 1 && nd100_mem[04461] == 01400,
          "ND-100 343B function 1 index 53B subindex 3: 1400B (MONMB)");
    confg_case_sub(&c, 2, 042, 7, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 1,
          "ND-100 343B function 2 index 42B subindex 7: 1 (MONMD)");
    confg_case_sub(&c, 2, 052, 7, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 0176000,
          "ND-100 343B function 2 index 52B subindex 7: 176000B (MONMD)");
    confg_case_sub(&c, 2, 052, 010, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 2 index 52B subindex 10B: 3201B (MONMD)");
    confg_case_sub(&c, 1, 047, 3, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 1 index 47B subindex 3: 3201B (MONMB)");
    /* Subindexes 14B-32B (MONMV as SYSTEM, 2026-12-11, nd-lang
     * docs/measurements/moncall-343b-f6-hdlc-nd100-2026-12-11.md section 2): 42B ends at 14B, 46B at 20B,
     * 53B at 30B; above that 3201B. The skip return keeps A as loaded. */
    confg_case_sub(&c, 1, 046, 014, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 &&
              c.a == 04462 && nd100_mem[04461] == 0, "ND-100 343B function 1 index 46B subindex 14B: 0 (MONMV)");
    confg_case_sub(&c, 2, 046, 020, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 0,
          "ND-100 343B function 2 index 46B subindex 20B: 0 (MONMV)");
    confg_case_sub(&c, 1, 046, 021, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 1 index 46B subindex 21B: 3201B (MONMV)");
    confg_case_sub(&c, 1, 042, 014, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 1,
          "ND-100 343B function 1 index 42B subindex 14B: 1 (MONMV)");
    confg_case_sub(&c, 2, 042, 014, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 0,
          "ND-100 343B function 2 index 42B subindex 14B: 0 (MONMV; S3-CONFIG's next call)");
    confg_case_sub(&c, 2, 042, 015, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 2 index 42B subindex 15B: 3201B (MONMV)");
    confg_case_sub(&c, 1, 053, 014, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 012,
          "ND-100 343B function 1 index 53B subindex 14B: 12B (MONMV)");
    confg_case_sub(&c, 2, 053, 030, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 02,
          "ND-100 343B function 2 index 53B subindex 30B: 2 (MONMV)");
    confg_case_sub(&c, 2, 053, 031, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 2 index 53B subindex 31B: 3201B (MONMV)");
    confg_case_sub(&c, 2, 036, 1, 0123456);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && ctx.halt_requested,
          "ND-100 343B function 2 index 36B subindex 1 (an array): stopped by name");
}

static void test_343B_nd100_f2(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 2, 1);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 04462
              && nd100_mem[04461] == 0100,
          "ND-100 343B function 2 index 1, S3-CONFIG's call: skip, A kept, value 100B (MONIE)");
    confg_case(&c, 2, 036);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && c.skip == 0 && c.a == 03201,
          "ND-100 343B function 2 index 36B subindex 0: P+1, A 3201B (MONIE)");
    confg_case(&c, 2, 7);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && c.skip == 1 && nd100_mem[04461] == 042,
          "ND-100 343B function 2 index 7 (baks in use, MXTBPROGS): 42B (MONIE)");
    confg_case(&c, 2, 030);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && c.skip == 1 && nd100_mem[04461] == 060,
          "ND-100 343B function 2 index 30B (open files, VOPFI): 60B (MONIE)");
}

static void test_343B_nd100_f4(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 4, 021);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && c.skip == 1 && nd100_mem[04461] == 01625,
          "ND-100 343B function 4 index 21B: value 1625B (MONIE)");
}

static void test_343B_nd100_f1(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 1, 0);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0201
              && nd100_mem[04461] == 0123456,
          "ND-100 343B function 1 index 0: P+1, A 201B, value kept (MONIE)");
}

static void test_343B_nd100_index_56b_up(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 2, 056);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && c.skip == 0 && c.a == 03201,
          "ND-100 343B index 56B: P+1, A 3201B (MONIE)");
}

/* Function 3 (MONMA as SYSTEM, value 123456B): 174B above the maximum, 3201B for a descriptor with
 * subindex 0; a value that would be written stops by name (no save area here). */
static void test_343B_nd100_f3(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 3, 1);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.skip == 0 && c.a == 0174 &&
              nd100_mem[04461] == 0123456, "ND-100 343B function 3 index 1 value 123456B: P+1, A 174B (MONMA)");
    confg_case(&c, 3, 053);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 03201,
          "ND-100 343B function 3 index 53B subindex 0: 3201B (MONMA)");
    confg_case(&c, 3, 0);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && !ctx.halt_requested && c.a == 0201,
          "ND-100 343B function 3 index 0: 201B (MONMA)");
    confg_case_sub(&c, 3, 1, 0, 050);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "343B") != NULL,
          "ND-100 343B function 3 index 1 value 50B (a write): stopped by name");
    confg_case(&c, 3, 015);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && ctx.halt_requested,
          "ND-100 343B function 3 index 15B (on/off, a write): stopped by name");
}

static void test_343B_nd100_live_count(void)
{
    MonContext ctx; MonNd100 c;
    confg_case(&c, 5, 020);
    check(run_nd100(&ctx, &c, 0343) == MON_ERROR && ctx.halt_requested,
          "ND-100 343B function 5 index 20B (free user RT programs, counted live): stopped by name");
}

/* Function 2 index 22B, TERCNT (RP-P2-CONFG.NPL): the terminals in the timer table, made from the
 * system's terminal list; lane 2's list (40 terminals and 10 TADs) gave 50B (MONIE). */
static void test_343B_nd100_terminals(void)
{
    MonContext ctx; MonNd100 c;
    char why[160];
    check(mon_system_set_terminals(NULL, 0, why, sizeof why) == 0, "the lane-2 terminal list");
    confg_case(&c, 2, 022);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && !ctx.halt_requested && c.skip == 1 && c.a == 04462 &&
              nd100_mem[04461] == 050,
          "ND-100 343B function 2 index 22B with the lane-2 list: skip, value 50B (MONIE)");
    static const uint16_t three[] = { 1, 044, 045, 01400 };
    check(mon_system_set_terminals(three, 4, why, sizeof why) == 0, "a list of three terminals and a TAD");
    confg_case(&c, 2, 022);
    check(run_nd100(&ctx, &c, 0343) == MON_SUCCESS && nd100_mem[04461] == 3,
          "ND-100 343B function 2 index 22B: the terminals of the list, the TAD not counted");
    (void)mon_system_set_terminals(NULL, 0, why, sizeof why);
}

static void test_343B(void)
{
    printf("== 343B CONFG ==\n");
    MonSession *ses = mon_session();
    char saved_user[sizeof ses->user];
    memcpy(saved_user, ses->user, sizeof saved_user);
    test_343B_nd100_other_user();   /* leaves the user SYSTEM */
    test_343B_nd100_f2();
    test_343B_nd100_f4();
    test_343B_nd100_f1();
    test_343B_nd100_index_56b_up();
    test_343B_nd100_f3();
    test_343B_nd100_live_count();
    test_343B_nd100_terminals();
    test_343B_nd100_f0_above_6();
    test_343B_nd100_f6();
    test_343B_nd100_f6_hdlc();
    test_343B_nd100_subindex();
    memcpy(ses->user, saved_user, sizeof saved_user);
}

/* One ND-500 call of 513B or 512B with n INTEGER parameters at 0x600, 0x604, ...: p[0] the XMSG
 * function, the others preset by the caller; the function value comes back in last_i1. */
static MonResult xm500(MonContext *ctx, uint32_t mon, uint32_t n, const uint32_t *p)
{
    mock_init_ctx(ctx);
    ctx->mon_number = mon;
    ctx->arg_count = n;
    ctx->set_i1 = mock_set_i1;
    last_i1 = 0xDEADBEEFu;
    for (uint32_t i = 0; i < n; i++) {
        ctx->arg_addresses[i] = 0x600u + 4u * i;
        mock_write_word(NULL, 0x600u + 4u * i, p[i]);
    }
    return run_nd500(ctx);
}
static uint32_t p500(uint32_t i) { return mock_read_word(NULL, 0x600u + 4u * i); }

/* 513B and 512B, the ND-500 doors to XMSG, as nd-lang probe G513A measured on lane 2 (direct
 * monitor calls, six INTEGER parameters, nd-lang docs/measurements/xmsg-nd500-door-2026-12-05.md):
 * the function value is T widened to 32 bits; what is written back is X5RET's (MP-P2-N500.NPL)
 * through XMRETMASK, bit n = parameter n+1; 512B answers as 513B. */
static void test_513B(void)
{
    MonContext ctx;
    printf("== 513B XMSGCallB, 512B XMSGCallA ==\n");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    const uint32_t keep[6] = {0, 0, 0157, 0336, 0515, 0674};
    uint32_t p[6];
    memcpy(p, keep, sizeof p);
    p[0] = 0;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == 010214u && p500(2) == 006707u
              && p500(3) == mon_xmsg_system_starts() && p500(4) == 0515u && p500(5) == 0674u,
          "ND-500 513B XFDUM: value 1, p2 A 10214B, p3 D 6707B, p4 X, p5 p6 kept (G513A 1)");
    memcpy(p, keep, sizeof p);
    p[0] = 012;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) != 0u && p500(2) == 0157u
              && p500(3) == 0336u,
          "ND-500 513B XFOPN: value 1, p2 the port, p3 p4 kept (G513A 2)");
    const uint32_t port1 = p500(1);
    memcpy(p, keep, sizeof p);
    p[0] = 2; p[1] = 020;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == 020u && p500(2) == 0161610u
              && p500(3) == 0336u && p500(5) == 0674u,
          "ND-500 513B XFGET 20B: value 1, p3 the message id, p2 p4 p6 kept (G513A 3)");
    const uint32_t msg1 = p500(2);
    memcpy(p, keep, sizeof p);
    p[0] = 027; p[1] = port1;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && (p500(2) >> 16) == 100u
              && ((p500(2) & 0xFFFFu) >> 7) == port1 && p500(3) == 0336u,
          "ND-500 513B XFP2M: value 1, p3 system << 16 | the low word, p4 kept (G513A 4)");
    /* Three parameters, fewer than A5XMSG reads (X from p4), as OCHAT makes XFGET: probe G513B on
     * lane 2 (sintranx src/docs/measurements-xmsg-513b-three-2026-12-05.md) answered XFGET, XFREL and
     * XFP2M as with six. With two, the answer came from what the caller had left in its argument
     * list (G513B 6), so it stops by name. */
    {
        uint32_t three[3] = {2, 0310, 0157};
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1 && p500(1) == 0310u
                  && p500(2) != 0157u && p500(2) != msg1,
              "ND-500 513B XFGET 310B with three parameters: value 1, p3 the message id (G513B 2)");
        const uint32_t msg3 = p500(2);
        three[0] = 3; three[1] = msg3; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1 && p500(1) == msg3 && p500(2) == 0157u,
              "ND-500 513B XFREL with three parameters: value 1, nothing written (G513B 4)");
        three[0] = 027; three[1] = port1; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1 && (p500(2) >> 16) == 100u,
              "ND-500 513B XFP2M with three parameters: value 1, p3 the magic number (G513B 5)");
        const uint32_t magic1 = p500(2);
        /* XFSCM with three parameters (the function, the message, the port), as XMP-500-B02 XMPFSCM
         * makes it: nd-lang probe G513E on lane 2 answered it as with six - value 1, nothing written,
         * the message current (3, 4); a released message -13 XEBFC (7); message 0 -6 XEIBP (11). */
        three[0] = 2; three[1] = 0310; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFGET 310B, three (G513E 2)");
        uint32_t msge = p500(2);
        three[0] = 010; three[1] = msge; three[2] = port1;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                  && p500(1) == msge && p500(2) == port1,
              "ND-500 513B XFSCM with three parameters: value 1, nothing written (G513E 3)");
        /* XFRCV with XFWTF (function word 100015B), six parameters, a message queued: as with no
         * option (nd-lang probe G513F 6 = 11): value the type, p3 A, p4 the message, p5 X, p6 T. */
        memcpy(p, keep, sizeof p);
        p[0] = 014; p[1] = magic1; p[2] = port1;
        check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFSND to the own port (G513F 5)");
        memcpy(p, keep, sizeof p);
        p[0] = 0100015; p[1] = port1;
        check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                  && p500(2) == mon_xmsg_hashed_magic(magic1) && p500(3) == msge && p500(4) == 0u && p500(5) == 1u,
              "ND-500 513B XFRCV 100015B, a message queued: value 1, p3 A, p4 the message, p5 X, p6 T (G513F 6)");
        memcpy(p, keep, sizeof p);
        p[0] = 0100015; p[1] = port1;
        check(xm500(&ctx, 0513, 6, p) == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "run library") != NULL,
              "ND-500 513B XFRCV 100015B on an empty port with no run library to make the wait: stopped by name");
        /* XFREA with bit 15 (100006B), four parameters: as XFREA 6 (nd-lang probe G513G 7) */
        {
            uint32_t four[4] = {0100006, 2, 0, 0};
            check(xm500(&ctx, 0513, 4, four) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1,
                  "ND-500 513B XFREA 100006B, four parameters: value 1 (G513G 7)");
        }
        /* XFREL with bit 15 (100003B), three parameters, as XMP-500-B02 XMPOPNM: as XFREL 3 (nd-lang
         * probe G513H on lane 2) - of -1 value 1, again -11 (XENDM), nothing written (4, 5) */
        three[0] = 0100003; three[1] = 0xFFFFFFFFu; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                  && p500(1) == 0xFFFFFFFFu && p500(2) == 0157u,
              "ND-500 513B XFREL 100003B of -1, three: value 1, nothing written (G513H 4)");
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFF5u,
              "ND-500 513B XFREL 100003B of -1 again: value -11 (XENDM) (G513H 5)");
        three[0] = 2; three[1] = 0310; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFGET 310B, three (G513H 6)");
        const uint32_t msgh = p500(2);
        three[0] = 0100003; three[1] = msgh; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1,
              "ND-500 513B XFREL 100003B of an id, three: value 1 (G513H 7)");
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFF3u,
              "ND-500 513B XFREL 100003B of the same id again: value -13 (XEBFC) (G513H 8)");
        three[0] = 2; three[1] = 0310; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFGET 310B, three");
        msge = p500(2);
        /* XFREL with two parameters (the function, the message), as XMP-500-B02 XMPOPNM makes it in
         * XECHO.DOM: as with three (nd-lang probe G513I on lane 2: 100003B -1 1 then XENDM, 3 of an id
         * 1 then XEBFC) */
        {
            three[0] = 010; three[1] = msge; three[2] = port1;
            check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFSCM (G513I 3)");
            const uint32_t rel2[2] = {0100003, 0xFFFFFFFFu};
            check(xm500(&ctx, 0513, 2, rel2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1,
                  "ND-500 513B XFREL 100003B of -1 with two parameters: value 1 (G513I 4)");
            check(xm500(&ctx, 0513, 2, rel2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFF5u,
                  "ND-500 513B XFREL 100003B of -1 with two parameters again: value -11 (XENDM) (G513I 5)");
            three[0] = 2; three[1] = 0310; three[2] = 0157;
            check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFGET (G513I 6)");
            const uint32_t id2[2] = {3, p500(2)};
            check(xm500(&ctx, 0513, 2, id2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1,
                  "ND-500 513B XFREL 3 of an id with two parameters: value 1 (G513I 7)");
            check(xm500(&ctx, 0513, 2, id2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFF3u,
                  "ND-500 513B XFREL 3 of the same id again: value -13 (XEBFC) (G513I 8)");
            three[0] = 2; three[1] = 0310; three[2] = 0157;
            check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFGET");
            msge = p500(2);
        }
        /* XFCLS with two parameters (the function, the port), as XMP-500-B02 XMPFCLS makes it in
         * XPING.DOM: as with three and six (nd-lang probe G513J on lane 2: of an open port value 1,
         * again -22 (XEIPN), p2 not written; a port never opened -22) */
        {
            uint32_t op[6] = {012, 0, 0157, 0336, 0515, 0674};
            check(xm500(&ctx, 0513, 6, op) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFOPN (G513J 1)");
            const uint32_t cls2[2] = {013, p500(1)};
            check(xm500(&ctx, 0513, 2, cls2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                      && p500(1) == cls2[1],
                  "ND-500 513B XFCLS of an open port with two parameters: value 1, p2 kept (G513J 2)");
            check(xm500(&ctx, 0513, 2, cls2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFEAu
                      && p500(1) == cls2[1],
                  "ND-500 513B XFCLS of the same port again: value -22 (XEIPN) (G513J 3)");
            const uint32_t never2[2] = {013, 077};
            check(xm500(&ctx, 0513, 2, never2) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFEAu,
                  "ND-500 513B XFCLS of port 77B, never opened, two parameters: value -22 (XEIPN) (G513J 11)");
        }
        /* XFM2P (26B) with five and six parameters, as nd-lang's OCHATSV makes it after XFP2M (nd-lang
         * probe G513K on lane 2, system 100): a local open port value 1, p3 A the port, p4 D the system,
         * p5 X -2 (sign-extended: X5RET RFM2P 142720B, AD SH -20); another system value 1, A the low
         * word >> 7, D that system, X -1; magic 0 value 3, A 0, D 0, X -1; p6 never written; the
         * magic of a closed port -19 (XEIMA), nothing written */
        {
            uint32_t op[6] = {012, 0, 0157, 0336, 0515, 0674};
            check(xm500(&ctx, 0513, 6, op) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFOPN (G513K 1)");
            const uint32_t mport = p500(1);
            const uint32_t p2m3[3] = {027, mport, 0};
            check(xm500(&ctx, 0513, 3, p2m3) == MON_SUCCESS && last_i1 == 1 && (p500(2) >> 16) == 0144u,
                  "ND-500 513B XFP2M, three: value 1, p3 the magic (G513K 2)");
            const uint32_t mg = p500(2);
            const uint32_t m2p5[5] = {026, mg, mg, 0333, 0444};
            check(xm500(&ctx, 0513, 5, m2p5) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                      && p500(1) == mg && p500(2) == mport && p500(3) == 0144u && p500(4) == 0xFFFFFFFEu,
                  "ND-500 513B XFM2P of a local port, five: value 1, p3 the port, p4 100, p5 -2 (G513K 3)");
            const uint32_t m2p6[6] = {026, mg, mg, 0333, 0444, 0555};
            check(xm500(&ctx, 0513, 6, m2p6) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                      && p500(2) == mport && p500(3) == 0144u && p500(4) == 0xFFFFFFFEu && p500(5) == 0555u,
                  "ND-500 513B XFM2P, six: as five, p6 not written (G513K 4)");
            const uint32_t m2p0x[5] = {026, mg, 0, 0333, 0444};
            check(xm500(&ctx, 0513, 5, m2p0x) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                      && p500(2) == mport && p500(4) == 0xFFFFFFFEu,
                  "ND-500 513B XFM2P with p3 0: the same, X is not read (G513K 5)");
            const uint32_t m2pr[5] = {026, mg + 0x10000u, mg + 0x10000u, 0333, 0444};
            check(xm500(&ctx, 0513, 5, m2pr) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 1
                      && p500(2) == ((mg & 0xFFFFu) >> 7) && p500(3) == 0145u && p500(4) == 0xFFFFFFFFu,
                  "ND-500 513B XFM2P of system 101: value 1, A low >> 7, D 101, X -1 (G513K 6)");
            const uint32_t m2pz[5] = {026, 0, 0, 0333, 0444};
            check(xm500(&ctx, 0513, 5, m2pz) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 3
                      && p500(2) == 0u && p500(3) == 0u && p500(4) == 0xFFFFFFFFu,
                  "ND-500 513B XFM2P of 0: value 3, A 0, D 0, X -1 (G513K 7)");
            const uint32_t cls[2] = {013, mport};
            check(xm500(&ctx, 0513, 2, cls) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFCLS (G513K 8)");
            check(xm500(&ctx, 0513, 5, m2p5) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFEDu
                      && p500(2) == mg && p500(3) == 0333u && p500(4) == 0444u,
                  "ND-500 513B XFM2P of a closed port: value -19 (XEIMA), nothing written (G513K 9)");
        }
        three[0] = 3; three[1] = msge; three[2] = 0157;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFREL of it, three");
        three[0] = 010; three[1] = msge; three[2] = port1;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFF3u
                  && p500(1) == msge && p500(2) == port1,
              "ND-500 513B XFSCM of a released message, three: value -13 (XEBFC), nothing written (G513E 7)");
        three[0] = 010; three[1] = 0; three[2] = port1;
        check(xm500(&ctx, 0513, 3, three) == MON_SUCCESS && !ctx.halt_requested && last_i1 == 0xFFFFFFFAu,
              "ND-500 513B XFSCM of message 0, three: value -6 (XEIBP) (G513E 11)");
        const uint32_t two2[2] = {2, 020};
        check(xm500(&ctx, 0513, 2, two2) == MON_ERROR && ctx.halt_requested,
              "ND-500 513B XFGET with two parameters: stopped by name (G513B 6 wrote a parameter not passed)");
    }
    memcpy(p, keep, sizeof p);
    p[0] = 012;
    check(xm500(&ctx, 0512, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) != 0u && p500(1) != port1,
          "ND-500 512B XFOPN: as 513B, another port (G513A 5)");
    const uint32_t port2 = p500(1);
    memcpy(p, keep, sizeof p);
    p[0] = 010; p[1] = msg1; p[2] = port1;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == msg1 && p500(2) == port1
              && p500(3) == 0336u,
          "ND-500 513B XFSCM: value 1, nothing written (XMRETMASK 0)");
    memcpy(p, keep, sizeof p);
    p[0] = 3; p[1] = msg1;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == msg1 && p500(2) == 0157u,
          "ND-500 513B XFREL: value 1, nothing written (G513A 6)");
    memcpy(p, keep, sizeof p);
    p[0] = 013; p[1] = port1;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == port1,
          "ND-500 513B XFCLS: value 1 (G513A 7)");
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 0xFFFFFFEAu && p500(1) == port1 && p500(2) == 0157u,
          "ND-500 513B XFCLS of the closed port: value -22 (XEIPN), nothing written (G513A 8)");
    /* The chat client's first call (nd-lang OCHAT on nd500x): two parameters, function 10 decimal */
    const uint32_t two[2] = {012, 0};
    check(xm500(&ctx, 0513, 2, two) == MON_SUCCESS && last_i1 == 1 && p500(1) != 0u && p500(1) != port2,
          "ND-500 513B XFOPN with two parameters: p2 the port");
    memcpy(p, keep, sizeof p);
    p[0] = 1;
    check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1 && p500(1) == 0u && p500(2) == 0157u,
          "ND-500 513B XFDCT: value 1, nothing written (G513A 9)");
    /* XFWRI and XFREA, the buffer functions, as nd-lang probes G513C and G513D measured on lane 2:
     * p2 the byte count, the bytes at the address of p3, p4 the displacement; value 1 and p5 the
     * count done (when there is a p5), nothing else written; a read stops at the message length;
     * XEILM past the end of the buffer, XEIDP at its end, XEITL over 4000B bytes, each with
     * nothing written and the message as it was. */
    {
        static const uint8_t abc[16] = {'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P'};
        const uint32_t wb = 0x700u, rb = 0x780u;
        for (uint32_t i = 0; i < 16u; i++) mock_write_byte(NULL, wb + i, abc[i]);
        memcpy(p, keep, sizeof p);
        p[0] = 012;
        (void)xm500(&ctx, 0513, 6, p);
        const uint32_t bport = p500(1);
        memcpy(p, keep, sizeof p);
        p[0] = 2; p[1] = 200;
        (void)xm500(&ctx, 0513, 6, p);
        const uint32_t bmsg = p500(2);
        memcpy(p, keep, sizeof p);
        p[0] = 010; p[1] = bmsg; p[2] = bport;
        check(xm500(&ctx, 0513, 6, p) == MON_SUCCESS && last_i1 == 1, "ND-500 513B XFSCM of a 200-byte message");
        /* the buffer parameter's address is the buffer: p3's address is wb or rb */
        mock_init_ctx(&ctx);
        ctx.mon_number = 0512; ctx.arg_count = 4; ctx.set_i1 = mock_set_i1; last_i1 = 0xDEADBEEFu;
        ctx.arg_addresses[0] = 0x600u; ctx.arg_addresses[1] = 0x604u; ctx.arg_addresses[2] = wb;
        ctx.arg_addresses[3] = 0x60Cu;
        mock_write_word(NULL, 0x600u, 7); mock_write_word(NULL, 0x604u, 12); mock_write_word(NULL, 0x60Cu, 0);
        check(run_nd500(&ctx) == MON_SUCCESS && last_i1 == 1 && mock_read_word(NULL, 0x604u) == 12u
                  && mock_read_word(NULL, 0x60Cu) == 0u,
              "ND-500 512B XFWRI 4 parameters, 12 bytes at 0: value 1, nothing written (G513C 4, G513D 4)");
        /* six parameters: p5 the count, p6 kept */
        uint32_t six[6] = {7, 4, 0, 8, 0515, 0674};
        mock_init_ctx(&ctx);
        ctx.mon_number = 0512; ctx.arg_count = 6; ctx.set_i1 = mock_set_i1; last_i1 = 0xDEADBEEFu;
        for (uint32_t i = 0; i < 6u; i++) { ctx.arg_addresses[i] = 0x600u + 4u * i; mock_write_word(NULL, 0x600u + 4u * i, six[i]); }
        ctx.arg_addresses[2] = wb + 8u;
        check(run_nd500(&ctx) == MON_SUCCESS && last_i1 == 1 && p500(4) == 4u && p500(5) == 0674u && p500(3) == 8u,
              "ND-500 512B XFWRI 6 parameters, 4 bytes at 8: value 1, p5 4, p4 p6 kept (G513C 5)");
        /* reads into rb, preset to 5AH */
        struct { uint32_t n, d, want, value; const char *what; } rd[] = {
            {12, 0, 12, 1, "ND-500 513B XFREA 12 at 0: ABCDEFGHIJKL, p5 12 (G513C 6)"},
            {3, 1, 3, 1, "ND-500 513B XFREA 3 at 1: BCD and the 4th byte kept, p5 3 (G513C 8)"},
            {20, 0, 12, 1, "ND-500 513B XFREA 20 at 0 of a 12-byte message: 12 bytes, p5 12 (G513C 9)"},
            {8, 196, 0, 1, "ND-500 513B XFREA 8 at 196: 0 bytes, p5 0 (G513C 11)"},
        };
        for (size_t r = 0; r < sizeof rd / sizeof rd[0]; r++) {
            for (uint32_t i = 0; i < 16u; i++) mock_write_byte(NULL, rb + i, 0x5Au);
            const uint32_t q[6] = {6, rd[r].n, 0, rd[r].d, 0515, 0674};
            mock_init_ctx(&ctx);
            ctx.mon_number = 0513; ctx.arg_count = 6; ctx.set_i1 = mock_set_i1; last_i1 = 0xDEADBEEFu;
            for (uint32_t i = 0; i < 6u; i++) { ctx.arg_addresses[i] = 0x600u + 4u * i; mock_write_word(NULL, 0x600u + 4u * i, q[i]); }
            ctx.arg_addresses[2] = rb;
            const MonResult res = run_nd500(&ctx);
            int same = 1;
            for (uint32_t i = 0; i < 16u; i++) {
                const uint8_t want = i < rd[r].want ? abc[rd[r].d + i] : 0x5Au;
                if (mock_read_byte(NULL, rb + i) != want) same = 0;
            }
            check(res == MON_SUCCESS && last_i1 == rd[r].value && p500(4) == rd[r].want && p500(5) == 0674u && same,
                  rd[r].what);
        }
        /* refused writes: value XEILM / XEIDP / XEITL, nothing written, the message kept (G513D) */
        struct { uint32_t n, d, value; const char *what; } bad[] = {
            {8, 196, 0xFFFFFFEBu, "ND-500 512B XFWRI 8 at 196 of 200: value -21 (XEILM), nothing written (G513C 10)"},
            {8, 200, 0xFFFFFFE1u, "ND-500 512B XFWRI 8 at 200 of 200: value -31 (XEIDP), nothing written (G513C 12)"},
            {04001, 0, 0xFFFFFFE2u, "ND-500 512B XFWRI of 4001B bytes: value -30 (XEITL), nothing written (G513C 14)"},
        };
        for (size_t r = 0; r < sizeof bad / sizeof bad[0]; r++) {
            const uint32_t q[6] = {7, bad[r].n, 0, bad[r].d, 0515, 0674};
            mock_init_ctx(&ctx);
            ctx.mon_number = 0512; ctx.arg_count = 6; ctx.set_i1 = mock_set_i1; last_i1 = 0xDEADBEEFu;
            for (uint32_t i = 0; i < 6u; i++) { ctx.arg_addresses[i] = 0x600u + 4u * i; mock_write_word(NULL, 0x600u + 4u * i, q[i]); }
            ctx.arg_addresses[2] = wb;
            check(run_nd500(&ctx) == MON_SUCCESS && !ctx.halt_requested && last_i1 == bad[r].value
                      && p500(1) == bad[r].n && p500(3) == bad[r].d && p500(4) == 0515u && p500(5) == 0674u,
                  bad[r].what);
        }
        /* after them the message still reads 12 bytes (G513D 6, 9, 12) */
        {
            const uint32_t q[6] = {6, 16, 0, 0, 0515, 0674};
            mock_init_ctx(&ctx);
            ctx.mon_number = 0513; ctx.arg_count = 6; ctx.set_i1 = mock_set_i1; last_i1 = 0xDEADBEEFu;
            for (uint32_t i = 0; i < 6u; i++) { ctx.arg_addresses[i] = 0x600u + 4u * i; mock_write_word(NULL, 0x600u + 4u * i, q[i]); }
            ctx.arg_addresses[2] = rb;
            check(run_nd500(&ctx) == MON_SUCCESS && last_i1 == 1 && p500(4) == 12u,
                  "ND-500 513B XFREA 16 at 0 after the refused writes: 12 bytes (G513D 6, 9, 12)");
        }
    }
    mon_xmsg_system_stop();
}

/* 200B XMSGFunction on the ND-100 as lane 2 answered (nd-lang probe MONXA, SINTRAN III VSX/500 L
 * with XMSG running, 2026-12-04, nd-lang docs/measurements/xmsg-first-functions-2026-12-04.md):
 * XFDUM (T=0) back at P+1 with T 1, A 010214B (the password), D 006707B (the configuration mask),
 * X 1 (starts of XMSG), whatever A, D and X held. Every other function stops by name. */
static void test_200B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XMSGFunction ==\n");
    nd100_init(&c);
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XMSG is not started") != NULL,
          "ND-100 200B before START-XMSG: stopped by name");
    mon_xmsg_system_set_number(0u);
    mon_xmsg_system_start();
    /* No system number given by the host (MonSystem.xmsg_system_number 0): no magic number can be
     * made, so XFP2M stops by name. */
    nd100_init(&c);
    c.t = 027; c.a = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "system number") != NULL && c.t == 027,
          "ND-100 200B XFP2M with no system number set: stopped by name");
    /* The host's system number (sintranx: its setting; lane 2 is system 100) */
    mon_xmsg_system_set_number(100u);
    check(mon_system()->xmsg_system_number == 100u, "the XMSG system number is kept in MonSystem");
    nd100_init(&c);
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 1
              && c.a == 010214 && c.d == 006707 && c.x == 1,
          "ND-100 200B XFDUM with NOTIS-DS's registers: P+1, T 1, A 010214B, D 006707B, X 1 (MONXA A)");
    nd100_init(&c);
    c.a = 01111; c.d = 02222; c.x = 03333;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 1 && c.a == 010214
              && c.d == 006707 && c.x == 1,
          "ND-100 200B XFDUM with A D X 1111 2222 3333: the same answer (MONXA B)");
    /* XFGET and XFREL as nd-lang probe MONXB measured (lane 2, no port open): the message ids
     * are 161610B, 161613B, ... (3-word elements); a size over 4704B gives XEILM; XFREL takes the
     * id in A, A 0 gives XEIBP; a released id is given again. */
    nd100_init(&c);
    c.t = 2; c.a = 02000; c.d = 070672; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 1 && c.a == 0161610
              && c.d == 070672 && c.x == 063170,
          "ND-100 200B XFGET 2000B with NOTIS-DS's registers: T 1, A 161610B, D X kept (MONXB A)");
    nd100_init(&c);
    c.t = 2; c.a = 0144;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161613,
          "ND-100 200B a second XFGET: A 161613B (MONXB B)");
    nd100_init(&c);
    c.t = 3; c.a = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772 && c.a == 0,
          "ND-100 200B XFREL with A 0: T 177772B, XEIBP (MONXB D)");
    nd100_init(&c);
    c.t = 2; c.a = 04705;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177753 && c.a == 04705,
          "ND-100 200B XFGET 4705B: T 177753B, XEILM, A kept (MONXB J)");
    nd100_init(&c);
    c.t = 2; c.a = 04704;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161616,
          "ND-100 200B XFGET 4704B: T 1, the next id 161616B (MONXB I)");
    nd100_init(&c);
    c.t = 3; c.a = 0161613;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161613,
          "ND-100 200B XFREL 161613B: T 1, A kept (MONXB G)");
    nd100_init(&c);
    c.t = 2; c.a = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161613,
          "ND-100 200B XFGET 0 after the release: the released id 161613B again (MONXB H)");
    mon_xmsg_session_end(mon_session());
    nd100_init(&c);
    c.t = 2; c.a = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610,
          "ND-100 200B XFGET after the program's end (the disconnect): 161610B again");
    /* XFOPN (MONXC A): T 1, A the port, D and X as loaded; the first port here is 1 (lane 2's
     * first free one was 7, below it its own XMSG programs' ports). */
    nd100_init(&c);
    c.t = 012; c.a = 0161610; c.d = 070672; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 1 && c.a == 1
              && c.d == 070672 && c.x == 063170,
          "ND-100 200B XFOPN with NOTIS-DS's registers: T 1, A 1, D X kept (MONXC A)");
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 2,
          "ND-100 200B a second XFOPN: A 2");
    /* XFP2M (T 27B, A the port) as nd-lang probes MONXA E, F and MONXC I, J measured on lane 2
     * (system 100): T 1, A the system number, D port << 7 | the random part; A 0: T 177752B (XEIPN). */
    uint16_t p2m_low1 = 0, p2m_low2 = 0;
    nd100_init(&c);
    c.t = 027; c.a = 1; c.d = 02222; c.x = 03333;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 1 && c.a == 0144
              && (c.d >> 7) == 1 && (c.d & 0177) >= 1 && (c.d & 0177) <= 126 && c.x == 03333,
          "ND-100 200B XFP2M of port 1: T 1, A 144B (system 100), D 1 << 7 | random, X as loaded (MONXA E)");
    p2m_low1 = (uint16_t)c.d;
    nd100_init(&c);
    c.t = 027; c.a = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144 && (c.d >> 7) == 2,
          "ND-100 200B XFP2M of port 2: T 1, A 144B, D 2 << 7 | random (MONXC J)");
    p2m_low2 = (uint16_t)c.d;
    nd100_init(&c);
    c.t = 027; c.a = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 0177752 && c.a == 0,
          "ND-100 200B XFP2M of port 0: T 177752B XEIPN, A as loaded (MONXA F)");
    nd100_init(&c);
    c.t = 027; c.a = 5;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XFP2M") != NULL && c.t == 027,
          "ND-100 200B XFP2M of a port the program does not hold: stopped by name (not measured)");
    /* XFSND with no option (T 14B, A D the magic number, X the port sent from), as MONXA J and
     * MONXK/MONXL measured: T 1, A 1, D X as loaded; the receive on the other port gives in A the
     * hashed magic number of the sender (MFRCV: system << 11 XOR the low word). */
    nd100_init(&c);
    c.t = 014; c.a = 0144; c.d = p2m_low1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.skip == 0 && c.t == 1 && c.a == 1 && c.d == p2m_low1
              && c.x == 2,
          "ND-100 200B XFSND from port 2 to the magic number of port 1: T 1, A 1, D X as loaded (MONXK)");
    nd100_init(&c);
    c.t = 015; c.a = 1; c.d = 01777; c.x = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1
              && c.a == (uint16_t)((0144u << 11) ^ p2m_low2) && c.a == (uint16_t)(020000u | p2m_low2)
              && c.d == 0161610 && c.x == 0,
          "ND-100 200B XFRCV on port 1: T 1, A 020000B XOR port 2's low word, D the id, X 0 (MONXK H)");
    nd100_init(&c);
    c.t = 014; c.a = 0145; c.d = p2m_low1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XFSND") != NULL && c.t == 014,
          "ND-100 200B XFSND to another system: stopped by name (the network is not built)");
    /* XFWRI, XFMST, XFREA, XFRHD, XFRES as nd-lang probe MONXD measured on lane 2: 90 bytes at 0,
     * 3 at -1, 2 at 93 (rounded up to 94, byte 93 0): 96 bytes. */
    mon_xmsg_session_end(mon_session());   /* MONXD ran as a fresh program */
    memset(nd100_mem, 0, sizeof nd100_mem);
    {
        static const char txt[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdef";
        /* txt holds 94 bytes (47 words) and the probe writes 132B = 90 of them: 48 words read past it */
        for (unsigned w = 0; w < (sizeof txt - 1u) / 2u; w++)
            nd100_mem[0335 + w] = (uint16_t)(((uint8_t)txt[2 * w] << 8) | (uint8_t)txt[2 * w + 1]);
    }
    nd100_init(&c);
    c.t = 02; c.a = 02000; c.d = 00; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610, "ND-100 200B XFGET 2000B after a disconnect: 161610B (MONXD A)");
    nd100_init(&c);
    c.t = 07; c.a = 0335; c.d = 0132; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0335 && c.d == 0132 && c.x == 0, "ND-100 200B XFWRI 132B bytes at 0: T 1, D 132B, A X kept (MONXD B)");
    nd100_init(&c);
    c.t = 07; c.a = 0335; c.d = 03; c.x = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 3 && c.x == 0177777, "ND-100 200B XFWRI 3 bytes at -1 (MONXD C)");
    nd100_init(&c);
    c.t = 07; c.a = 0335; c.d = 02; c.x = 0135;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 2 && c.x == 0135, "ND-100 200B XFWRI 2 bytes at 135B (MONXD D)");
    nd100_init(&c);
    c.t = 011; c.a = 0161610; c.d = 00; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0 && c.d == 0 && c.x == 0140, "ND-100 200B XFMST: T 1, A 0, D 0, X 140B (MONXD E)");
    nd100_init(&c);
    c.t = 06; c.a = 0421; c.d = 0144; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0421 && c.d == 0140 && c.x == 0 && nd100_mem[0421] == 040502 && nd100_mem[0422] == 041504 && nd100_mem[0421 + 055] == 040502 && nd100_mem[0421 + 056] == 041400 && nd100_mem[0421 + 057] == 040502, "ND-100 200B XFREA 144B at 0: D 140B, words 0 1 55B 56B 57B as MONXD F read them");
    nd100_init(&c);
    c.t = 04; c.a = 0161610; c.d = 00; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 040502 && c.d == 041504 && c.x == 042506, "ND-100 200B XFRHD: bytes 0-5 in A D X (MONXD G)");
    nd100_init(&c);
    c.t = 010007; c.a = 0335; c.d = 02; c.x = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 2, "ND-100 200B XFWRI XFRES 2 at -1 (MONXD H)");
    nd100_init(&c);
    c.t = 011; c.a = 0161610; c.d = 00; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 010, "ND-100 200B XFMST after it: X 10B, written where XFRHD left the displacement (MONXD I)");
    nd100_init(&c);
    c.t = 03; c.a = 0161610; c.d = 00; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFREL 161621B (MONXD J)");
    nd100_init(&c);
    c.t = 07; c.a = 0335; c.d = 02; c.x = 00;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0335 && c.d == 2, "ND-100 200B XFWRI with no current message: T 177765B, XENDM, A D kept (MONXD K)");
    nd100_init(&c);
    c.t = 013; c.a = 0177775;              /* XFCLS of -3: only -1 and -2 are in the guide */
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XFCLS") != NULL && c.t == 013,
          "ND-100 200B XFCLS of -3: stopped by name, registers as they were");
    nd100_init(&c);
    c.t = 0100000;                         /* XFDUM with XFWTF: an option the call was not measured with */
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested,
          "ND-100 200B XFDUM with an option bit: stopped by name");

    /* NOTIS-DS-NO-D04's letter to XROUT (sintranx MON-LOG calls 22 to 26; nd-lang probe MONXE on
     * lane 2): XSLET to *UEXPM, sent with XFSEC + XFROU + XFRRO and A 0. */
    mon_xmsg_session_end(mon_session());
    memset(nd100_mem, 0, sizeof nd100_mem);
    {
        static const uint16_t letter[45] = {
            0000101, 0000126, 0177406, 0025125, 0042530, 0050115, 0004002, 0001430, 0173410, 0007400,
            0000144, 0000000, 0023337, 0173070, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040,
            0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0000003,
            0052523, 0042522, 0047101, 0046505, 0040525, 0052110, 0047522, 0044532, 0046101, 0047107,
            0052501, 0043505, 0172400, 0172000, 0171400
        };
        memcpy(&nd100_mem[061770], letter, sizeof letter);
    }
    /* XFRHD with A 177777B (-1): the current message (Communication Guide ND-60.134.2 4.3.2.7 and
     * appendix B), as nd-lang probe MONXH measured on lane 2; every case back at P+1 */
    nd100_init(&c);
    c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0177777 && c.d == 1 && c.x == 2
              && c.skip == 0,
          "ND-100 200B XFRHD of -1 with no message: T 177765B XENDM, A D X as loaded, P+1 (MONXH B)");
    nd100_init(&c);
    c.t = 02; c.a = 02000; c.d = 070672; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610, "ND-100 200B XFGET for the letter: 161610B");
    nd100_init(&c);
    c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0 && c.d == 0 && c.x == 0 && c.skip == 0,
          "ND-100 200B XFRHD of -1 after XFGET: T 1, the empty message's bytes 0-5 (MONXH D)");
    nd100_init(&c);
    c.t = 012; c.a = 0161610; c.d = 070672; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a >= 1, "ND-100 200B XFOPN for the letter");
    const uint16_t lport = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 07; c.a = 061770; c.d = 0132; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 0132, "ND-100 200B XFWRI the 90 bytes of the letter");
    nd100_init(&c);
    c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0000101 && c.d == 0000126 && c.x == 0177406,
          "ND-100 200B XFRHD of -1 after the write: the letter's bytes 0-5 (MONXH F)");
    nd100_init(&c);
    c.t = 014; c.a = 0; c.d = 0132; c.x = lport;   /* XFSND to system 0: not this system, the network is not built */
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XFSND") != NULL && c.t == 014,
          "ND-100 200B XFSND with no option to system 0: stopped by name, registers as they were");
    nd100_init(&c);
    c.t = 023014; c.a = 0; c.d = 0132; c.x = lport;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 1 && c.d == 0132 && c.x == lport,
          "ND-100 200B XFSND XFSEC+XFROU+XFRRO A 0: T 1, A 1, D and X as loaded (MONXE D)");
    nd100_init(&c);
    c.t = 07; c.a = 061770; c.d = 2; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765,
          "ND-100 200B XFWRI after the XFSND: XENDM, the letter has left the program");
    nd100_init(&c);
    c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0177777 && c.d == 1 && c.x == 2,
          "ND-100 200B XFRHD of -1 after the send: XENDM, A D X as loaded (MONXH H)");
    {
        uint32_t own = 0;
        check(mon_xmsg_p2m(mon_xmsg_system(), mon_xmsg_session_task(mon_session()), lport, &own) == 1,
              "the magic number of the letter's port");
        nd100_init(&c);
        c.t = 040015; c.a = lport; c.d = 01777; c.x = 1;   /* NOTIS-DS-NO-D04's call 26 */
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.a == (uint16_t)(020000u | (own & 0xFFFFu))
                  && c.d == 0161610 && c.x == 0132,
              "ND-100 200B XFRCV with XFWAK of XROUT's answer: T 2 XMROU, A 020000B | port << 7 | random, "
              "D the letter's id, X 90 bytes (MONXE F)");
        check(mon_xmsg_port_wake(mon_xmsg_system(), mon_xmsg_session_task(mon_session()), lport) == 0,
              "a message received: no wake-up bit on the port");
        const uint16_t from = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 04; c.a = 0177777; c.d = from; c.x = 0161610;   /* NOTIS-DS-NO-D04's call 27 */
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0000002 && c.d == 0000126
                  && c.x == 0177406 && c.skip == 0,
              "ND-100 200B XFRHD of -1 after the receive: the answer's bytes 0-5, byte 1 2 XRUNN (MONXH J)");
    }
    nd100_init(&c);
    c.t = 06; c.a = 062200; c.d = 4; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && nd100_mem[062200] == 0000002 && nd100_mem[062201] == 0000126,
          "ND-100 200B XFREA of the answer: byte 1 is 2, XRUNN (MONXE I)");
    nd100_init(&c);
    c.t = 015; c.a = lport; c.d = 01777; c.x = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.a == lport && c.d == 01777 && c.x == 1
              && mon_xmsg_port_wake(mon_xmsg_system(), mon_xmsg_session_task(mon_session()), lport) == 0,
          "ND-100 200B XFRCV of an empty port: T 0, A D X as loaded, no wake-up bit (MONXL C, I, J; MONXM G)");
    /* XFWAK on an empty port: the same registers (MONXN C, D, F); the wake-up bit is the guide's
     * (Communication Guide appendix A, XMPFRCV), registers cannot show it. */
    nd100_init(&c);
    c.t = 040015; c.a = lport; c.d = 01777; c.x = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.a == lport && c.d == 01777 && c.x == 1
              && mon_xmsg_port_wake(mon_xmsg_system(), mon_xmsg_session_task(mon_session()), lport) == 1,
          "ND-100 200B XFRCV with XFWAK of an empty port: T 0, A D X as loaded, the wake-up bit set (MONXN C)");
    /* XFWTF on a port whose wake-up bit is set is not measured: an XFRRH with no option clears it
     * first (nd-lang probe MONYP K, L on lane 2) */
    nd100_init(&c);
    c.t = 040; c.a = lport;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0
              && mon_xmsg_port_wake(mon_xmsg_system(), mon_xmsg_session_task(mon_session()), lport) == 0,
          "ND-100 200B XFRRH with no option of the empty port clears the bit XFRCV+XFWAK set (MONYP L)");
    nd100_init(&c);
    c.t = 0100015; c.a = lport; c.d = 01777; c.x = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "XFWTF") != NULL && c.t == 0100015,
          "ND-100 200B XFRCV with XFWTF, nothing queued, no run library to wait: stopped by name");
    {
        /* Under a run library (sintranx): the call asks for a wait of its own, made on the
         * program's thread, and sets no register; a message queued on the port moves the counter
         * the wait looks at; made again, the call receives it (nd-lang probe MONXI E: with a
         * message queued XFWTF answers as a receive with no option does). */
        volatile int stop = 0;
        nd100_init(&c);
        c.t = 0100015; c.a = lport; c.d = 01777; c.x = 1;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0200;
        ctx.waits_made = 1;
        ctx.run_stop = &stop;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && ctx.wait_requested && ctx.call_wait.wait != NULL
                  && ctx.call_wait.timeout_ms == -1 && !ctx.halt_requested && c.t == 0100015 && c.a == lport
                  && c.d == 01777 && c.x == 1,
              "ND-100 200B XFRCV with XFWTF, nothing queued: a wait of its own, no limit, registers untouched");
        check(mon_session()->mon_call_waits && mon_session()->mon_call_waits_number == 0200u,
              "the session is marked as inside a monitor call that waits (question 30)");
        const MonCallWait w = ctx.call_wait;
        check(w.wait && w.wait(w.context, w.ticket, 0) == MON_WAIT_TIMEOUT, "the XFWTF wait: nothing came yet");
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        uint16_t p2 = 0, mid = 0;
        uint32_t to = 0;
        check(mon_xmsg_open(mon_xmsg_system(), task, &p2) == 1 && mon_xmsg_p2m(mon_xmsg_system(), task, lport, &to) == 1
                  && mon_xmsg_get(mon_xmsg_system(), task, 16u, &mid) == 1
                  && mon_xmsg_send(mon_xmsg_system(), task, 0, to, p2) == 1,
              "a message sent to the waiting port from a second port");
        check(w.wait && w.wait(w.context, w.ticket, -1) == MON_WAIT_WOKEN, "the XFWTF wait: woken by the message");
        nd100_init(&c);
        c.t = 0100015; c.a = lport; c.d = 01777; c.x = 1;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0200;
        ctx.waits_made = 1;
        ctx.run_stop = &stop;
        ctx.wait_retry = 1;
        ctx.wait_result = MON_WAIT_WOKEN;
        check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.wait_requested && c.t == 1 && c.x == 0
                  && c.skip == 0,
              "ND-100 200B XFRCV with XFWTF made again: the message received, T 1 (normal), X 0 bytes");
        check(!mon_session()->mon_call_waits, "made again and answered: the wait mark is gone");
        check(mon_xmsg_release(mon_xmsg_system(), task) == 1 && mon_xmsg_close(mon_xmsg_system(), task, p2) == 1,
              "the message released, the second port closed");
    }
    nd100_init(&c);
    c.t = 03; c.a = 0161610; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFREL of the answer (MONXH L)");
    nd100_init(&c);
    c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0177777 && c.d == 1 && c.x == 2,
          "ND-100 200B XFRHD of -1 after the release: XENDM, A D X as loaded (MONXH M)");
    nd100_init(&c);
    c.t = 022014; c.a = 0; c.d = 0132; c.x = lport;   /* XFSND XFROU+XFRRO, not secure: not measured */
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested, "ND-100 200B XFSND XFROU not secure: stopped by name");
    /* XFSND with XFROU alone (T 002014B), CHAT:PROG's letter form, as nd-lang probe MONXS measured on
     * lane 2 (docs/measurements/xmsg-letter-xfrou-2026-12-05.md there): T 1, A 1, D X as loaded. The
     * letter to a name nobody holds comes back XMROU with byte 1 = XRUNN (nd-lang probe MXRO with an
     * XFRCV that waits, docs/measurements/xmsg-round5-lane2-2026-12-14.md section 5); MONXS's no-wait
     * XFRCV (F) read before XROUT had run, and XROUT is served at once here. The letter at 061770B
     * is still the XSLET to *UEXPM, which nobody holds. */
    nd100_init(&c);
    c.t = 02; c.a = 02000; c.d = 070672; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFGET for the XFROU letter");
    nd100_init(&c);
    c.t = 07; c.a = 061770; c.d = 0132; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFWRI the XFROU letter");
    nd100_init(&c);
    c.t = 002014; c.a = 0; c.d = 0; c.x = lport;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 1 && c.d == 0 && c.x == lport && c.skip == 0,
          "ND-100 200B XFSND XFROU alone A 0: T 1, A 1, D and X as loaded (MONXS E)");
    nd100_init(&c);
    c.t = 015; c.a = lport; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.x == 0132,
          "ND-100 200B XFRCV after the XFROU letter: T 2 (XMROU), X its length (MXRO E)");
    nd100_init(&c);
    c.t = 06; c.a = 061770; c.d = 2; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && (nd100_mem[061770] & 0377u) == 2u,
          "ND-100 200B XFREA of the returned letter: byte 1 = XRUNN (MXRO F)");
    nd100_init(&c);
    c.t = 03; c.a = 0177777; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFREL -1");
    /* XFCLS (T 13B) as nd-lang probe MONXJ measured on lane 2: T 1, A D X as loaded, for a port
     * that has held messages, for -1 and -2 and with no port open; a port not open: T 177752B
     * (XEIPN), A D X as loaded; every case at P+1. */
    nd100_init(&c);
    c.t = 013; c.a = lport; c.d = 072114; c.x = 063170;   /* NOTIS-DS-NO-D04's call 29 */
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == lport && c.d == 072114 && c.x == 063170
              && c.skip == 0,
          "ND-100 200B XFCLS of the letter's port after its answer was released: T 1, A D X as loaded (MONXJ G)");
    nd100_init(&c);
    c.t = 013; c.a = lport; c.d = 072114; c.x = 063170;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752 && c.a == lport && c.d == 072114
              && c.x == 063170 && c.skip == 0,
          "ND-100 200B XFCLS of it again: T 177752B XEIPN, A D X as loaded (MONXJ H)");
    {
        /* XFOPN, XFGET, XFWRI, XFSND to XROUT: the letter from a port; gives the port */
        uint16_t pq = 0;
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == lport,
              "ND-100 200B XFOPN after the close: the port closed last (MONXJ I)");
        pq = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 02; c.a = 02000;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610, "ND-100 200B XFGET: 161610B (MONXJ J)");
        nd100_init(&c);
        c.t = 07; c.a = 061770; c.d = 0132; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFWRI the letter (MONXJ K)");
        nd100_init(&c);
        c.t = 023014; c.a = 0; c.d = 0132; c.x = pq;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFSND to XROUT (MONXJ L)");
        nd100_init(&c);
        c.t = 013; c.a = pq; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == pq && c.d == 072114 && c.x == 063170,
              "ND-100 200B XFCLS with XROUT's answer queued: T 1, A D X as loaded (MONXJ M)");
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == pq, "ND-100 200B XFOPN: the same port (MONXJ N)");
        nd100_init(&c);
        c.t = 015; c.a = pq; c.d = 01777; c.x = 1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.d == 01777 && c.x == 1,
              "ND-100 200B XFRCV on the port opened again: T 0, the queued answer went with the close (MONXJ O)");
        nd100_init(&c);
        c.t = 02; c.a = 02000;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610,
              "ND-100 200B XFGET: 161610B, the answer's element was released by the close (MONXJ P)");
        nd100_init(&c);
        c.t = 07; c.a = 061770; c.d = 0132; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFWRI the letter (MONXJ Q)");
        nd100_init(&c);
        c.t = 023014; c.a = 0; c.d = 0132; c.x = pq;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFSND to XROUT (MONXJ R)");
        nd100_init(&c);
        c.t = 040015; c.a = pq; c.d = 01777; c.x = 1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.d == 0161610 && c.x == 0132,
              "ND-100 200B XFRCV with XFWAK: the answer (MONXJ S)");
        nd100_init(&c);
        c.t = 013; c.a = pq; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == pq,
              "ND-100 200B XFCLS with the received answer kept: T 1 (MONXJ T)");
        nd100_init(&c);
        c.t = 04; c.a = 0177777; c.d = 1; c.x = 2;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0000002 && c.d == 0000126 && c.x == 0177406,
              "ND-100 200B XFRHD of -1 after that close: still the answer's bytes 0-5 (MONXJ U)");
    }
    {
        uint16_t p4 = 0, p5 = 0, p6 = 0;
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFOPN (MONXJ V)");
        p4 = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a != p4, "ND-100 200B XFOPN (MONXJ W)");
        p5 = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 013; c.a = 0177777; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0177777 && c.d == 072114 && c.x == 063170,
              "ND-100 200B XFCLS of -1: T 1, A D X as loaded (MONXJ X)");
        nd100_init(&c);
        c.t = 013; c.a = p4; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752 && c.a == p4,
              "ND-100 200B XFCLS of a port the -1 closed: XEIPN (MONXJ Y)");
        nd100_init(&c);
        c.t = 013; c.a = p5;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752, "ND-100 200B the second port is closed too");
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFOPN (MONXJ Z)");
        p6 = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 013; c.a = 0177776; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0177776 && c.d == 072114 && c.x == 063170,
              "ND-100 200B XFCLS of -2: T 1, A D X as loaded (MONXJ [)");
        nd100_init(&c);
        c.t = 013; c.a = p6; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752, "ND-100 200B XFCLS of a port the -2 closed: XEIPN (MONXJ \\)");
        nd100_init(&c);
        c.t = 013; c.a = 0177777; c.d = 072114; c.x = 063170;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0177777,
              "ND-100 200B XFCLS of -1 with no port open: T 1 (MONXJ ])");
    }
    {
        /* XFDCT with A D X not 0 (nd-lang probe MONXO on lane 2): T 1, A D X as loaded; the port
         * is closed (XFCLS: XEIPN), the message id refused by XFREL with XEBFC (-13), A as
         * loaded; XFOPN works again; no current message (XFRHD of -1: XENDM). */
        uint16_t po = 0, mo = 0;
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFOPN (MONXO A)");
        po = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 02; c.a = 020;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFGET 20B (MONXO B)");
        mo = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 01; c.a = 01111; c.d = 02222; c.x = 03333;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 01111 && c.d == 02222 && c.x == 03333,
              "ND-100 200B XFDCT: T 1, A D X as loaded (MONXO C)");
        nd100_init(&c);
        c.t = 013; c.a = po;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752 && c.a == po,
              "ND-100 200B XFCLS of the port after XFDCT: XEIPN (MONXO D)");
        nd100_init(&c);
        c.t = 03; c.a = mo;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177763 && c.a == mo,
              "ND-100 200B XFREL of the message after XFDCT: T 177763B XEBFC, A as loaded (MONXO E)");
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFOPN after XFDCT (MONXO F)");
        nd100_init(&c);
        c.t = 04; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0177777,
              "ND-100 200B XFRHD of -1 after XFDCT: XENDM (MONXO G)");
    }
    {
        /* XFSCM (T 10B), set current message, in the shape the real CHAT:PROG makes it (T 10B,
         * A the message, D the port, X 0), and its errors: nd-lang probes MONXP and MONXR on
         * lane 2. Every answer: A D X as loaded, at P+1. XFMST of -1 (the current message):
         * T 1, A 0, D 0, X its length; none: XENDM, A as loaded (MONXR D, F, L). */
        uint16_t ps = 0, m1 = 0, m2 = 0;
        static const uint8_t four[4] = {0x42, 0x42, 0x43, 0x44};
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFOPN (MONXR A)");
        ps = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 02; c.a = 020;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFGET 20B (MONXR B)");
        m1 = (uint16_t)c.a;
        nd100_init(&c);
        nd100_mem[04000] = (uint16_t)((four[0] << 8) | four[1]);
        nd100_mem[04001] = (uint16_t)((four[2] << 8) | four[3]);
        c.t = 07; c.a = 04000; c.d = 4; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFWRI 4 bytes (MONXR C)");
        nd100_init(&c);
        c.t = 011; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0 && c.d == 0 && c.x == 4,
              "ND-100 200B XFMST of -1: T 1, A 0, D 0, X 4 (MONXR D)");
        nd100_init(&c);
        c.t = 02; c.a = 040;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFGET 40B (MONXR E)");
        m2 = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 011; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 0,
              "ND-100 200B XFMST of -1 after the second XFGET: X 0 (MONXR F)");
        nd100_init(&c);
        c.t = 010; c.a = m1; c.d = 0177777; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == m1 && c.d == 0177777 && c.x == 0,
              "ND-100 200B XFSCM A M1 D -1: T 1, A D X as loaded (MONXR G)");
        nd100_init(&c);
        c.t = 011; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 4,
              "ND-100 200B XFMST of -1 after XFSCM: M1 is current, X 4 (MONXR H)");
        nd100_init(&c);
        c.t = 010; c.a = m1; c.d = ps; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == m1 && c.d == ps && c.x == 0,
              "ND-100 200B XFSCM A M1 D the port X 0, the CHAT:PROG shape: T 1, A D X as loaded (MONXR I, MONXP D)");
        nd100_init(&c);
        c.t = 010; c.a = m1; c.d = ps; c.x = 01111;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 01111,
              "ND-100 200B XFSCM with X 1111B: X as loaded (MONXP P)");
        nd100_init(&c);
        c.t = 010; c.a = m1; c.d = 0; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 0,
              "ND-100 200B XFSCM with D 0 (the default port): T 1 (MONXP K)");
        nd100_init(&c);
        c.t = 010; c.a = 0; c.d = 0177777; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772 && c.a == 0 && c.d == 0177777,
              "ND-100 200B XFSCM of A 0: XEIBP, A D as loaded (MONXP I)");
        nd100_init(&c);
        c.t = 010; c.a = (uint16_t)(m1 + 1u); c.d = 0177777; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772 && c.a == (uint16_t)(m1 + 1u),
              "ND-100 200B XFSCM of a message id + 1: XEIBP (MONXP L)");
        nd100_init(&c);
        c.t = 010; c.a = m1; c.d = 077; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177752 && c.a == m1 && c.d == 077,
              "ND-100 200B XFSCM with a port the program does not hold: XEIPN, A D as loaded (MONXP J)");
        nd100_init(&c);
        c.t = 03; c.a = m2;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFREL of M2, not current (MONXR K)");
        nd100_init(&c);
        c.t = 011; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177765 && c.a == 0177777,
              "ND-100 200B XFMST of -1 after XFREL of another message: XENDM, the release took the current message (MONXR L)");
        nd100_init(&c);
        c.t = 010; c.a = m2; c.d = 0177777; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177763 && c.a == m2,
              "ND-100 200B XFSCM of a released message: XEBFC, A as loaded (MONXP N)");
        nd100_init(&c);
        c.t = 01;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "ND-100 200B XFDCT after the XFSCM cases");
    }
    {
        /* XFREA and XFREL with bit 15 of T (100006B, 100003B), as the real XMP-100-1-B02 XMPOPNM
         * makes them after its XFRCV: nd-lang probes MONXW and MONXX on lane 2 (MONXX the same rows
         * with T 6) gave the same answers with and without the bit. XFREA with X -1 at the end
         * of a received message starts again at byte 0 (MONXW I, MONXX I to K). */
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW A: XFOPN");
        const uint16_t p1 = c.a;
        nd100_init(&c);
        c.t = 027; c.a = p1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONXW B: XFP2M of P1");
        const uint16_t ma = c.a, md = c.d;
        nd100_init(&c);
        c.t = 02; c.a = 020;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW C: XFGET 20B");
        nd100_mem[063000] = 041102; nd100_mem[063001] = 041504;
        nd100_init(&c);
        c.t = 07; c.a = 063000; c.d = 4; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 4, "MONXW D: XFWRI ABCD at 0");
        nd100_init(&c);
        c.t = 014; c.a = ma; c.d = md; c.x = p1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW E: XFSND to P1 from P1");
        nd100_init(&c);
        c.t = 015; c.a = p1; c.d = 01777; c.x = 1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 4, "MONXW F: XFRCV P1, X 4");
        const uint16_t id = c.d;
        static const struct { uint16_t x; uint16_t word; const char *what; } rd[] = {
            {0, 041102, "MONXW G: XFREA 100006B 2 at 0: T 1, A X as loaded, D 2, AB"},
            {0177777, 041504, "MONXW H: XFREA 100006B 2 at -1: CD"},
            {0177777, 041102, "MONXW I: XFREA 100006B 2 at -1 at the end: AB again, from byte 0"},
            {0177777, 041504, "MONXX J: the next -1 goes on: CD"},
        };
        for (size_t i = 0; i < sizeof rd / sizeof rd[0]; i++) {
            nd100_mem[063100] = 052525; nd100_mem[063101] = 052525;
            nd100_init(&c);
            c.t = 0100006; c.a = 063100; c.d = 2; c.x = rd[i].x;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 063100
                      && c.d == 2 && c.x == rd[i].x && nd100_mem[063100] == rd[i].word && nd100_mem[063101] == 052525,
                  rd[i].what);
        }
        nd100_init(&c);
        c.t = 0100003; c.a = id;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == id,
              "MONXW J: XFREL 100003B of the received message: T 1, A as loaded");
        nd100_init(&c);
        c.t = 0100006; c.a = 063100; c.d = 2; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177765 && c.a == 063100
                  && c.d == 2 && c.x == 0,
              "MONXW K: XFREA 100006B with none current: XENDM, A D X as loaded");
        nd100_init(&c);
        c.t = 02; c.a = 020;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW L: XFGET 20B");
        nd100_init(&c);
        c.t = 014; c.a = ma; c.d = md; c.x = p1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW M: XFSND of length 0");
        nd100_init(&c);
        c.t = 015; c.a = p1; c.d = 01777; c.x = 1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 0, "MONXW N: XFRCV, X 0");
        const uint16_t id2 = c.d;
        nd100_mem[063100] = 052525;
        nd100_init(&c);
        c.t = 0100006; c.a = 063100; c.d = 2; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.d == 0
                  && nd100_mem[063100] == 052525,
              "MONXW O: XFREA 100006B of a length-0 message: T 1, D 0, nothing written");
        nd100_init(&c);
        c.t = 03; c.a = id2;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == id2, "MONXW Q: XFREL 3");
        /* XFREL of -1, the current message (nd-lang probe MONXY on lane 2): released, T 1, A D X as
         * loaded; again XENDM, A D X as loaded; the same with T 3, and for an own XFGET message.
         * XFREA T 6 with none current: XENDM, A D X as loaded (MONXY S). */
        static const uint16_t rel_t[] = {0100003, 03};
        for (size_t i = 0; i < 2; i++) {
            nd100_init(&c);
            c.t = 02; c.a = 020;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXY C/K: XFGET 20B");
            nd100_init(&c);
            c.t = 07; c.a = 063000; c.d = 4; c.x = 0;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXY D/L: XFWRI ABCD");
            nd100_init(&c);
            c.t = 014; c.a = ma; c.d = md; c.x = p1;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXY E/M: XFSND to P1");
            nd100_init(&c);
            c.t = 015; c.a = p1; c.d = 01777; c.x = 1;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 4, "MONXY F/N: XFRCV P1");
            const uint16_t rid = c.d;
            nd100_init(&c);
            c.t = rel_t[i]; c.a = 0177777; c.d = 2; c.x = 0104;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 0177777
                      && c.d == 2 && c.x == 0104,
                  i == 0 ? "MONXY H: XFREL 100003B of -1 after XFRCV: T 1, A D X as loaded"
                         : "MONXY O: XFREL 3 of -1 after XFRCV: T 1, A D X as loaded");
            nd100_init(&c);
            c.t = rel_t[i]; c.a = 0177777; c.d = 2; c.x = 0104;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177765
                      && c.a == 0177777 && c.d == 2 && c.x == 0104,
                  i == 0 ? "MONXY I: XFREL 100003B of -1 again: XENDM, A D X as loaded"
                         : "MONXY P: XFREL 3 of -1 again: XENDM, A D X as loaded");
            nd100_init(&c);
            c.t = 03; c.a = rid;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177763,
                  "MONXY: the message XFREL -1 released is free (XFREL of its id: XEBFC)");
        }
        nd100_init(&c);
        c.t = 02; c.a = 020;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXY Q: XFGET 20B");
        nd100_init(&c);
        c.t = 0100003; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 0177777,
              "MONXY R: XFREL 100003B of -1 of an own XFGET message: T 1, A as loaded");
        nd100_init(&c);
        c.t = 06; c.a = 063100; c.d = 2; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177765 && c.a == 063100
                  && c.d == 2 && c.x == 0,
              "MONXY S: XFREA 6 with none current: XENDM, A D X as loaded");
        /* XFMST of a received message (nd-lang probe MONXZ on lane 2): T the type (1 XMTNO for a
         * message sent straight to the port), A D the sender's magic number, X the length; the same
         * for -1, the current message (Y, Z); of a released element XEBFC, A D X as loaded (T). */
        nd100_init(&c);
        c.t = 02; c.a = 4;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXZ U: XFGET 4");
        nd100_init(&c);
        c.t = 07; c.a = 063000; c.d = 4; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXZ V: XFWRI 4 bytes");
        nd100_init(&c);
        c.t = 014; c.a = ma; c.d = md; c.x = p1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXZ W: XFSND to P1");
        nd100_init(&c);
        c.t = 015; c.a = p1; c.d = 01777; c.x = 1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 4, "MONXZ X: XFRCV P1");
        const uint16_t sid = c.d;
        nd100_init(&c);
        c.t = 011; c.a = sid; c.d = 0; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == ma
                  && c.d == md && c.x == 4,
              "MONXZ Y: XFMST of a received message: T 1 (XMTNO), A D the sender's magic, X 4");
        nd100_init(&c);
        c.t = 011; c.a = 0177777;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == ma
                  && c.d == md && c.x == 4,
              "MONXZ Z: XFMST of -1 after XFRCV: the same");
        nd100_init(&c);
        c.t = 03; c.a = sid;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXZ [: XFREL of it");
        nd100_init(&c);
        c.t = 011; c.a = sid; c.d = 0; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177763 && c.a == sid
                  && c.d == 0 && c.x == 0,
              "MONXZ T: XFMST of a released element: XEBFC, A D X as loaded");
        /* XFSND with XFSEC (T 001014B), as XMP-100-1-B02 XMPSEND sends RXECHO's answer (nd-lang
         * probe MONYA on lane 2): to a held port T 1, A 1, D X as loaded, received there as XMTNO;
         * to the magic number of a port that has been closed T 1, A 0, D X as loaded, and the
         * message comes back to the sending port: XFRCV T 4 (XMTRE), A the destination's hashed
         * magic, X 177755B (XEIMA); XFMST of it T 4, A D the destination's magic, X the length. */
        {
            nd100_init(&c);
            c.t = 012;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA B: XFOPN P2");
            const uint16_t p2 = c.a;
            for (int round = 0; round < 2; round++) {
                nd100_init(&c);
                c.t = 02; c.a = 6;
                check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA D/N: XFGET 6");
                const uint16_t mid = c.a;
                nd100_init(&c);
                c.t = 07; c.a = 063000; c.d = 6; c.x = 0;
                check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA E/O: XFWRI 6 bytes");
                nd100_init(&c);
                c.t = 010; c.a = mid; c.d = p2;
                check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA F/P: XFSCM of it, D P2");
                nd100_init(&c);
                c.t = 01014; c.a = ma; c.d = md; c.x = p2;
                check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1
                          && c.a == (round == 0 ? 1u : 0u) && c.d == md && c.x == p2,
                      round == 0 ? "MONYA G: XFSND 1014B to a held port: T 1, A 1, D X as loaded"
                                 : "MONYA Q: XFSND 1014B to a closed port: T 1, A 0, D X as loaded");
                if (round == 0) {
                    nd100_init(&c);
                    c.t = 015; c.a = p1;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == mid && c.x == 6,
                          "MONYA H: received as XMTNO, the element sent, X 6");
                    nd100_init(&c);
                    c.t = 03; c.a = 0177777;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA K: XFREL -1");
                    nd100_init(&c);
                    c.t = 015; c.a = p2;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0, "MONYA L: nothing back to P2");
                    nd100_init(&c);
                    c.t = 013; c.a = p1;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA M: XFCLS P1");
                } else {
                    nd100_init(&c);
                    c.t = 015; c.a = p2;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 4
                              && c.a == mon_xmsg_hashed_magic(((uint32_t)ma << 16) | md) && c.d == mid
                              && c.x == 0177755,
                          "MONYA R: back on P2: T 4 (XMTRE), A the destination hashed, X 177755B (XEIMA)");
                    nd100_init(&c);
                    c.t = 011; c.a = 0177777;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 4 && c.a == ma
                              && c.d == md && c.x == 6,
                          "MONYA S: XFMST of it: T 4, A D the destination's magic, X 6");
                    nd100_init(&c);
                    c.t = 03; c.a = 0177777;
                    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYA U: XFREL -1");
                }
            }
        }
        nd100_init(&c);
        c.t = 01;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONXW R: XFDCT");
    }
    mon_xmsg_system_stop();
}

static int error_lines;
static void count_errors(MonLogLevel level, const char *message)
{
    (void)message;
    if (level == MON_LOG_ERROR) error_lines++;
}

/* A network table that takes every message (mon_xmsg.h MonXmsgNetOps) and keeps the last one. */
static MonXmsgNetSend door_sent;
static int door_sends;
static int door_send(void *ctx, const MonXmsgNetSend *s, const char **why)
{
    (void)ctx;
    (void)why;
    door_sent = *s;
    door_sends++;
    return 1;
}
static int door_reachable(void *ctx, uint16_t system)
{
    (void)ctx;
    return system == 901u;
}

/* XFSND to another system through the door, as nd-lang probes MONYR and MONYS and XMSG-COMMAND
 * gave it on lane 2 (docs/measurements/xmsg-remote-hdlc-2-2026-12-06.md section 6 and the guest
 * MON trace of that run): T, A, D, X and the role byte per option. */
static void test_200B_remote_door(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSND to another system (MONYR, MONYS) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    MonXmsgNetOps ops;
    memset(&ops, 0, sizeof ops);
    ops.send = door_send;
    ops.reachable = door_reachable;
    mon_xmsg_set_net(mon_xmsg_system(), &ops);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    nd100_mem[0400] = 0051103u; nd100_mem[0401] = 0053105u; nd100_mem[0402] = 0032060u;   /* "RCVE40" */
    static const uint16_t ts[4] = {000414u, 010014u, 0100014u, 040014u};
    static const uint8_t roles[4] = {0x00u, 0x08u, 0x00u, 0x00u};
    for (unsigned i = 0; i < 4u; i++) {
        nd100_init(&c);
        c.t = 2; c.a = 6;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFGET 6");
        nd100_init(&c);
        c.t = 7; c.a = 0400; c.d = 6; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFWRI 6 bytes");
        const int before = door_sends;
        nd100_init(&c);
        c.t = ts[i]; c.a = 01605; c.d = 0273; c.x = p1;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0273
                  && c.x == p1,
              "XFSND 000414B, 010014B, 100014B, 040014B to 901:00BB: T 1, A 1, D X as loaded");
        check(door_sends == before + 1 && door_sent.frame_flags == 0x82u && door_sent.role == roles[i]
                  && door_sent.dst_system == 901u && door_sent.dst_port == 0x00BBu && door_sent.xmcsm == 6u,
              "  the frame: 82, role 00h (08h for XFBNC), XMCSM the length");
    }
    nd100_init(&c);
    c.t = 2; c.a = 6;
    (void)run_nd100(&ctx, &c, 0200);
    nd100_init(&c);
    c.t = 7; c.a = 0400; c.d = 6; c.x = 0;
    (void)run_nd100(&ctx, &c, 0200);
    int before = door_sends;
    nd100_init(&c);
    c.t = 004014u; c.a = 01605; c.d = 0273; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177773u && c.a == 01605
              && c.d == 0273 && c.x == p1 && door_sends == before,
          "XFSND 004014B (XFFWD alone) to 901: T 177773B (XENIM), A D X as loaded, nothing sent");
    before = door_sends;
    nd100_init(&c);
    c.t = 022014u; c.a = 01605; c.d = 0; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0
              && c.x == p1 && door_sends == before + 1 && door_sent.dst_port == 0u && door_sent.role == 0x00u
              && door_sent.frame_flags == 0x82u,
          "XFSND 022014B (XFROU XFRRO) A 1605B: T 1, A 1, D X as loaded; straight to 901's XROUT, 82/00");
    nd100_init(&c);
    c.t = 2; c.a = 6;
    (void)run_nd100(&ctx, &c, 0200);
    nd100_init(&c);
    c.t = 023014u; c.a = 01605; c.d = 0; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested,
          "XFSND 023014B A 1605B: role 80h or C4h, not decided: stops by name");
    /* XFSND 023014B with A this system's number: nd-lang probe MONLA on lane 2
     * (docs/measurements/xmsg-command-lane2-2026-12-09.md section 3) gave the same as with A 0:
     * T 1, A 1, D X as loaded; here the letter is XMSG-COMMAND's DEFINE-LOCAL-SYSTEM 100 (XSDLO). */
    ctx.halt_requested = false;
    nd100_mem[0410] = 0000523u; nd100_mem[0411] = 0000010u; nd100_mem[0412] = 0000402u;
    nd100_mem[0413] = 0000144u; nd100_mem[0414] = 0001002u; nd100_mem[0415] = 0u;
    nd100_init(&c);
    c.t = 2; c.a = 12;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFGET 12");
    nd100_init(&c);
    c.t = 7; c.a = 0410; c.d = 12; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFWRI 12 bytes (XSDLO 100)");
    before = door_sends;
    nd100_init(&c);
    c.t = 023014u; c.a = 0144; c.d = 0; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0
              && c.x == p1 && door_sends == before,
          "XFSND 023014B A 144B (this system): T 1, A 1, D X as loaded, the local XROUT, nothing sent");
    nd100_init(&c);
    c.t = 015; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.x == 4,
          "  XFRCV: XROUT's answer, type 2, 4 bytes (lane 2: 01 00 00 00)");
    nd100_init(&c);
    c.t = 010014u; c.a = 0144; c.d = 01; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested,
          "XFSND 010014B to a port of this system: not measured, stops by name");
    mon_xmsg_set_net(mon_xmsg_system(), NULL);
}

/* XFPRV, XFPST, XFRRH, XFWHD, XFSND 121014B and 003014B, XFALM: the XMSG functions TADADM and
 * CONNECT-TO use, as nd-lang probe MONYG measured them on lane 2 (user SYSTEM, background;
 * docs/measurements/xmsg-tadadm-functions-2026-12-06.md there). Lane 2 gave port 7; here the
 * first port is 1, so A and D are compared by their parts. */
/* XFABR (T 22B, bank in T bits 14-8) after XFPRV and XFSIN, against the blocks XMSG-COMMAND M read
 * on lane 2 (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md; the words in libxmsg
 * extras/tests/vectors/xfabr_lane2.h). Here the program's own ports are the only ones open, so the
 * port and task words are this kernel's; the layout words of the basefield, the hash heads and the
 * whole system table block (the local system 100 only) must be lane 2's word for word. BUGS.md M131. */
static int xfabr(MonContext *ctx, MonNd100 *c, uint16_t bank, uint16_t addr, uint16_t bytes)
{
    nd100_init(c);
    c->t = (uint16_t)(022u | (bank << 8)); c->a = 040000u; c->d = bytes; c->x = addr;
    return run_nd100(ctx, c, 0200) == MON_SUCCESS && !ctx->halt_requested && c->t == 1 && c->a == 040000u
           && c->d == bytes && c->x == addr;
}

static void test_200B_xfabr(MonContext *ctx, MonNd100 *c)
{
    printf("== 200B XFABR (xfabr-lane2-2026-12-13) ==\n");
    /* call 2: one word at 120201B, X8END */
    check(xfabr(ctx, c, 0, 0120201u, 2) && nd100_mem[040000] == lane2_b0_120201[0],
          "xfabr-lane2 call 2: X8END 165510B");
    /* call 4: the basefield block; words +000..+022 and +031..+057 are the layout, as lane 2 */
    check(xfabr(ctx, c, 0, 0120000u, 01000), "xfabr-lane2 call 4: 256 words at 120000B, T 1, A D X as loaded");
    int bad = 0;
    for (unsigned w = 0; w < 256u; w++) {
        const uint16_t got = nd100_mem[040000u + w];
        const unsigned d = w - 0200u;
        uint16_t want = 0u;   /* owner decision 2026-12-13: 0, never read by XMSG-COMMAND */
        if (w >= 0200u && (d <= 022u || (d >= 031u && d <= 057u && d != 037u && d != 040u) || d == 072u))
            want = lane2_b0_120000[w];   /* XBSAV XBBSC (+037, +040): scratch, 0 */
        if (w >= 0200u && d == 060u) want = 0144u;              /* XSYID */
        if (w >= 0200u && (d == 074u || d == 075u)) want = 1u;  /* XSUSE XSMUS */
        if (w >= 0200u && d == 073u) want = 011701u;            /* XSFRE */
        if (w >= 0200u && (d == 0120u || d == 0124u)) want = lane2_b0_120000[w];   /* XTLIM XPLIM */
        if (w >= 0200u && (d == 0113u || d == 0132u || d == 0160u || d == 0165u)) want = lane2_b0_120000[w];
        if (w >= 0200u && (d == 0116u || d == 0117u)) continue;  /* XTUSE XTMAX: this kernel's tasks */
        if (w >= 0200u && (d >= 0121u && d <= 0123u)) continue;  /* XPFRE XPUSE XPMAX: its ports */
        if (got != want && bad++ < 4) printf("  %06o: %06o, want %06o\n", 0120000u + w, got, want);
    }
    check(bad == 0, "xfabr-lane2 call 4: the basefield's layout words as lane 2, the others 0");
    const uint16_t xpuse = nd100_mem[040000u + 0200u + 0122u];
    check(xpuse == 2u && nd100_mem[040000u + 0200u + 0123u] == 2u && nd100_mem[040000u + 0200u + 0121u] == 0160041u,
          "XPUSE XPMAX 2 (the program's two ports), XPFRE the third element 160041B");
    /* call 5: the hash heads at XSHEA, 120522B-120541B: system 100 on head 4 */
    check(xfabr(ctx, c, 0, 0120400u, 01000), "xfabr-lane2 call 5: 256 words at 120400B");
    bad = 0;
    for (unsigned w = 0; w < 256u; w++) {
        const uint16_t want = (w >= 0122u && w < 0142u) ? lane2_b0_120400[w] : 0u;
        if (nd100_mem[040000u + w] != want && bad++ < 4)
            printf("  %06o: %06o, want %06o\n", 0120400u + w, nd100_mem[040000u + w], want);
    }
    check(bad == 0, "xfabr-lane2 call 5: the 16 hash heads as lane 2, the rest 0");
    /* call 6: bank 7, the system table, word for word */
    check(xfabr(ctx, c, 7, 011400u, 01000)
              && memcmp(&nd100_mem[040000], lane2_b7_011400, sizeof lane2_b7_011400) == 0,
          "xfabr-lane2 call 6: bank 7 at 011400B, the system table, as lane 2 word for word");
    /* call 8: the port table: the program's ports 1 and 2, its task block, the free chain */
    check(xfabr(ctx, c, 0, 0160000u, 01000), "xfabr-lane2 call 8: 256 words at 160000B");
    const uint16_t *p1 = &nd100_mem[040000u + 023u];
    const uint16_t *p2 = &nd100_mem[040000u + 032u];
    check(p1[0] == 0 && p1[1] == 0100000u && p1[3] >= 1u && p1[3] <= 126u && p1[4] == 0 && p1[5] == 0 && p1[6] == 0,
          "port 1: XPCHN 0, XPSTA 100000B (5PACT), XPCHK the random part, an empty queue");
    check(p2[0] == 0160023u && p2[2] == p1[2] && p1[2] >= 0152563u && (p1[2] - 0152563u) % 042u == 0u,
          "port 2: XPCHN port 1 (the task's chain), XPTPT the same task block on a 42B step");
    check(nd100_mem[040000u + 041u] == 0160050u && nd100_mem[040000u + 050u] == 0160057u,
          "the free chain: 160041B -> 160050B -> 160057B, as lane 2's 160122B -> 160131B");
    /* call 9: the task block: XTRTA (the background program's RT description, or 0 when not known) */
    const uint16_t tpt = p1[2];
    check(xfabr(ctx, c, 0, 0152400u, 01000), "xfabr-lane2 call 9: 256 words at 152400B");
    const uint16_t *tb = &nd100_mem[040000u + (tpt - 0152400u)];
    check(tb[0] == 0 && tb[1] == 0 && tb[3] == 0160032u && tb[4] == 0,
          "the task block: XTPRT the newest port 160032B, XTCHN XTSTA XTMEM 0 (owner decision 2026-12-13)");
    /* outside every table, and a bank other than 0 and 7: stopped by name */
    nd100_init(c);
    c->t = 022; c->a = 040000u; c->d = 01000; c->x = 0100000u;
    check(run_nd100(ctx, c, 0200) == MON_ERROR && ctx->halt_requested && strstr(ctx->halt_reason, "XFABR") != NULL,
          "XFABR at 100000B (no table there): stopped by name");
    nd100_init(c);
    c->t = 03022; c->a = 040000u; c->d = 01000; c->x = 011400u;
    check(run_nd100(ctx, c, 0200) == MON_ERROR && ctx->halt_requested && strstr(ctx->halt_reason, "bank") != NULL,
          "XFABR in bank 6: stopped by name");
}

/* XFSIN (T 20B), as XMSG-COMMAND L03 calls it at LIST-SYSTEMS (A 0, D 47B, X 0), measured with
 * nd-lang probes MONZW and MONZY on lane 2 (user SYSTEM, background;
 * docs/measurements/xfsin-lane2-2026-12-13.md there): from a program that has not given XFPRV, back
 * at P+1 with T 177751B (XEPRV, -23) and A D X as loaded. After XFPRV A -1 it gives T 1 and A 120200B,
 * an address in XMSG's own area that XMSG-COMMAND then reads with XFABR; that area is not built
 * here, so the privileged call stops by name (BUGS.md M131). */
static void test_200B_xfsin(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSIN (MONZW, MONZY) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 020; c.a = 0; c.d = 047; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 0177751u
              && c.a == 0 && c.d == 047 && c.x == 0,
          "MONZW B: XFSIN without XFPRV: T 177751B (XEPRV), A D X as loaded");
    nd100_init(&c);
    c.t = 036; c.a = 0177777u; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZY B: XFPRV A -1");
    for (int i = 0; i < 2; i++) {   /* XFOPN twice: ports 1 and 2 of this program */
        nd100_init(&c);
        c.t = 012; c.a = 0; c.d = 0; c.x = 0;
        (void)run_nd100(&ctx, &c, 0200);
    }
    nd100_init(&c);
    c.t = 020; c.a = 0; c.d = 047; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 0120200u
              && c.d == 047 && c.x == 0,
          "MONZY C: XFSIN after XFPRV: T 1, A 120200B (the basefield), D X as loaded");
    nd100_init(&c);
    c.t = 020; c.a = 0; c.d = 047; c.x = 014;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0120200u && c.x == 014,
          "xfabr-lane2 call 1: XFSIN with X 14B as XMSG-COMMAND M gives it: T 1, A 120200B");
    test_200B_xfabr(&ctx, &c);
    nd100_init(&c);
    c.t = 036; c.a = 0; c.d = 0; c.x = 0;
    (void)run_nd100(&ctx, &c, 0200);
}

/* XFDMM (T 45B, define maximum memory; COSMOS Programmer Guide ND-60.164.3 4.3: A the bytes the
 * task may own as message space, privileged), measured with nd-lang probes MPAH and MPAI on lane 2
 * (user SYSTEM, background; docs/measurements/round22-lane2-2026-12-13.md section 5 there): without
 * XFPRV back at P+1 with T 177751B (XEPRV) and A D X as loaded; after XFPRV A -1, T 1 and A D X as
 * loaded for A 4000B. */
static void test_200B_xfdmm(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFDMM (MPAH, MPAI) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    nd100_init(&c);
    c.t = 045; c.a = 04000; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 0177751u
              && c.a == 04000 && c.d == 0 && c.x == 0,
          "MPAH B: XFDMM A 4000B without XFPRV: T 177751B (XEPRV), A D X as loaded");
    nd100_init(&c);
    c.t = 036; c.a = 0177777u; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MPAI B: XFPRV A -1");
    nd100_init(&c);
    c.t = 045; c.a = 04000; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 1
              && c.a == 04000 && c.d == 0 && c.x == 0,
          "MPAI C: XFDMM A 4000B after XFPRV: T 1, A D X as loaded");
    /* MONZT: XFGET keeps to the limit (the first id of a fresh kernel, as lane 2's 161610B) */
    static const struct { uint16_t t, a, want_t; int id; const char *what; } zt[] = {
        {045, 0100, 1, 0, "MONZT D: XFDMM A 100B: T 1"},
        {2, 0100, 1, 1, "MONZT E: XFGET 100B within the limit: a message"},
        {2, 1, 0177774u, 0, "MONZT F: XFGET 1 more: T 177774B (XETMM), A as loaded"},
        {3, 0177777u, 1, 0, "MONZT G: XFREL -1"},
        {2, 077, 1, 1, "MONZT H: XFGET 77B: a message"},
        {2, 2, 0177774u, 0, "MONZT I: XFGET 2 more: XETMM"},
        {045, 0, 1, 0, "MONZT J: XFDMM A 0: T 1"},
        {2, 1, 0177774u, 0, "MONZT K: XFGET 1: XETMM"},
        {045, 0177777u, 1, 0, "MONZT L: XFDMM A 177777B: T 1"},
        {2, 040000, 0177753u, 0, "MONZT M: XFGET 40000B: T 177753B (XEILM), the size, not the limit"},
        {2, 010, 1, 1, "MONZV L: XFGET 10B under the limit 177777B: a message"},
    };
    for (size_t i = 0; i < sizeof zt / sizeof zt[0]; i++) {
        nd100_init(&c);
        c.t = zt[i].t; c.a = zt[i].a; c.d = 0; c.x = 0;
        const int ok = run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == zt[i].want_t
                       && c.d == 0 && c.x == 0 && (zt[i].id ? c.a >= 0161610u : c.a == zt[i].a);
        check(ok, zt[i].what);
    }
    nd100_init(&c);
    c.t = 036; c.a = 0; c.d = 0; c.x = 0;
    (void)run_nd100(&ctx, &c, 0200);
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MPAI D: XFDCT");
    mon_xmsg_system_stop();
}

/* XFSCM (T 10B) with A -1, the current message, and D 2, the call that ends TCPP-D02's XFSMC list:
 * nd-lang probe MONZU on lane 2 (user SYSTEM, background; docs/measurements/xfdmm-lane2-2026-12-14.md
 * there). With no current message T 177765B (XENDM), also with ports open; with one (after XFGET) and
 * port 2 not the program's, T 177752B (XEIPN); D 0 (the default port) T 1. A D X as loaded each time. */
static void test_200B_xfscm_current(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSCM A -1 (MONZU) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    static const struct { uint16_t t, a, d, want_t; const char *what; } zu[] = {
        {010, 0177777u, 2, 0177765u, "MONZU A: XFSCM -1 D 2, no current message: T 177765B (XENDM)"},
        {012, 0, 0, 1, "MONZU B: XFOPN"},
        {010, 0177777u, 2, 0177765u, "MONZU C: XFSCM -1 D 2 with a port open, no current: XENDM"},
        {012, 0, 0, 1, "MONZU D: XFOPN"},
        {010, 0177777u, 2, 0177765u, "MONZU E: the same with two ports: XENDM"},
        {2, 022, 0452, 1, "MONZU F: XFGET 22B (D 452B as TCPP gives it)"},
        {010, 0177777u, 2, 0177752u, "MONZU G: XFSCM -1 with a current message and a port not its own (2 on lane 2): T 177752B (XEIPN)"},
        {010, 0177777u, 0, 1, "MONZU H: XFSCM -1 D 0: T 1"},
        {1, 0, 0, 1, "MONZU I: XFDCT"},
    };
    /* Lane 2 gave the ports 7 and 10B, so port 2 was not the program's; ports here are numbered
     * from 1, so a port it does not hold (one above both) stands in for 2 in case G. */
    uint16_t top = 0;
    for (size_t i = 0; i < sizeof zu / sizeof zu[0]; i++) {
        nd100_init(&c);
        c.t = zu[i].t; c.a = zu[i].a; c.d = zu[i].d; c.x = 0;
        if (i == 6) c.d = (uint16_t)(top + 1u);
        const uint16_t d = (uint16_t)c.d;
        const int ok = run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == zu[i].want_t
                       && (zu[i].t != 010 || (c.a == zu[i].a && c.d == d && c.x == 0));
        if (zu[i].t == 012 && c.a > top) top = (uint16_t)c.a;
        check(ok, zu[i].what);
    }
    mon_xmsg_system_stop();
}

static void test_200B_tadadm(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XMSG functions of TADADM and CONNECT-TO (MONYG) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG A: XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 027; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONYG B: XFP2M");
    const uint16_t low = (uint16_t)c.d;
    static const uint16_t prv[3] = {0177777u, 010214u, 0u};
    for (unsigned i = 0; i < 3u; i++) {
        nd100_init(&c);
        c.t = 036; c.a = prv[i]; c.d = 0; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 1
                  && c.a == prv[i] && c.d == 0 && c.x == 0,
              "MONYG C, D, E: XFPRV with A -1, 010214B, 0 from SYSTEM: T 1, A D X as loaded");
    }
    nd100_init(&c);
    c.t = 016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == p1 && c.d == 0
              && c.x == 0,
          "MONYG F: XFPST of an empty port: T 0, A D as loaded, X 0");
    nd100_init(&c);
    c.t = 040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == p1 && c.d == 0
              && c.x == 0,
          "MONYG G: XFRRH of an empty port: T 0, A D X as loaded");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161610, "MONYG H: XFGET 10B");
    nd100_init(&c);
    c.t = 5; c.a = 040502; c.d = 041504; c.x = 042506;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 040502
              && c.d == 041504 && c.x == 042506,
          "MONYG I: XFWHD ABCDEF: T 1, A D X as loaded");
    nd100_init(&c);
    c.t = 011; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.x == 6, "MONYG J: XFMST -1: length 6");
    nd100_init(&c);
    c.t = 4; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 040502 && c.d == 041504 && c.x == 042506,
          "MONYG K: XFRHD -1: the six bytes");
    nd100_init(&c);
    c.t = 0121014; c.a = 0144; c.d = low; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == low
              && c.x == p1,
          "MONYG L: XFSND 121014B (XFSEC XFHIP XFWTF) to an open port: T 1, A 1, D X as loaded, no wait");
    const uint16_t hashed = (uint16_t)(020000u ^ low);
    nd100_init(&c);
    c.t = 016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 3 && c.a == hashed
              && c.d == 0161610 && c.x == 1,
          "MONYG M: XFPST with one queued: T 3 (XMTHI), A the sender hashed, D the id, X 1");
    nd100_init(&c);
    c.t = 040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 3 && c.a == hashed
              && c.d == 0161610 && c.x == 040502,
          "MONYG N: XFRRH: T 3, A the sender hashed, D the id, X bytes 0 and 1");
    nd100_init(&c);
    c.t = 6; c.a = 0300; c.d = 6; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 6 && nd100_mem[0300] == 040502
              && nd100_mem[0302] == 042506,
          "MONYG O: XFREA 6 at 0: the six bytes (XFRRH left them readable from 0)");
    nd100_init(&c);
    c.t = 3; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG P: XFREL -1");
    nd100_init(&c);
    c.t = 046; c.a = 010; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 010 && c.x == 2,
          "MONYG Q: XFALM 2 of 10B: T 1, A D X as loaded");
    nd100_init(&c);
    c.t = 2; c.a = 020;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161616,
          "MONYG R: XFGET 20B after XFALM: 161616B (the two allocated are not free)");
    /* the XSNAM letter of TADADM: 00 42 00 08 FF 07 *TADADM */
    nd100_mem[0400] = 0000102; nd100_mem[0401] = 0000010; nd100_mem[0402] = 0177407;
    nd100_mem[0403] = 0025124; nd100_mem[0404] = 0040504; nd100_mem[0405] = 0040504; nd100_mem[0406] = 0046400;
    nd100_init(&c);
    c.t = 7; c.a = 0400; c.d = 015; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 015, "MONYG S: XFWRI the letter");
    nd100_init(&c);
    c.t = 03014; c.a = 0; c.d = 0; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0
              && c.x == p1,
          "MONYG T: XFSND 003014B (XFROU XFSEC) of the letter: T 1, A 1, D X as loaded");
    nd100_init(&c);
    c.t = 015; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.d == 0161616 && c.x == 4,
          "MONYG U: XFRCV of the answer of XROUT: T 2, the letter's id, X 4");
    {
        /* XSNAM answer: 4 bytes, serial 0, XRSOK, length 0 */
        nd100_init(&c);
        c.t = 6; c.a = 0300; c.d = 010; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 4 && nd100_mem[0300] == 0
                  && nd100_mem[0301] == 0,
              "MONYG V: the answer is 00 00 00 00");
    }
    nd100_init(&c);
    c.t = 3; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG W: XFREL -1");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0161613,
          "MONYG X: XFGET 10B takes the last allocated message first: 161613B");
    nd100_init(&c);
    c.t = 5; c.a = 040502; c.d = 041504; c.x = 042506;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG Y: XFWHD");
    nd100_init(&c);
    c.t = 014; c.a = 0144; c.d = low; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 1, "MONYG Z: XFSND 14B");
    nd100_init(&c);
    c.t = 0100040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == hashed
              && c.d == 0161613 && c.x == 040502,
          "MONYG [: XFRRH 100040B with a message queued: T 1, A hashed, D the id, X bytes 0 and 1");
    nd100_init(&c);
    c.t = 3; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG ]: XFREL -1");
    /* XFRRH with XFWTF on an empty port and no run library to make the wait: stopped by name, as
     * XFRCV does (the wait itself is the XFRCV one, mon_xmsg_wait). */
    nd100_init(&c);
    c.t = 0100040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "XFRRH") != NULL,
          "XFRRH 100040B on an empty port with no wait made: stopped by name");
    /* XSGNI (service 105B): the walk of XROUT's name table. The system row of the local name
     * (port word 1), as lane 2 answered with LANE2 defined (sintranx
     * src/docs/analysis-tadadm-connect-to.md); then the named port *TADADM (MONYG S gave it
     * the name); then the end, parameter 1 a 16-bit 0 (NDInsight XMSG-PROTOCOL.md 9.1.2). */
    mon_xmsg_system_set_name("LANE2");
    {
        static const uint16_t q0[5] = {0000105, 0000006, 0000404, 0000144, 0000000};
        static const uint16_t a0[7] = {0000000, 0000016, 0000404, 0000144, 0000001, 0177005, 0046101};
        for (unsigned step = 0; step < 4u; step++) {
            nd100_init(&c);
            c.t = 2; c.a = 040;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XSGNI: XFGET 40B");
            for (unsigned w = 0; w < 5u; w++) nd100_mem[0400 + w] = q0[w];
            if (step == 1u) nd100_mem[0404] = 2;
            if (step == 2u) { nd100_mem[0403] = 0144; nd100_mem[0404] = (uint16_t)(low + 1u); }
            nd100_init(&c);
            /* step 3: CONNECT-TO's letter with no parameter, 00 45 00 00 (nd-lang
             * docs/measurements/tad-login-lane2-2026-12-07.md section 6 item 1) */
            if (step == 3u) nd100_mem[0401] = 0;
            c.t = 7; c.a = 0400; c.d = step == 3u ? 4 : 012; c.x = 0;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XSGNI: XFWRI the letter");
            nd100_init(&c);
            c.t = 03014; c.a = 0; c.x = p1;
            check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1,
                  "XSGNI: XFSND 003014B");
            nd100_init(&c);
            c.t = 015; c.a = p1;
            const int got = run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2;
            const uint16_t len = (uint16_t)c.x;
            memset(&nd100_mem[0500], 0, 40);
            nd100_init(&c);
            c.t = 6; c.a = 0500; c.d = 040; c.x = 0;
            (void)run_nd100(&ctx, &c, 0200);
            if (step == 0u || step == 3u) {
                int same = got && len == 022;
                for (unsigned w = 0; w < 7u; w++) same = same && nd100_mem[0500 + w] == a0[w];
                same = same && nd100_mem[0507] == 047105 && nd100_mem[0510] == 031000;
                check(same, step == 0u ? "XSGNI 100/0: 00 00 00 0E 01 04 00 64 00 01 FE 05 LANE2 00"
                                       : "XSGNI with no parameter (00 45 00 00): the local system row, as lane 2");
            } else if (step == 1u) {
                check(got && len == 024 && nd100_mem[0501] == 020 && nd100_mem[0503] == 0144
                          && nd100_mem[0504] == low && nd100_mem[0505] == 0177007 && nd100_mem[0506] == 025124,
                      "XSGNI 100/2: the port named *TADADM, its magic, FE 07 *TADADM 00");
            } else {
                check(got && len == 010 && nd100_mem[0500] == 0 && nd100_mem[0501] == 4 && nd100_mem[0502] == 0402
                          && nd100_mem[0503] == 0,
                      "XSGNI past the last: 00 00 00 04 01 02 00 00");
            }
            nd100_init(&c);
            c.t = 3; c.a = 0177777;
            (void)run_nd100(&ctx, &c, 0200);
        }
    }
    mon_xmsg_system_set_name("");
    /* XFPRV from a user other than SYSTEM: refused, T 177750B (XEPVR), nd-lang probe MXRK on lane 2
     * (test_200B_xfprv_other_user) */
    (void)snprintf(ses->user, sizeof ses->user, "%s", "GUEST");
    nd100_init(&c);
    c.t = 036; c.a = 010214;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177750u && c.a == 010214,
          "XFPRV from user GUEST: T 177750B (XEPVR), A as loaded");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    /* XFM2P (T 26B) of the magic number of a port closed with XFCLS, on the ND-100 door: nd-lang
     * probes MONMP and MONMQ on lane 2 (docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md):
     * back at P+1 with T 177755B (XEIMA) and A, D and X as loaded (X 12345B in MONMQ). */
    {
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONMQ: XFOPN");
        const uint16_t mq_port = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 027; c.a = mq_port;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONMQ: XFP2M of the port");
        const uint16_t mq_hi = (uint16_t)c.a, mq_lo = (uint16_t)c.d;
        nd100_init(&c);
        c.t = 013; c.a = mq_port;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONMQ: XFCLS of the port");
        nd100_init(&c);
        c.t = 026; c.a = mq_hi; c.d = mq_lo; c.x = 012345;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 0177755
                  && c.a == mq_hi && c.d == mq_lo && c.x == 012345,
              "ND-100 200B XFM2P of a closed port: P+1, T 177755B (XEIMA), A D X as loaded (MONMQ)");
        /* Port field 0 (a system), nd-lang probe MONMR on lane 2 (docs/measurements/
         * cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 3): A 144B D 1 X 12345B (what COS-CONN-TO-E02
         * asks at C-T: LIST-SYSTEMS), A 144B D 0, A 145B D 1 and A 0 D 1 each came back at P+1 with T 3,
         * A 0, D the system and X 177777B (the carved MFM2P 126777B-127006B). */
        {
            static const uint16_t mr[4][3] = {{0144, 1, 012345}, {0144, 0, 0}, {0145, 1, 0}, {0, 1, 0}};
            for (int i = 0; i < 4; i++) {
                nd100_init(&c);
                c.t = 026; c.a = mr[i][0]; c.d = mr[i][1]; c.x = mr[i][2];
                check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 3
                          && c.a == 0 && c.d == mr[i][0] && c.x == 0177777,
                      "ND-100 200B XFM2P with port field 0: P+1, T 3, A 0, D the system, X 177777B (MONMR C-F)");
            }
        }
        /* A local open port of this program (background, terminal 1, BAK01 023337B): MONMP, MONMQ and
         * MONMR G gave T 1, A the port, D 144B, X 000331B = (023337B - 012071B) / 26B, the RT index of
         * the port owner's RT description (MFM2P 127017B-127040B; DUMMY 012071B is RT index 0). */
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONMR A: XFOPN");
        const uint16_t mr_port = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 027; c.a = mr_port;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONMR B: XFP2M of the port");
        const uint16_t mr_hi = (uint16_t)c.a, mr_lo = (uint16_t)c.d;
        nd100_init(&c);
        c.t = 026; c.a = mr_hi; c.d = mr_lo; c.x = 012345;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 1
                  && c.a == mr_port && c.d == 0144 && c.x == 0331,
              "ND-100 200B XFM2P of a local open port: T 1, A the port, D 144B, X 331B, the owner's RT index (MONMP, MONMR G)");
        nd100_init(&c);
        c.t = 013; c.a = mr_port;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONMR H: XFCLS of the port");
    }
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYG ^: XFDCT");
    mon_xmsg_system_stop();
}

/* XFSMC (T 44B, start multi-call), as nd-lang probes MONZX and MONZZ measured it on lane 2 (user
 * SYSTEM, background; docs/measurements/xfsmc-lane2-2026-12-14.md there). The lists are laid out as
 * in MONZX: L1 (2 calls) at 1000B, L2 (3) right after it, L3 (2) after L2, so L1 run with X 6 runs
 * into L2. Lane 2 gave port 7 and first id 161610B; here they are compared by difference. */
static void test_200B_xfsmc(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSMC (MONZX, MONZZ) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZX A: XFOPN");
    const uint16_t port = (uint16_t)c.a;
    /* the first free id, taken and given back, so the lists start from it as on lane 2 */
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFGET 10B: the first free id");
    const uint16_t id0 = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 3; c.a = id0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFREL of it");
    static const uint16_t lists[] = {
        2, 010, 0, 0,   7, 02000, 6, 0,                   /* L1 at 1000B */
        2, 010, 0, 0,   3, 0, 0, 0,   2, 020, 0, 0,       /* L2 at 1010B */
        015, 0, 0, 0,   2, 010, 0, 0                      /* L3 at 1024B, A the port */
    };
    memcpy(&nd100_mem[01000], lists, sizeof lists);
    nd100_mem[01025] = port;
    nd100_mem[02000] = 040502u; nd100_mem[02001] = 041504u; nd100_mem[02002] = 042506u;   /* ABCDEF */
    nd100_init(&c);
    c.t = 044; c.a = 01000; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 02000u
              && c.d == 6 && c.x == 0,
          "MONZX B: XFSMC L1 X 2: T 1, A D X of the last call (XFWRI: A the buffer, D 6, X 0)");
    nd100_init(&c);
    c.t = 011; c.a = 0177777u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0 && c.d == 0 && c.x == 6,
          "MONZX C: XFMST -1: the list's XFGET made the message current, its XFWRI wrote 6 bytes");
    nd100_init(&c);
    c.t = 3; c.a = 0177777u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZX D: XFREL -1");
    nd100_init(&c);
    c.t = 044; c.a = 01010; c.x = 3;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772u && c.a == 0 && c.d == 0 && c.x == 0,
          "MONZX E: XFSMC L2 X 3: XFREL 0 ends the list, T 177772B (XEIBP), A D X as it loaded them");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == id0 + 3u,
          "MONZX F: XFGET 10B gets the second id: the third call of L2 was not run");
    const uint16_t f = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 044; c.a = 01000; c.x = 6;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772u && c.a == 0 && c.d == 0 && c.x == 0,
          "MONZX G: XFSMC L1 X 6 runs into L2 and ends at its XFREL 0 (T 177772B)");
    nd100_init(&c);
    c.t = 044; c.a = 01000; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772u && c.a == 0 && c.d == 0 && c.x == 0,
          "MONZX H: XFSMC X 0 runs the last list again");
    nd100_init(&c);
    c.t = 044; c.a = 0; c.x = 0177777u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0177772u && c.a == 0 && c.d == 0 && c.x == 0,
          "MONZX I: XFSMC X 177777B with A 0 runs the last list again");
    nd100_init(&c);
    c.t = 044; c.a = 01024; c.x = 2;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.a == port && c.d == 0 && c.x == 0,
          "MONZX J: XFSMC L3 X 2: the empty XFRCV ends the list, T 0, A D X as loaded");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == f + 7u * 3u,
          "MONZX K: XFGET 10B: G, H and I took two ids each, J none (lane 2 161613B -> 161640B)");
    /* MONZZ: the largest list (XFDUM calls, four 0 words each) */
    memset(&nd100_mem[03000], 0, 4u * 0200u * sizeof nd100_mem[0]);
    nd100_init(&c);
    c.t = 044; c.a = 03000; c.x = 010u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 010214u
              && c.d == 006707u,
          "MONZZ: XFSMC of the largest list measured: T A D of its last XFDUM");
    for (uint16_t n = 012u; n <= 0177u; n = (uint16_t)(n == 012u ? 014u : n == 014u ? 020u : n == 0100u ? 0177u : n * 2u)) {
        nd100_init(&c);
        c.t = 044; c.a = 03000; c.x = n;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177726u && c.a == 03000u
                  && c.d == 0 && c.x == n,
              "MONZZ D-I: XFSMC of 12B to 177B calls: T 177726B (XETMU), A D X as loaded");
        if (n == 0177u) break;
    }
    nd100_mem[03000] = 044;
    nd100_init(&c);
    c.t = 044; c.a = 03000; c.x = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "XFSMC") != NULL,
          "an XFSMC in the list: stopped by name");
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZX L: XFDCT");
    mon_xmsg_system_stop();
}

/* TELNET-CLIEN-D01's XFSMC list (and FTP-CLIEN-D01's): XFGET, XFSCM -1 of its port, XFWRI 10007B
 * of an XSLET letter to "*TCP", XFSND 003014B (XFROU + XFSEC) with A 4 and D 4. XFROU ignores the
 * magic number in A D (COSMOS Programmer Guide ND-60.164.3, XFROU). nd-lang probe MONZS on lane 2
 * with no TCP server running (docs/measurements/xfsnd-xfrou-magic-lane2-2026-12-14.md there):
 * the list T 1, A 1, D 4, X the port, as with A 0; XFRCV then gave the letter back, T 2 (XMROU),
 * X 22B, byte 1 2 (XRUNN) and every other byte as sent. */
static void test_200B_xfsnd_rou_magic(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSND 003014B with A 4 D 4 in an XFSMC list (MONZS) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012; c.a = 012; c.d = 0177777u; c.x = 0220;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZS A: XFOPN");
    nd100_init(&c);
    c.t = 012; c.a = 012; c.d = 0177777u; c.x = 0220;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZS B: XFOPN");
    const uint16_t port = (uint16_t)c.a;
    static const uint16_t letter[9] = {067501u, 6u, 0177404u, 025124u, 041520u, 0u, 0123321u, 0135575u, 010u};
    memcpy(&nd100_mem[02000], letter, sizeof letter);
    const uint16_t list[16] = {2, 022, 02000, 0,   010, 0177777u, port, 0,
                               010007u, 02000, 022, 0,   03014u, 4, 4, port};
    memcpy(&nd100_mem[01000], list, sizeof list);
    nd100_init(&c);
    c.t = 044; c.a = 01000; c.x = 4;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 4
              && c.x == port,
          "MONZS C: XFSMC of the client's list: T 1, A 1, D 4, X the port (the XFSND, as with A 0)");
    nd100_init(&c);
    c.t = 015; c.a = port;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2 && c.x == 022,
          "MONZS D: XFRCV: the letter back, T 2 (XMROU), X 22B");
    memset(&nd100_mem[03000], 0, 16u * sizeof nd100_mem[0]);
    nd100_init(&c);
    c.t = 6; c.a = 03000; c.d = 022;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 03000u && c.d == 022,
          "MONZS E: XFREA of 22B bytes: T 1, A D as loaded");
    check(nd100_mem[03000] == 067402u && memcmp(&nd100_mem[03001], &letter[1], 8u * sizeof letter[0]) == 0,
          "MONZS E: byte 1 is 2 (XRUNN), every other byte as sent");
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZS J: XFDCT");
    mon_xmsg_system_stop();
}

/* XFGET with bit 15 of T (XFWTF, T 100002B), the call IDB-XREF makes (A 36B, D 6057B, X 100000B):
 * nd-lang probe MXRB on lane 2 (docs/measurements/xmsg-round3-lane2-2026-12-14.md there), message
 * space free: as XFGET T 2 - T 1, A the message, D and X as loaded (D, E, F). */
static void test_200B_xfget_wtf(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFGET 100002B (MXRB) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MXRB B: XFOPN");
    nd100_init(&c);
    c.t = 2; c.a = 036; c.d = 06057; c.x = 0100000u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.d == 06057 && c.x == 0100000u,
          "MXRB D: XFGET T 2: T 1, D X as loaded");
    const uint16_t first = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 0100002u; c.a = 036; c.d = 06057; c.x = 0100000u;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == first + 3u
              && c.d == 06057 && c.x == 0100000u,
          "MXRB E: XFGET T 100002B: T 1, A the next message (161613B after 161610B), D X as loaded");
    nd100_init(&c);
    c.t = 0100002u; c.a = 036;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == first + 6u
              && c.d == 0 && c.x == 0,
          "MXRB F: XFGET T 100002B D 0 X 0: T 1, A 161616B");
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XFDCT");
    mon_xmsg_system_stop();
}

/* One XFOPN (T 12B) or XFCLS (T 13B) with A as given; returns the call's T, *a its A. */
static uint16_t xmsg_call(MonContext *ctx, uint16_t t, uint16_t a_in, uint16_t *a_out)
{
    MonNd100 c;
    nd100_init(&c);
    c.t = t; c.a = a_in; c.d = 0; c.x = 0;
    if (run_nd100(ctx, &c, 0200) != MON_SUCCESS || ctx->halt_requested) return 0177777u;
    if (a_out) *a_out = (uint16_t)c.a;
    return (uint16_t)c.t;
}

/* XFCLS of port 0, nd-lang probe MXRE on lane 2 (docs/measurements/xmsg-round4-lane2-2026-12-14.md):
 * it closes the task's port opened last that is still open; with none open T 177743B (XENDP). */
static void test_200B_xfcls_port0(void)
{
    MonContext ctx;
    uint16_t p1 = 0, p2 = 0, p3 = 0, a = 0;
    printf("== 200B XFCLS of port 0 (MXRE) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    check(xmsg_call(&ctx, 012, 0, &p1) == 1 && xmsg_call(&ctx, 012, 0, &p2) == 1 &&
              xmsg_call(&ctx, 012, 0, &p3) == 1,
          "MXRE A-C: three XFOPN");
    check(xmsg_call(&ctx, 013, p2, &a) == 1 && a == p2, "MXRE D: XFCLS of the middle port");
    check(xmsg_call(&ctx, 013, 0, &a) == 1 && a == 0, "MXRE E: XFCLS 0: T 1, A as loaded");
    check(xmsg_call(&ctx, 013, p3, &a) == 0177752u, "MXRE E: it closed the port opened last (XFCLS of it XEIPN)");
    check(xmsg_call(&ctx, 013, 0, &a) == 1, "MXRE F: XFCLS 0 again: T 1");
    check(xmsg_call(&ctx, 013, p1, &a) == 0177752u, "MXRE G: it closed the first port");
    check(xmsg_call(&ctx, 013, 0, &a) == 0177743u && a == 0, "MXRE H: none open: T 177743B (XENDP), A as loaded");
    check(xmsg_call(&ctx, 012, 0, &p1) == 1 && xmsg_call(&ctx, 012, 0, &p2) == 1, "MXRE I-J: two XFOPN");
    check(xmsg_call(&ctx, 013, p2, &a) == 1, "MXRE K: XFCLS of the port opened last");
    check(xmsg_call(&ctx, 013, 0, &a) == 1, "MXRE L: XFCLS 0: T 1");
    check(xmsg_call(&ctx, 013, p1, &a) == 0177752u, "MXRE M: it closed the other port");
    check(xmsg_call(&ctx, 013, 0, &a) == 0177743u, "MXRE N: none open: T 177743B");
    check(xmsg_call(&ctx, 1, 0, NULL) == 1, "XFDCT");
    mon_xmsg_system_stop();
}

/* One MON 200B call with T A D X as given; the registers after it in *c. MON_SUCCESS or not. */
static int xmsg_call4(MonContext *ctx, MonNd100 *c, uint16_t t, uint16_t a, uint16_t d, uint16_t x)
{
    nd100_init(c);
    c->t = t; c->a = a; c->d = d; c->x = x;
    return run_nd100(ctx, c, 0200) == MON_SUCCESS && !ctx->halt_requested;
}

/* XFGET 10B, XFWHD ABCDEF, XFSND (T as given) to port to (its magic through XFP2M) from port from. */
static int xmsg_letter_to(MonContext *ctx, uint16_t t, uint16_t to, uint16_t from)
{
    MonNd100 c;
    if (!xmsg_call4(ctx, &c, 027, to, 0, 0) || c.t != 1) return 0;
    const uint16_t ma = (uint16_t)c.a, md = (uint16_t)c.d;
    if (!xmsg_call4(ctx, &c, 2, 010, 0, 0) || c.t != 1) return 0;
    if (!xmsg_call4(ctx, &c, 5, 040502u, 041504u, 042506u) || c.t != 1) return 0;
    return xmsg_call4(ctx, &c, t, ma, md, from) && c.t == 1;
}

/* XFGST (T 17B, Communication Guide ND-60.134.2 4.3.1.4), nd-lang probes MXRJ, MXRL, MXRM on lane 2
 * (user SYSTEM, background; docs/measurements/xmsg-round5-lane2-2026-12-14.md section 2): it looks at
 * the program's ports in the order opened last first, starting after the port in A (A 0: the default
 * port, the one opened last), round to that port itself. Found: T 1, A the port, D the message's type,
 * X the queue length on that port. None: T 0, X 0, A D as loaded. A port not open: T 177752B
 * (XEIPN), A D X as loaded. */
static void test_200B_xfgst(void)
{
    MonContext ctx; MonNd100 c;
    uint16_t p1 = 0, p2 = 0, p3 = 0, p4 = 0, p5 = 0, a = 0;
    printf("== 200B XFGST (MXRJ, MXRL, MXRM) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    check(xmsg_call(&ctx, 012, 0, &p1) == 1 && xmsg_call(&ctx, 012, 0, &p2) == 1 && xmsg_call(&ctx, 012, 0, &p3) == 1
              && xmsg_call(&ctx, 012, 0, &p4) == 1,
          "MXRL A-D: four XFOPN");
    check(xmsg_call(&ctx, 013, p2, &a) == 1 && xmsg_call(&ctx, 012, 0, &p5) == 1 && p5 == p2,
          "MXRL E, F: XFCLS of the second, XFOPN gives it again");
    check(xmsg_call4(&ctx, &c, 017, 0, 055, 0123) && c.t == 0 && c.a == 0 && c.d == 055 && c.x == 0,
          "MXRM D: none waiting, A 0: T 0, X 0, A D as loaded");
    check(xmsg_call4(&ctx, &c, 017, p1, 055, 0123) && c.t == 0 && c.a == p1 && c.d == 055 && c.x == 0,
          "MXRM E: none waiting, A a port: T 0, X 0, A D as loaded");
    check(xmsg_letter_to(&ctx, 014, p3, p5) && xmsg_letter_to(&ctx, 014, p1, p5) && xmsg_letter_to(&ctx, 014, p1, p5),
          "MXRL G-Q: one letter to the third port, two to the first");
    check(xmsg_call4(&ctx, &c, 017, p5, 0, 0) && c.t == 1 && c.a == p3 && c.d == 1 && c.x == 1,
          "MXRL R: after the port opened last: the third (opened-last order), T 1, D type 1, X 1");
    check(xmsg_call4(&ctx, &c, 017, 0, 0, 0) && c.t == 1 && c.a == p3, "MXRL S: A 0: after the default port");
    check(xmsg_call4(&ctx, &c, 017, p4, 0, 0) && c.t == 1 && c.a == p3, "MXRL T: after the fourth");
    check(xmsg_call4(&ctx, &c, 017, p3, 055, 0123) && c.t == 1 && c.a == p1 && c.d == 1 && c.x == 2,
          "MXRL U: after the third: the first, X 2 (its queue)");
    check(xmsg_call4(&ctx, &c, 017, p1, 0, 0) && c.t == 1 && c.a == p3, "MXRL V: after the first: round to the third");
    check(xmsg_call4(&ctx, &c, 017, 013, 0, 0) && c.t == 0177752u && c.a == 013 && c.d == 0 && c.x == 0,
          "MXRL W: a port not open: T 177752B (XEIPN), A D X as loaded");
    check(xmsg_call(&ctx, 1, 0, NULL) == 1, "XFDCT");
    check(xmsg_call(&ctx, 012, 0, &p1) == 1 && xmsg_call(&ctx, 012, 0, &p2) == 1, "MXRM A, B: two XFOPN");
    check(xmsg_letter_to(&ctx, 020014u, p2, p1), "MXRM F-H: an XFHIP letter to the second");
    check(xmsg_call4(&ctx, &c, 017, 0, 055, 0123) && c.t == 1 && c.a == p2 && c.d == 3 && c.x == 1,
          "MXRM I: T 1, A the port, D 3 (XMTHI), X 1");
    check(xmsg_call4(&ctx, &c, 0100017u, 0, 055, 0123) && c.t == 1 && c.a == p2 && c.d == 3 && c.x == 1,
          "MXRM J: XFWTF with one waiting: the same");
    check(xmsg_call4(&ctx, &c, 040017u, 0, 055, 0123) && c.t == 1 && c.a == p2 && c.d == 3 && c.x == 1,
          "MXRM K: XFWAK with one waiting: the same");
    check(xmsg_call(&ctx, 1, 0, NULL) == 1, "XFDCT");
    mon_xmsg_system_stop();
}

/* XFPRV (T 36B) from a background program of a user other than SYSTEM, nd-lang probe MXRK on lane 2
 * as UTILITY, LANE2 and RONNY (docs/measurements/xmsg-round5-lane2-2026-12-14.md section 3): A -1 and
 * A 010214B give T 177750B (XEPVR, -24, "Privilege request refused"), A D X as loaded, and XFSIN after
 * it still gives XEPRV; A 0 gives T 1. */
static void test_200B_xfprv_other_user(void)
{
    MonContext ctx; MonNd100 c;
    uint16_t p1 = 0;
    printf("== 200B XFPRV as another user (MXRK) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "UTILITY");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    check(xmsg_call(&ctx, 012, 0, &p1) == 1, "MXRK A: XFOPN");
    const uint16_t forms[2] = {0177777u, 010214u};
    for (int i = 0; i < 2; i++) {
        check(xmsg_call4(&ctx, &c, 036, forms[i], 0, 0) && c.t == 0177750u && c.a == forms[i] && c.d == 0 && c.x == 0,
              "MXRK C, G: XFPRV A not 0: T 177750B (XEPVR), A D X as loaded");
        check(xmsg_call4(&ctx, &c, 020, 0, 047, 0) && c.t == 0177751u, "MXRK D, H: XFSIN still XEPRV");
    }
    check(xmsg_call4(&ctx, &c, 036, 0, 0, 0) && c.t == 1 && c.a == 0, "MXRK E: XFPRV A 0: T 1");
    check(xmsg_call(&ctx, 1, 0, NULL) == 1, "XFDCT");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_stop();
}

/* XFSND 021014B (XFSEC + XFHIP, no XFWTF) to an open port of this system, the form COS-CONN-TO-E02
 * sends from its ESCAPE handler: nd-lang probe MONYT (MONYG with that case L) on lane 2 answered as
 * 121014B - T 1, A 1, D X as loaded - and the message was queued as XMTHI, type 3 (M, N)
 * (docs/measurements/xmsg-tadadm-functions-2026-12-06.md there, section MONYT). */
static void test_200B_xfsnd_hip_local(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSND 021014B to a port of this system (MONYT) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYT A: XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 027; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONYT B: XFP2M");
    const uint16_t low = (uint16_t)c.d;
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYT H: XFGET 10B");
    nd100_init(&c);
    c.t = 5; c.a = 040502; c.d = 041504; c.x = 042506;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYT I: XFWHD ABCDEF");
    nd100_init(&c);
    c.t = 021014; c.a = 0144; c.d = low; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == low
              && c.x == p1,
          "MONYT L: XFSND 021014B (XFSEC XFHIP) to an open port: T 1, A 1, D X as loaded");
    nd100_init(&c);
    c.t = 016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 3
              && c.a == (uint16_t)(020000u ^ low) && c.x == 1,
          "MONYT M: XFPST with one queued: T 3 (XMTHI), A the sender hashed, X 1");
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYT ^: XFDCT");
    mon_xmsg_system_stop();
}

/* XFSND to magic number -1, the form COS-CONN-TO-E02 sends from its ESCAPE handler (XFSCM of a message
 * it received, XFWRI, XFSND 021014B with A D = -1): nd-lang probe MONZA on lane 2
 * (docs/measurements/xmsg-tadadm-functions-2026-12-06.md there, section MONZA). P2 and P3 each sent one
 * message to P1; P1 received both, set the first current again and sent it to -1: T 1, A 1, D X as
 * loaded, and it reached P2, the first message's own sender, not P3, the last one received (Q, R). A
 * message from XFGET, never received, sent to -1 reached P1 itself as type 2: not built, stops by name. */
static void test_200B_xfsnd_last_sender(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFSND to -1, the message's own sender (MONZA) ==\n");
    MonSession *ses = mon_session();
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    uint16_t port[3], low[3];
    for (int i = 0; i < 3; i++) {
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA A-C: XFOPN");
        port[i] = (uint16_t)c.a;
    }
    for (int i = 0; i < 3; i++) {
        nd100_init(&c);
        c.t = 027; c.a = port[i];
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONZA D-F: XFP2M");
        low[i] = (uint16_t)c.d;
    }
    for (int i = 1; i < 3; i++) {
        nd100_init(&c);
        c.t = 2; c.a = 010;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA G, J: XFGET 10B");
        nd100_init(&c);
        c.t = 5; c.a = 040502; c.d = 041504; c.x = 042506;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA H, K: XFWHD");
        nd100_init(&c);
        c.t = 014; c.a = 0144; c.d = low[0]; c.x = port[i];
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA I, L: XFSND 14B to P1");
    }
    uint16_t first = 0;
    for (int i = 1; i < 3; i++) {
        nd100_init(&c);
        c.t = 015; c.a = port[0];
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == (uint16_t)(020000u ^ low[i]),
              "MONZA M, N: XFRCV P1: T 1, A the sender hashed (P2, then P3)");
        if (i == 1) first = (uint16_t)c.d;
    }
    nd100_init(&c);
    c.t = 010; c.a = first; c.d = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA O: XFSCM the first message, port P1");
    nd100_init(&c);
    c.t = 021014; c.a = 0177777; c.d = 0177777; c.x = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0177777
              && c.x == port[0],
          "MONZA P: XFSND 021014B to -1: T 1, A 1, D X as loaded");
    nd100_init(&c);
    c.t = 016; c.a = port[1];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 3 && c.a == (uint16_t)(020000u ^ low[0])
              && c.d == first && c.x == 1,
          "MONZA Q: XFPST P2: the first message is there, T 3 (XMTHI), A P1 hashed, X 1");
    nd100_init(&c);
    c.t = 016; c.a = port[2];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.x == 0, "MONZA R: XFPST P3: empty");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZA U: XFGET 10B");
    nd100_init(&c);
    c.t = 021014; c.a = 0177777; c.d = 0177777; c.x = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_ERROR && ctx.halt_requested,
          "MONZA V: XFSND to -1 of a message never received: stopped by name (lane 2: to P1 as type 2, not built)");
    nd100_init(&c);
    c.t = 1;
    (void)run_nd100(&ctx, &c, 0200);
    mon_xmsg_system_stop();

    /* MONZD: a received XMTHI message (P2 sent it with 021014B) sent to -1 with 001014B, COS-CONN-TO-E02's
     * form after the log-in: T 1, A 1, D X as loaded; it reached P2 as XMTNO, P1 stayed empty. */
    printf("== 200B XFSND to -1 of a received XMTHI message (MONZD) ==\n");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    for (int i = 0; i < 2; i++) {
        nd100_init(&c);
        c.t = 012;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZD A, B: XFOPN");
        port[i] = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 027; c.a = port[i];
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZD C, D: XFP2M");
        low[i] = (uint16_t)c.d;
    }
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZD E: XFGET 10B");
    nd100_init(&c);
    c.t = 021014; c.a = 0144; c.d = low[0]; c.x = port[1];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONZD G: XFSND 021014B to P1 from P2");
    nd100_init(&c);
    c.t = 015; c.a = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 3, "MONZD H: XFRCV P1: T 3 (XMTHI)");
    const uint16_t hi = (uint16_t)c.d;
    nd100_init(&c);
    c.t = 01014; c.a = 0177777; c.d = 0177777; c.x = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1 && c.d == 0177777
              && c.x == port[0],
          "MONZD I: XFSND 001014B to -1 of the XMTHI message: T 1, A 1, D X as loaded");
    nd100_init(&c);
    c.t = 016; c.a = port[1];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == (uint16_t)(020000u ^ low[0]) && c.d == hi
              && c.x == 1,
          "MONZD J: XFPST P2: T 1 (XMTNO), A P1 hashed, the message, X 1");
    nd100_init(&c);
    c.t = 016; c.a = port[0];
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 0 && c.x == 0, "MONZD K: XFPST P1: empty");
    nd100_init(&c);
    c.t = 1;
    (void)run_nd100(&ctx, &c, 0200);
    mon_xmsg_system_stop();
}

/* XFPRV from an RT program, and XFPST and XFRRH with XFWAK (CONNECT-TO's main loop), as nd-lang
 * probes MONYH, MONYI and MONYJ measured them on lane 2, each run as an RT program of user SYSTEM
 * (docs/measurements/xmsg-rt-xfprv-xfwak-2026-12-06.md there). */
/* The RT host's wake-up hook (MonRtHost.woken): counts the calls. */
static int woken_calls;
static MonRtProgram *woken_prog;
static void count_woken(void *context, MonRtProgram *p) { (void)context; woken_calls++; woken_prog = p; }

static void test_200B_tadadm_rt(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFPRV from an RT program, XFPST and XFRRH with XFWAK (MONYH, MONYI, MONYJ) ==\n");
    MonSession *ses = mon_session();
    mon_rt_forget();
    MonRtProgram *rtp = NULL;
    char why[128];
    check(mon_rt_declare("MONYJ", &rtp, why, sizeof why) == 0, "MONYJ: declared");
    rtp->running = 1;                      /* RT started it */
    const MonRtHost host = {.woken = count_woken};
    mon_rt_set_host(&host);
    woken_calls = 0; woken_prog = NULL;
    MonRtProgram *const old_rt = ses->rt_program;
    ses->rt_program = rtp;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    const MonXmsgTask task = mon_xmsg_session_task(ses);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYH A: XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 027; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && c.a == 0144, "MONYH B: XFP2M");
    const uint16_t low = (uint16_t)c.d;
    static const uint16_t prv[2] = {0177777u, 0u};
    for (unsigned i = 0; i < 2u; i++) {
        nd100_init(&c);
        c.t = 036; c.a = prv[i]; c.d = 0; c.x = 0;
        check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.t == 1
                  && c.a == prv[i] && c.d == 0 && c.x == 0,
              "MONYH C, D: XFPRV with A -1 and 0 from an RT program: T 1, A D X as loaded");
    }
    nd100_init(&c);
    c.t = 040016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == p1 && c.d == 0
              && c.x == 0,
          "MONYH E: XFPST+XFWAK of an empty port: T 0, A D as loaded, X 0");
    check(mon_xmsg_port_wake(mon_xmsg_system(), task, p1) == 1,
          "MONYL X, MONYM X: XFPST+XFWAK of an empty port sets the wake-up bit (in MONYI the XFRRH with no option after it cleared it, as in MONYM Q)");
    nd100_init(&c);
    c.t = 040040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == p1 && c.d == 0
              && c.x == 0,
          "MONYH F: XFRRH+XFWAK of an empty port: T 0, A D X as loaded");
    check(mon_xmsg_port_wake(mon_xmsg_system(), task, p1) == 1,
          "MONYJ: XFRRH+XFWAK of an empty port sets the wake-up bit (a message then started the program again)");
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYH G: XFGET 10B");
    const uint16_t id = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 5; c.a = 040502; c.d = 041504; c.x = 042506;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYH H: XFWHD ABCDEF");
    nd100_init(&c);
    c.t = 014; c.a = 0144; c.d = low; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == 1,
          "MONYH I: XFSND 14B to the open port: T 1, A 1");
    check(woken_calls == 1 && woken_prog == rtp && rtp->repeat == 1,
          "MONYJ I: the message to the port whose wake-up bit the running RT program set tells the host once, REPEAT set");
    const uint16_t hashed = (uint16_t)(020000u ^ low);
    nd100_init(&c);
    c.t = 040016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == hashed
              && c.d == id && c.x == 1,
          "MONYH J: XFPST+XFWAK with one queued: T 1, A the sender hashed, D the id, X 1");
    nd100_init(&c);
    c.t = 040040; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == hashed
              && c.d == id && c.x == 040502,
          "MONYH K: XFRRH+XFWAK with one queued: T 1, A the sender hashed, D the id, X bytes 0 and 1");
    nd100_init(&c);
    c.t = 6; c.a = 0300; c.d = 6; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1 && nd100_mem[0300] == 040502
              && nd100_mem[0302] == 042506,
          "MONYH L: XFREA 6 at 0: the six bytes");
    nd100_init(&c);
    c.t = 3; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYH M: XFREL -1");
    nd100_init(&c);
    c.t = 040016; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == p1 && c.x == 0,
          "MONYH N: XFPST+XFWAK of the port emptied again: T 0, A as loaded, X 0");
    nd100_init(&c);
    c.t = 1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYH O: XFDCT");
    check(woken_calls == 1, "MONYH: no other message woke the program");
    {
        const uint16_t regs[8] = {0};
        mon_rt_ended(rtp, regs);
        check(rtp->repeat == 0 && !rtp->running, "mon_rt_ended clears REPEAT");
    }

    /* Not measured: a message to the woken port of an RT program that is not running, and a host
     * that takes no wake-up. Both stop the sender's call by name. */
    for (int k = 0; k < 2; k++) {
        rtp->running = (k == 0) ? 0 : 1;
        if (k == 1) mon_rt_set_host(NULL);
        nd100_init(&c);
        c.t = 012;
        (void)run_nd100(&ctx, &c, 0200);
        const uint16_t port = (uint16_t)c.a;
        nd100_init(&c);
        c.t = 027; c.a = port;
        (void)run_nd100(&ctx, &c, 0200);
        const uint16_t lo = (uint16_t)c.d;
        nd100_init(&c);
        c.t = 040040; c.a = port;
        (void)run_nd100(&ctx, &c, 0200);
        nd100_init(&c);
        c.t = 2; c.a = 010;
        (void)run_nd100(&ctx, &c, 0200);
        nd100_init(&c);
        c.t = 014; c.a = 0144; c.d = lo; c.x = port;
        check(run_nd100(&ctx, &c, 0200) != MON_SUCCESS || ctx.halt_requested,
              k == 0 ? "XFSND to the woken port of an RT program that is not running stops by name"
                     : "XFSND to a woken RT port with no host wake-up hook stops by name");
        nd100_init(&c);
        c.t = 1;
        (void)run_nd100(&ctx, &c, 0200);
    }
    mon_xmsg_system_stop();
    mon_rt_set_host(NULL);
    mon_rt_forget();
    ses->rt_program = old_rt;
}

/* XFGST with XFWAK (040017B) from an RT program with nothing waiting, then MON 135B (wait for
 * restart), and a letter by name that restarts it: nd-lang probes XWRT and XWSN on lane 2
 * (docs/measurements/xmsg-200b-plan-2026-12-18.md section 6). XWRT, run by RT as SYSTEM: XFOPN P1,
 * XSNAM *XFWR (XRSOK), XFGST 040017B A 0: T 0, A 0, D 0 (as loaded), X 0; 135B: LIST-RT-DESCRIPTION
 * then showed PASSIVE ... RTWT. The background program XWSN sent an XSLET to *XFWR (XFSND 2014B, not
 * returned); XWRT went on after its 135B, and XFGST 17B A 0 gave T 1, A P1, D 2 (XMROU), X 1. */
/* UE-FUNC-C START's letter to the User Environment's profile server (sintranx, 2026-12-19): RT UEXPS holds *UEXPM
 * (XSNAM, answered XRSOK), then UE-FUNC-C sends this 34-byte XSLET, secure, with XFSND 023014B A 0 (the form of
 * NOTIS-DS-NO-D04, MONXE): -1 *UEXPM, 8 two bytes, -9 eight bytes, -10 to -13 empty. An XSLET to a held name goes to
 * the holder's port as sent (nd-lang xmsg-xroute-letter-2026-12-04.md); before this test XROUT gave up on it with no
 * reason at all. */
static void test_xslet_uexpm(void)
{
    printf("== XSLET to *UEXPM with parameters 8, -9 .. -13 (UE-FUNC-C START) ==\n");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    MonXmsg *k = mon_xmsg_system();
    const MonXmsgTask srv = 3u, cli = 4u;
    uint16_t sp = 0, cp = 0, msg = 0;
    uint32_t w = 0;
    const char *why = "";
    static const uint8_t xsnam[12] = {0, 0102, 0, 010, 0377, 6, '*', 'U', 'E', 'X', 'P', 'M'};
    check(mon_xmsg_open(k, srv, &sp) == 1 && mon_xmsg_get(k, srv, 024u, &msg) == 1
              && mon_xmsg_write(k, srv, 0u, xsnam, 12u, 0, &w) == 1 && mon_xmsg_send_xrout(k, srv, 0u, sp) == 1
              && mon_xrout_serve(k, &why) == 1,
          "UEXPM: XSNAM *UEXPM served");
    static const uint8_t xslet[34] = {0, 0101, 0, 036, 0377, 6, '*', 'U', 'E', 'X', 'P', 'M', 010, 2, 03, 037,
                                      0367, 010, 010, 0, 0, 0144, 0, 0, 047, 0365, 0366, 0, 0365, 0, 0364, 0, 0363, 0};
    why = "";
    const int got = mon_xmsg_open(k, cli, &cp) == 1 && mon_xmsg_get(k, cli, 042u, &msg) == 1
                    && mon_xmsg_write(k, cli, 0u, xslet, 34u, 0, &w) == 1
                    && mon_xmsg_send_xrout(k, cli, MON_XF_OPT_SEC, cp) == 1;
    const int served = got ? mon_xrout_serve(k, &why) : 0;
    if (served != 1) printf("   XROUT gave %d, why '%s', xmsg why '%s'\n", served, why, mon_xmsg_why(k));
    check(got && served == 1, "UEXPM: the XSLET to the held *UEXPM is served (delivered to its port)");
    mon_xmsg_task_end(k, cli);
    mon_xmsg_task_end(k, srv);
    /* The same letter while the holder is an RT program that armed its port with XFRCV + XFWAK (040015B, nothing there)
     * and waits in HOLD, as RT UEXPS does. nd-lang probe XWHO with XWSN on lane 2
     * (docs/measurements/rt-hold-letter-lane2-2026-12-19.md): the HOLD ended at once, the letter waited in the port
     * (XFGST 17B T 1, XFRCV T 2 with the letter as sent), no REPEAT, not started again. Running and not in HOLD: not
     * measured, stopped with its reason (before, the stop text was empty). */
    {
        mon_rt_forget();
        MonRtProgram *rp = NULL;
        char rwhy[128];
        check(mon_rt_declare("XWHO", &rp, rwhy, sizeof rwhy) == 0, "XWHO: declared");
        const MonXmsgTask rts = (MonXmsgTask)rp->address;
        rp->running = 1;
        why = "";
        check(mon_xmsg_open(k, rts, &sp) == 1 && mon_xmsg_get(k, rts, 024u, &msg) == 1
                  && mon_xmsg_write(k, rts, 0u, xsnam, 12u, 0, &w) == 1 && mon_xmsg_send_xrout(k, rts, 0u, sp) == 1
                  && mon_xrout_serve(k, &why) == 1,
              "XWHO: XSNAM *UEXPM served for an RT program");
        MonXmsgReceived r;
        (void)mon_xmsg_receive(k, rts, 0u, sp, &r);   /* XROUT's answer taken */
        (void)mon_xmsg_release(k, rts);
        (void)mon_xmsg_receive(k, rts, MON_XF_OPT_WAK, 0u, &r);
        check(mon_xmsg_empty_port_wake(k, rts, 0u, 13u, MON_XF_OPT_WAK) == 0, "XWHO H: XFRCV + XFWAK arms the RT port");
        rp->hold = 1;   /* in HOLD, 104B */
        why = "";
        int sent = mon_xmsg_open(k, cli, &cp) == 1 && mon_xmsg_get(k, cli, 042u, &msg) == 1
                   && mon_xmsg_write(k, cli, 0u, xslet, 34u, 0, &w) == 1
                   && mon_xmsg_send_xrout(k, cli, MON_XF_OPT_SEC, cp) == 1;
        int st = sent ? mon_xrout_serve(k, &why) : 0;
        check(sent && st == 1 && rp->hold_cut == 1 && rp->repeat == 0,
              "XWHO: the letter by name ends the HOLD at once (cut), no REPEAT");
        check(mon_xmsg_receive(k, rts, 0u, sp, &r) == 2, "XWHO J: the letter waits in the port, XFRCV T 2");
        /* XWRP with XWSR on lane 2 (docs/measurements/rt-answer-letter-lane2-2026-12-19.md): XFSND 14B to -1 of the
         * received letter, as RT UEXPS answers UE-FUNC-C: T 1, A 1; it reached the letter's sender as XMTNO (XFRCV T 1),
         * the bytes as they were; no current message after it */
        check(mon_xmsg_send(k, rts, 0u, 0xFFFFFFFFu, sp) == 1, "XWRP M: XFSND to -1 of a letter received by name is sent");
        uint8_t back[34];
        uint32_t nb = 0;
        check(mon_xmsg_receive(k, cli, 0u, cp, &r) == 1 && mon_xmsg_read(k, cli, back, sizeof back, 0, &nb) == 1
                  && nb == 34u && memcmp(back, xslet, 34u) == 0,
              "XWSR E, F: the answer reached the letter's sender as XMTNO, the bytes as they were");
        (void)mon_xmsg_release(k, cli);
        check(mon_xmsg_release(k, rts) != 1, "XWRP: no current message after the XFSND");
        mon_xmsg_task_end(k, cli);
        /* armed again, running, not in HOLD: not measured */
        rp->hold = 0; rp->hold_cut = 0;
        (void)mon_xmsg_receive(k, rts, MON_XF_OPT_WAK, 0u, &r);
        (void)mon_xmsg_empty_port_wake(k, rts, 0u, 13u, MON_XF_OPT_WAK);
        why = "";
        sent = mon_xmsg_open(k, cli, &cp) == 1 && mon_xmsg_get(k, cli, 042u, &msg) == 1
               && mon_xmsg_write(k, cli, 0u, xslet, 34u, 0, &w) == 1
               && mon_xmsg_send_xrout(k, cli, MON_XF_OPT_SEC, cp) == 1;
        st = sent ? mon_xrout_serve(k, &why) : 1;
        printf("   XROUT gave %d: '%s'\n", st, why ? why : "");
        check(sent && st != 1 && why && strstr(why, "XFRCV") != NULL && strstr(why, "not measured") != NULL,
              "XWHO: a letter to an armed port of an RT program not in HOLD stops, naming the case");
        mon_xmsg_task_end(k, cli);
        mon_xmsg_task_end(k, rts);
        mon_rt_forget();
    }
    mon_xmsg_system_stop();
}

static void test_200B_xfgst_wake_rt(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFGST+XFWAK from an RT program, 135B, woken by a letter (XWRT, XWSN) ==\n");
    MonSession *ses = mon_session();
    mon_rt_forget();
    MonRtProgram *rtp = NULL;
    char why[128];
    check(mon_rt_declare("XWRT", &rtp, why, sizeof why) == 0, "XWRT: declared");
    rtp->running = 1;
    const MonRtHost host = {.woken = count_woken};
    mon_rt_set_host(&host);
    woken_calls = 0; woken_prog = NULL;
    MonRtProgram *const old_rt = ses->rt_program;
    ses->rt_program = rtp;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    MonXmsg *k = mon_xmsg_system();
    const MonXmsgTask task = mon_xmsg_session_task(ses);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XWRT A: XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    /* XSNAM -1 *XFWR, sent as XWRT B to G do */
    static const uint8_t xsnam[12] = {0123, 0102, 0, 010, 0377, 5, '*', 'X', 'F', 'W', 'R', 0};
    uint16_t msg = 0;
    uint32_t w = 0;
    const char *xwhy = NULL;
    check(mon_xmsg_get(k, task, 024u, &msg) == 1 && mon_xmsg_write(k, task, 0u, xsnam, 12u, 0, &w) == 1
              && mon_xmsg_send_xrout(k, task, 0u, p1) == 1 && mon_xrout_serve(k, &xwhy) == 1,
          "XWRT B to D: XSNAM *XFWR sent to XROUT");
    nd100_init(&c);
    c.t = 015; c.a = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 2, "XWRT E: the XROUT answer received");
    nd100_init(&c);
    c.t = 3; c.a = 0177777;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "XWRT G: XFREL -1");
    nd100_init(&c);
    c.t = 040017; c.a = 0; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0 && c.a == 0 && c.d == 0
              && c.x == 0,
          "XWRT H: XFGST+XFWAK from an RT program, none waiting: T 0, A D as loaded, X 0");
    volatile int stop = 0;
    nd100_init(&c);
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0135;
    ctx.waits_made = 1;
    ctx.run_stop = &stop;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && ctx.wait_requested && ctx.call_wait.wait != NULL
              && ctx.call_wait.timeout_ms == -1 && !ctx.halt_requested,
          "XWRT: 135B from the RT program waits (RTWT), no limit");
    const MonCallWait cw = ctx.call_wait;
    check(cw.wait && cw.wait(cw.context, cw.ticket, 0) == MON_WAIT_TIMEOUT, "the 135B wait: nothing came yet");
    /* XWSN: an XSLET to *XFWR with HI from a background program's port */
    static const uint8_t xslet[14] = {0173, 0101, 0, 010, 0377, 5, '*', 'X', 'F', 'W', 'R', 0, 'H', 'I'};
    uint16_t sp = 0;
    check(mon_xmsg_open(k, 1u, &sp) == 1 && mon_xmsg_get(k, 1u, 016u, &msg) == 1
              && mon_xmsg_write(k, 1u, 0u, xslet, 14u, 0, &w) == 1 && mon_xmsg_send_xrout(k, 1u, 0u, sp) == 1
              && mon_xrout_serve(k, &xwhy) == 1,
          "XWSN A to D: the XSLET to *XFWR delivered");
    check(cw.wait && cw.wait(cw.context, cw.ticket, -1) == MON_WAIT_WOKEN, "the 135B wait: woken by the letter");
    check(woken_calls == 0 && rtp->repeat == 0, "the RT program goes on after its 135B: no REPEAT, no start again");
    /* 104B HOLD from the RT program, then RT of it (nd-lang probe RTWT, rt-of-waiting-rt-lane2-2026-12-19.md): the
     * wait is cut, the 104B made again comes back at once, P+1 */
    {
        static const uint16_t hold30[2] = {0400, 0401};
        nd100_mem[0300] = hold30[0]; nd100_mem[0301] = hold30[1];
        nd100_mem[0400] = 036u; nd100_mem[0401] = 2u;
        MonContext hc; memset(&hc, 0, sizeof hc);
        hc.mon_number = 0104; hc.waits_made = 1; hc.run_stop = &stop;
        nd100_init(&c); c.a = 0300;
        check(mon_nd100_dispatch(&hc, &c) == MON_SUCCESS && hc.wait_requested && rtp->hold == 1 && !hc.halt_requested,
              "RTWT: 104B of 30 seconds from the RT program waits, marked HOLD");
        const MonCallWait hw = hc.call_wait;
        check(hw.wait && hw.wait(hw.context, hw.ticket, 0) == MON_WAIT_TIMEOUT, "RTWT: the HOLD wait, nothing cut it yet");
        rtp->hold_cut = 1;   /* what RT of it does (test_rt_loader), with mon_wait_wake */
        mon_wait_wake();
        check(hw.wait(hw.context, hw.ticket, 30000) == MON_WAIT_WOKEN, "RTWT: the HOLD wait ends at once when RT cuts it");
        memset(&hc, 0, sizeof hc);
        hc.mon_number = 0104; hc.waits_made = 1; hc.run_stop = &stop;
        hc.wait_retry = 1; hc.wait_result = MON_WAIT_WOKEN; hc.wait_left_ms = 25000;
        nd100_init(&c); c.a = 0300;
        check(mon_nd100_dispatch(&hc, &c) == MON_SUCCESS && !hc.wait_requested && !hc.halt_requested && c.skip == 0
                  && rtp->hold == 0 && rtp->hold_cut == 0,
              "RTWT: 104B made again after RT: back at once, P+1, HOLD over");
    }
    nd100_init(&c);
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0135;
    ctx.waits_made = 1;
    ctx.run_stop = &stop;
    ctx.wait_retry = 1;
    ctx.wait_result = MON_WAIT_WOKEN;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS && !ctx.wait_requested && !ctx.halt_requested,
          "XWRT W: 135B made again after the letter: it comes back");
    nd100_init(&c);
    c.t = 017; c.a = 0;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 1 && c.a == p1 && c.d == 2
              && c.x == 1,
          "XWRT I: XFGST 17B: T 1, A P1, D 2 (XMROU), X 1");
    mon_xmsg_task_end(k, 1u);
    mon_xmsg_system_stop();
    mon_rt_set_host(NULL);
    mon_rt_forget();
    ses->rt_program = old_rt;
}

/* The wake-up of a background program, as nd-lang probes MONYL, MONYM, MONYO and MONYP measured it
 * on lane 2 (a background program of SYSTEM; docs/measurements/xmsg-background-wake-2026-12-06.md
 * there). WTCS there is MON 104B for 5 seconds between two 11B: 0 basic time units when woken. */
static uint16_t bw_p1, bw_low;

static void bw_call(MonContext *ctx, MonNd100 *c, uint16_t t, uint16_t a, uint16_t d, uint16_t x)
{
    nd100_init(c);
    c->t = t; c->a = a; c->d = d; c->x = x;
    (void)run_nd100(ctx, c, 0200);
}

/* XFGET 10B, XFWHD ABCDEF, XFSND 14B to the program's own port: T of the send */
static uint16_t bw_send(MonContext *ctx, MonNd100 *c)
{
    bw_call(ctx, c, 2, 010, 0, 0);
    bw_call(ctx, c, 5, 040502, 041504, 042506);
    bw_call(ctx, c, 014, 0144, bw_low, bw_p1);
    return (uint16_t)c->t;
}

/* XFRRH with no option, then XFREL -1: the message read and freed */
static void bw_take(MonContext *ctx, MonNd100 *c)
{
    bw_call(ctx, c, 040, bw_p1, 0, 0);
    bw_call(ctx, c, 3, 0177777, 0, 0);
}

/* MON 104B (3, 2): 3 seconds; 1 when it came back within half a second, 0 when later, -1 stopped */
static int bw_wait(MonContext *ctx, MonNd100 *c)
{
    nd100_mem[0500] = 0502; nd100_mem[0501] = 0503; nd100_mem[0502] = 3; nd100_mem[0503] = 2;
    nd100_init(c);
    c->a = 0500;
    struct timespec t0, t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    const MonResult r = run_nd100(ctx, c, 0104);
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    if (r != MON_SUCCESS || ctx->halt_requested) return -1;
    const long ms = (long)(t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    return ms < 500L ? 1 : 0;
}

/* nd-lang probe MONZG 1 (lane 2): a message reaches the armed port while 267B already waits. The
 * restart flag is set from a second thread, as mon_xmsg sets it on delivery, 300 ms into the wait. */
static void *bw_flag_later(void *arg)
{
    const struct timespec d = {0, 300000000L};
    (void)nanosleep(&d, NULL);
    __atomic_store_n((uint8_t *)arg, (uint8_t)1u, __ATOMIC_RELEASE);
    return NULL;
}

/* MON 267B TimeOut (3, 2), D 6 T 5 X 7 loaded as nd-lang probe MONZF: 1 when it came back within half a
 * second, 0 when later, -1 stopped */
static int bw_tmout(MonContext *ctx, MonNd100 *c)
{
    nd100_mem[0500] = 0502; nd100_mem[0501] = 0503; nd100_mem[0502] = 3; nd100_mem[0503] = 2;
    nd100_init(c);
    c->a = 0500; c->d = 6; c->t = 5; c->x = 7;
    struct timespec t0, t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    const MonResult r = run_nd100(ctx, c, 0267);
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    if (r != MON_SUCCESS || ctx->halt_requested) return -1;
    const long ms = (long)(t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    return ms < 500L ? 1 : 0;
}

static void test_200B_background_wake(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFWAK of a background program, and 104B after the wake-up (MONYL, MONYM, MONYO, MONYP) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    ses->rt_program = NULL;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    const MonXmsgTask task = mon_xmsg_session_task(ses);
    check(task >= 1u && task <= MON_BACKGROUND_MAX, "the session's task is its background program");
    uint8_t *const flag = &mon_system()->background_restart[task - 1u];
    *flag = 0u;
    memset(nd100_mem, 0, sizeof nd100_mem);
    bw_call(&ctx, &c, 012, 0, 0, 0);
    bw_p1 = (uint16_t)c.a;
    bw_call(&ctx, &c, 027, bw_p1, 0, 0);
    bw_low = (uint16_t)c.d;

    /* MONYL D to J: XFRRH+XFWAK of the empty port, a message to it, then 104B comes back at once */
    bw_call(&ctx, &c, 040040, bw_p1, 0, 0);
    check(c.t == 0 && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 1, "MONYL D: XFRRH+XFWAK of the empty port sets the wake-up bit");
    check(bw_send(&ctx, &c) == 1 && !ctx.halt_requested, "MONYL G: the message to the woken port is sent (T 1), no stop");
    check(*flag == 1u && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 0,
          "MONYL G: the background program's restart flag is set, the port's wake-up bit is clear");
    check(bw_wait(&ctx, &c) == 1 && *flag == 0u, "MONYL H: 104B comes back at once (0 units) and takes the flag");
    bw_take(&ctx, &c);
    /* MONYM H to K: a second message with the bit not set again: 104B waits its time */
    check(bw_send(&ctx, &c) == 1 && *flag == 0u, "MONYL M, MONYM J: a message with no wake-up bit set sets no flag");
    bw_take(&ctx, &c);

    /* MONYL Q to U: XFRCV+XFWAK does the same */
    bw_call(&ctx, &c, 040015, bw_p1, 01777, 1);
    check(c.t == 0 && c.a == bw_p1 && c.d == 01777 && c.x == 1, "MONYL Q: XFRCV+XFWAK of the empty port: T 0, A D X as loaded");
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MONYL T: the message sets the restart flag");
    check(bw_wait(&ctx, &c) == 1, "MONYL U: 104B at once");
    bw_take(&ctx, &c);

    /* nd-lang probe MONZF 1 (lane 2, docs/measurements/timeout-restart-flag-2026-12-08.md there, ndmonlib
     * BUGS M89): XFRCV+XFWAK of the empty port, a message to it, then 267B TimeOut: back at once at P+1,
     * A 177777B (RestartReason -1), D T X as loaded, the flag taken */
    bw_call(&ctx, &c, 040015, bw_p1, 01777, 1);
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MONZF E: the message to the woken port sets the restart flag");
    check(bw_tmout(&ctx, &c) == 1 && c.a == 0177777u && c.d == 6 && c.t == 5 && c.x == 7 && *flag == 0u,
          "MONZF 1: 267B comes back at once with A 177777B, D T X as loaded, and takes the flag");
    bw_take(&ctx, &c);

    /* nd-lang probes XWTB with XWTS, and XWTM with XWRP (lane 2, docs/measurements/bg-hold-letter-lane2-2026-12-19.md
     * and bg-hold-answer-lane2-2026-12-19.md): a background program armed its port with XFRCV+XFWAK and holds 30 s; a
     * letter by name, or an XMTNO answer, reaching that port ends the HOLD at once and 104B comes back at P+1. The
     * flag is set from a second thread 300 ms into a 3 s 104B, as mon_xmsg sets it on delivery. */
    {
        *flag = 0u;
        pthread_t th;
        check(pthread_create(&th, NULL, bw_flag_later, flag) == 0, "bg-hold: the second thread starts");
        const int w = bw_wait(&ctx, &c);
        (void)pthread_join(th, NULL);
        check(w == 1 && *flag == 0u,
              "bg-hold: a message to the armed port during 104B ends it at once (P+1) and takes the flag");
    }

    /* nd-lang probe MONZG 1 (lane 2, docs/measurements/timeout-restart-flag-2026-12-08.md there, section
     * MONZG/MONZH): the message reaches the armed port while 267B already waits: back at P+1 at once, A 1
     * (RestartReason 1), D T X as loaded, the flag taken. The wait of 3 s must end well before its time. */
    {
        *flag = 0u;
        pthread_t th;
        check(pthread_create(&th, NULL, bw_flag_later, flag) == 0, "MONZG: the second thread starts");
        nd100_mem[0500] = 0502; nd100_mem[0501] = 0503; nd100_mem[0502] = 3; nd100_mem[0503] = 2;
        nd100_init(&c);
        c.a = 0500; c.d = 6; c.t = 5; c.x = 7;
        struct timespec t0, t1;
        (void)clock_gettime(CLOCK_MONOTONIC, &t0);
        const MonResult r = run_nd100(&ctx, &c, 0267);
        (void)clock_gettime(CLOCK_MONOTONIC, &t1);
        (void)pthread_join(th, NULL);
        const long ms = (long)(t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
        check(r == MON_SUCCESS && !ctx.halt_requested && ms < 2000L && c.a == 1u && c.d == 6 && c.t == 5
                  && c.x == 7 && *flag == 0u,
              "MONZG 1: a message to the armed port during 267B ends it at once with A 1, D T X as loaded, "
              "and takes the flag");
    }

    /* MONYL X to \, MONYM X to \: XFPST+XFWAK of the empty port sets the bit too */
    bw_call(&ctx, &c, 040016, bw_p1, 0, 0);
    check(c.t == 0 && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 1, "MONYL X: XFPST+XFWAK of the empty port sets the wake-up bit");
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MONYL [: the message sets the restart flag");
    check(bw_wait(&ctx, &c) == 1, "MONYL \\: 104B at once");
    bw_take(&ctx, &c);

    /* MONYP C, D: a receive with no option (XFRCV) of the empty port leaves an XFRRH+XFWAK bit */
    bw_call(&ctx, &c, 040040, bw_p1, 0, 0);
    bw_call(&ctx, &c, 015, bw_p1, 01777, 1);
    check(!ctx.halt_requested && c.t == 0 && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 1,
          "MONYP D: XFRCV with no option after XFRRH+XFWAK leaves the bit (H: woken)");
    check(bw_send(&ctx, &c) == 1 && bw_wait(&ctx, &c) == 1, "MONYP G, H: woken");
    bw_take(&ctx, &c);
    /* MONYP K, L: XFRRH with no option clears an XFRCV+XFWAK bit */
    bw_call(&ctx, &c, 040015, bw_p1, 01777, 1);
    bw_call(&ctx, &c, 040, bw_p1, 0, 0);
    check(!ctx.halt_requested && c.t == 0 && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 0,
          "MONYP L: XFRRH with no option after XFRCV+XFWAK clears the bit (P: 250 units)");
    check(bw_send(&ctx, &c) == 1 && *flag == 0u, "MONYP O: no flag");
    bw_take(&ctx, &c);
    /* MONYM P, Q: XFRRH with no option clears an XFPST+XFWAK bit; MONYP S, T: so does XFPST */
    bw_call(&ctx, &c, 040016, bw_p1, 0, 0);
    bw_call(&ctx, &c, 040, bw_p1, 0, 0);
    check(!ctx.halt_requested && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 0,
          "MONYM Q: XFRRH with no option after XFPST+XFWAK clears the bit");
    bw_call(&ctx, &c, 040016, bw_p1, 0, 0);
    bw_call(&ctx, &c, 016, bw_p1, 0, 0);
    check(!ctx.halt_requested && c.t == 0 && mon_xmsg_port_wake(mon_xmsg_system(), task, bw_p1) == 0,
          "MONYP T: XFPST with no option after XFPST+XFWAK clears the bit");
    /* Not measured: XFPST with no option after XFRRH+XFWAK */
    bw_call(&ctx, &c, 040040, bw_p1, 0, 0);
    bw_call(&ctx, &c, 016, bw_p1, 0, 0);
    check(ctx.halt_requested, "XFPST with no option on a port XFRRH+XFWAK armed stops by name (not measured)");
    bw_call(&ctx, &c, 040016, bw_p1, 0, 0);
    bw_call(&ctx, &c, 016, bw_p1, 0, 0);   /* cleared again (MONYP T) */

    /* MONYP [ to c: two messages after one XFRRH+XFWAK, then two 104B: at once, then the full time */
    bw_call(&ctx, &c, 040040, bw_p1, 0, 0);
    check(bw_send(&ctx, &c) == 1 && bw_send(&ctx, &c) == 1, "MONYP ^, a: two messages");
    check(bw_wait(&ctx, &c) == 1 && *flag == 0u, "MONYP b: the first 104B at once; c (the second) waits its time");
    bw_take(&ctx, &c);
    bw_take(&ctx, &c);

    /* MONYO: armed, the message sent, the program ends: it is not started again; what a later
     * program's 104B does with the flag left set is not measured and stops by name */
    bw_call(&ctx, &c, 040040, bw_p1, 0, 0);
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MONYO F: the message sets the flag");
    mon_xmsg_session_end(ses);
    check(*flag == 2u, "MONYO: the program's end leaves the flag marked as an ended program's");
    check(bw_wait(&ctx, &c) == -1, "104B of a later program with that flag left stops by name (not measured)");
    *flag = 0u;
    mon_xmsg_system_stop();
    ses->rt_program = old_rt;
}

/* XFGST with XFWAK (040017B, A 0, D 170B, X 1372B: the form of ID-TSSERVER-B03; SSY-SERVER-A05 calls it
 * with D 24B) when no port has a message: nd-lang probes MXGW and MXGX on lane 2, a background program
 * of SYSTEM (docs/measurements/monb11-2026-12-14.md section 1 there). T 0, X 0, A D as loaded; the next
 * message to ANY of the program's ports sets its restart flag, one wake-up for all of them; XFGST with
 * no option, or XFRRH with no option on one empty port, clears it. */
static void test_200B_xfgst_wake(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B XFGST+XFWAK with none waiting (MXGW, MXGX) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    ses->rt_program = NULL;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    const MonXmsgTask task = mon_xmsg_session_task(ses);
    uint8_t *const flag = &mon_system()->background_restart[task - 1u];
    *flag = 0u;
    memset(nd100_mem, 0, sizeof nd100_mem);
    bw_call(&ctx, &c, 012, 0, 0, 0);
    const uint16_t p1 = (uint16_t)c.a;
    bw_call(&ctx, &c, 012, 0, 0, 0);
    const uint16_t p2 = (uint16_t)c.a;
    bw_call(&ctx, &c, 027, p1, 0, 0);
    const uint16_t low1 = (uint16_t)c.d;
    bw_call(&ctx, &c, 027, p2, 0, 0);
    const uint16_t low2 = (uint16_t)c.d;
#define XG_ON(p, low) (bw_p1 = (p), bw_low = (low))

    /* MXGW F to L: armed by XFGST+XFWAK, a message to the port opened first wakes the program */
    bw_call(&ctx, &c, 040017u, 0, 0170, 01372);
    check(!ctx.halt_requested && c.t == 0 && c.a == 0 && c.d == 0170 && c.x == 0,
          "MXGW F: XFGST 040017B, none waiting: T 0, X 0, A D as loaded, no stop");
    XG_ON(p1, low1);
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MXGW I: a message to the port opened first sets the restart flag");
    check(bw_wait(&ctx, &c) == 1 && *flag == 0u, "MXGW J: 104B at once");
    bw_take(&ctx, &c);

    /* MXGW M to T: XFGST with no option, none waiting, clears the arming */
    bw_call(&ctx, &c, 040017u, 0, 0170, 01372);
    bw_call(&ctx, &c, 017, 0, 0170, 01372);
    check(!ctx.halt_requested && c.t == 0 && c.x == 0, "MXGW N: XFGST 17B, none waiting: T 0, X 0");
    check(bw_send(&ctx, &c) == 1 && *flag == 0u, "MXGW Q, R: the message then sets no flag (a full 104B wait)");
    bw_take(&ctx, &c);

    /* MXGW U to [: the port opened last wakes it too */
    bw_call(&ctx, &c, 040017u, 0, 0170, 01372);
    XG_ON(p2, low2);
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MXGW X, Y: a message to the port opened last sets the flag");
    check(bw_wait(&ctx, &c) == 1 && *flag == 0u, "MXGW Y: 104B at once");
    bw_take(&ctx, &c);

    /* MXGX E to Q: one wake-up for all ports */
    bw_call(&ctx, &c, 040017u, 0, 0170, 01372);
    XG_ON(p1, low1);
    check(bw_send(&ctx, &c) == 1 && *flag == 1u, "MXGX H: the message to the first port sets the flag");
    check(bw_wait(&ctx, &c) == 1, "MXGX I: 104B at once");
    XG_ON(p2, low2);
    check(bw_send(&ctx, &c) == 1 && *flag == 0u && mon_xmsg_port_wake(mon_xmsg_system(), task, p2) == 0,
          "MXGX L, M: a message to the second port then sets no flag (its arming went with the first)");
    XG_ON(p1, low1);
    bw_take(&ctx, &c);
    XG_ON(p2, low2);
    bw_take(&ctx, &c);

    /* MXGX R to Y: XFRRH with no option on the empty first port clears the arming of the second */
    bw_call(&ctx, &c, 040017u, 0, 0170, 01372);
    bw_call(&ctx, &c, 040, p1, 0, 0);
    check(!ctx.halt_requested && c.t == 0, "MXGX S: XFRRH on the empty first port: T 0, no stop");
    XG_ON(p2, low2);
    check(bw_send(&ctx, &c) == 1 && *flag == 0u, "MXGX V, W: a message to the second port sets no flag");
    bw_take(&ctx, &c);

    /* Not measured, stopped by name: XFGST with XFWTF and none waiting */
    bw_call(&ctx, &c, 0100017u, 0, 0170, 01372);
    check(ctx.halt_requested, "XFGST 100017B with none waiting stops by name (not measured)");
#undef XG_ON
    *flag = 0u;
    mon_xmsg_system_stop();
    ses->rt_program = old_rt;
}

/* XROUT's answer to a non-secure XSLET to a name nobody holds (XRUNN, as MXRO) reaching a port armed for a
 * wake-up: nd-lang probe MXWA on lane 2, a background program of SYSTEM (docs/measurements/monb12-2026-12-14.md
 * section 3). The arming was made after the XFWRI and before the XFSND 002014B. With no arming the WTCS
 * waited its full 250 units; armed by XFGST 040017B, XFPST 040016B or XFRCV 040015B it came back at once
 * (0 units). Each time XFRCV then gave T 2 (XMROU), the letter with byte 1 = XRUNN. */
static void test_200B_route_answer_wake(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 200B an XROUT answer to a port armed with XFWAK (MXWA) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    ses->rt_program = NULL;
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    const MonXmsgTask task = mon_xmsg_session_task(ses);
    uint8_t *const flag = &mon_system()->background_restart[task - 1u];
    *flag = 0u;
    memset(nd100_mem, 0, sizeof nd100_mem);
    bw_call(&ctx, &c, 012, 0, 0, 0);
    const uint16_t p1 = (uint16_t)c.a;
    /* the arming of each round: none, XFGST+XFWAK, XFPST+XFWAK, XFRCV+XFWAK (MXWA B..H, I..P, Q..X, Y..`) */
    static const uint16_t arm_t[4] = {0u, 040017u, 040016u, 040015u};
    static const char *const what[4] = {
        "MXWA E: no arming: the answer sets no restart flag (a full 104B wait)",
        "MXWA M: armed by XFGST 040017B: the answer sets the restart flag (104B at once)",
        "MXWA U: armed by XFPST 040016B: the answer sets the restart flag (104B at once)",
        "MXWA ]: armed by XFRCV 040015B: the answer sets the restart flag (104B at once)"};
    for (unsigned i = 0; i < 4u; i++) {
        /* MXRO's letter: XSLET to *CHAT, then HI; 14 bytes */
        static const uint16_t let[7] = {075501u, 010u, 0177405u, 025103u, 044101u, 052000u, 044111u};
        memcpy(&nd100_mem[0600], let, sizeof let);
        bw_call(&ctx, &c, 2, 016, 0, 0);
        bw_call(&ctx, &c, 7, 0600, 016, 0);
        if (arm_t[i] == 040017u) bw_call(&ctx, &c, arm_t[i], 0, 0170, 01372);
        else if (arm_t[i] != 0u) bw_call(&ctx, &c, arm_t[i], p1, 0, 0);
        check(!ctx.halt_requested && (arm_t[i] == 0u || c.t == 0), "MXWA: the arming, none waiting: T 0, no stop");
        bw_call(&ctx, &c, 002014u, 0, 0, p1);
        check(!ctx.halt_requested && c.t == 1 && *flag == (i == 0u ? 0u : 1u), what[i]);
        if (i != 0u) check(bw_wait(&ctx, &c) == 1 && *flag == 0u, "MXWA: 104B at once, the flag taken");
        check(mon_xmsg_port_wake(mon_xmsg_system(), task, p1) == 0, "MXWA: the port's wake-up bit is cleared");
        bw_call(&ctx, &c, 015, p1, 0, 0);
        check(!ctx.halt_requested && c.t == 2 && c.x == 016, "MXWA F: XFRCV: T 2 (XMROU), X 16B");
        bw_call(&ctx, &c, 6, 0600, 016, 0);
        check(c.t == 1 && (nd100_mem[0600] & 0377u) == 2u, "MXWA G: the letter, byte 1 = XRUNN");
        bw_call(&ctx, &c, 3, 0177777, 0, 0);
    }
    *flag = 0u;
    mon_xmsg_system_stop();
    ses->rt_program = old_rt;
}

/* The end of a run of an RT program closes its XMSG ports: nd-lang probe MONYN on lane 2 (run RTY4,
 * docs/measurements/xmsg-background-wake-2026-12-06.md there): started again by its own message to
 * the port its first start armed, its second start's XFSND from that port gave T 177752B (XEIPN). */
static void test_rt_run_end_xmsg(void)
{
    MonContext ctx; MonNd100 c;
    printf("== the end of an RT program's run closes its XMSG ports (MONYN) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    mon_rt_forget();
    MonRtProgram *rtp = NULL;
    char why[128];
    check(mon_rt_declare("MONYN", &rtp, why, sizeof why) == 0, "MONYN: declared");
    rtp->running = 1;
    ses->rt_program = rtp;
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_init(&c);
    c.t = 012;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYN A: XFOPN");
    const uint16_t p1 = (uint16_t)c.a;
    nd100_init(&c);
    c.t = 027; c.a = p1;
    (void)run_nd100(&ctx, &c, 0200);
    const uint16_t low = (uint16_t)c.d;
    mon_rt_run_ended(rtp);
    nd100_init(&c);
    c.t = 2; c.a = 010;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && c.t == 1, "MONYN G: XFGET 10B on the next start");
    nd100_init(&c);
    c.t = 014; c.a = 0144; c.d = low; c.x = p1;
    check(run_nd100(&ctx, &c, 0200) == MON_SUCCESS && !ctx.halt_requested && c.t == 0177752u,
          "MONYN I: XFSND from the port of the run before gives T 177752B (XEIPN)");
    mon_xmsg_system_stop();
    mon_rt_forget();
    ses->rt_program = old_rt;
}

/* 124B and 105B from an RT program on the ND-100, as nd-lang probe MONYK measured them on lane 2
 * (run RTY3, docs/measurements/rt-152b-124b-105b-lane2-2026-12-06.md). A: the list address. */
static void nd100_list(uint16_t list, const uint16_t *values, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        nd100_mem[list + i] = (uint16_t)(0400u + i);
        nd100_mem[0400u + i] = values[i];
    }
}

static void test_105B_124B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 124B ForceReserve and 105B StopRTProgram from an RT program (MONYK) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    mon_rt_forget();
    MonRtProgram *self = NULL, *regsa = NULL;
    char why[128];
    check(mon_rt_declare("REGSA", &regsa, why, sizeof why) == 0 && mon_rt_declare("MONYK", &self, why, sizeof why) == 0,
          "MONYK, REGSA declared");
    self->running = 1;
    self->initial.ring = self->actual.ring = 2;   /* RTY3: MONYK in ring 2 (CHANGE-RT-DESCRIPTION RING blank) */
    ses->rt_program = self;
    memset(nd100_mem, 0, sizeof nd100_mem);
    memset(&mon_system()->reservations[0601], 0, sizeof mon_system()->reservations[0601]);

    const uint16_t own[3] = {0601, 0, 0};
    nd100_list(0300, own, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0
              && mon_device_holder(0601, 0) == ses,
          "MONYK I: 124B (601B, 0, 0) gives A 0 at P+1, the part is the calling program's");
    const uint16_t rel[2] = {0601, 0};
    nd100_list(0300, rel, 2);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0123) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0
              && !mon_is_device_reserved(0601, 0),
          "MONYK J: its 123B releases it, A 0 at P+1");

    const uint16_t other[3] = {0601, 0, (uint16_t)regsa->address};
    nd100_list(0300, other, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0
              && mon_device_rt_holder(0601, 0) == regsa && mon_device_holder(0601, 0) == NULL,
          "MONYK K: 124B (601B, 0, REGSA) gives A 0 at P+1, the part is REGSA's");
    nd100_list(0300, rel, 2);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0123) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0177777
              && mon_device_rt_holder(0601, 0) == regsa,
          "MONYK L: 123B of a part REGSA holds gives A 177777B at P+1, the part stays REGSA's");
    nd100_list(0300, other, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) != MON_SUCCESS && ctx.halt_requested,
          "124B of a part reserved already stops by name (not measured)");
    memset(&mon_system()->reservations[0601], 0, sizeof mon_system()->reservations[0601]);

    /* nd-lang run RTY5 (lane 2, 2026-12-22, twice): MONYK with RING 0 in its RT description. 124B (601B, 0, 0) and
     * (601B, 0, REGSA) gave A 177777B at P+1, and the 123B after each A 0: nothing was reserved. */
    self->initial.ring = self->actual.ring = 0;
    nd100_list(0300, own, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0177777
              && !mon_is_device_reserved(0601, 0),
          "RTY5 I: 124B (601B, 0, 0) from a ring 0 RT program gives A 177777B at P+1, nothing reserved");
    nd100_list(0300, rel, 2);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0123) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0,
          "RTY5 J: 123B of the free part gives A 0 at P+1");
    /* Lane 2 boot 482 (2026-12-27, MLB-TPE2): TPE-MON's two 123B at EXIT on its own terminal 47B passed IOFlag
     * 7 and 1061B (read through addresses 0 and 1); real gave A 0 at P+1 both times. The L07 carve of RELES
     * (mon-analysis/122B-ReserveResource/RPIT-WORKER-AND-SERVER-ADM-2026-12-25.md): flag 0 takes the input
     * part, any other value the output part. */
    const uint16_t rel7[2] = {047, 7}, rel1061[2] = {047, 01061};
    nd100_list(0300, rel7, 2);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0123) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0,
          "boot 482: 123B (47B, IOFlag 7) gives A 0 at P+1");
    nd100_list(0300, rel1061, 2);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0123) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0,
          "boot 482: 123B (47B, IOFlag 1061B) gives A 0 at P+1");
    nd100_list(0300, other, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0177777
              && !mon_is_device_reserved(0601, 0),
          "RTY5 K: 124B (601B, 0, REGSA) from a ring 0 RT program gives A 177777B at P+1, nothing reserved");
    self->initial.ring = self->actual.ring = 1;
    nd100_list(0300, own, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) != MON_SUCCESS && ctx.halt_requested,
          "124B from a ring 1 RT program stops by name (not measured)");
    self->initial.ring = self->actual.ring = 2;
    memset(&mon_system()->reservations[0601], 0, sizeof mon_system()->reservations[0601]);

    const uint16_t bad[3] = {0601, 0, 012345};
    nd100_list(0300, bad, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) != MON_SUCCESS && ctx.halt_requested && !mon_is_device_reserved(0601, 0),
          "124B for an address that is no RT description stops by name");
    const uint16_t dev[3] = {0600, 0, 0};
    nd100_list(0300, dev, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) != MON_SUCCESS && ctx.halt_requested,
          "124B of another device stops by name (not measured)");

    const uint16_t stop_regsa[1] = {(uint16_t)regsa->address};
    nd100_list(0300, stop_regsa, 1);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && !ctx.halt_requested && c.skip == 0 && c.a == 0300
              && c.d == 0 && c.t == 0 && c.x == 0,
          "MONYK M: 105B of a passive RT program, P+1, A D T X as loaded");
    regsa->running = 1;
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) != MON_SUCCESS && ctx.halt_requested && !ctx.program_ended,
          "105B of another running RT program stops by name (not measured)");
    regsa->running = 0;
    const uint16_t zero[1] = {0};
    nd100_list(0300, zero, 1);
    nd100_init(&c); c.a = 0300;
    /* nd-lang probe RTOF0 on lane 2 (docs/measurements/rt-105b-zero-lane2-2026-12-19.md): 105B with RTProgram 0
     * from an RT program ended it at once (nothing written after the call), PASSIVE, as its own address does */
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && ctx.halt_requested && ctx.program_ended,
          "RTOF0: 105B with RTProgram 0 from an RT program ends it at once");
    const uint16_t stop_self[1] = {(uint16_t)self->address};
    nd100_list(0300, stop_self, 1);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && ctx.halt_requested && ctx.program_ended,
          "MONYK: 105B of its own address ends the program at once");

    ses->rt_program = NULL;
    nd100_list(0300, stop_regsa, 1);
    nd100_init(&c); c.a = 0300;
    /* nd-lang probe MSR1 on lane 2 (docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.17 (5)):
     * 105B of BOPCOM's RT description (14671B, RTWAIT) from a background program: ERROR 00 ILLEGAL MONITOR CALL,
     * the program ends with no return, and BOPCOM stays as it was */
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && ctx.program_ended,
          "105B of an RT description from a background program: ILLEGAL MONITOR CALL, the program "
          "ends (MSR1)");
    const uint16_t no_rt[1] = {(uint16_t)0177000u};
    nd100_list(0300, no_rt, 1);
    nd100_init(&c);
    c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) != MON_SUCCESS && ctx.halt_requested && !ctx.program_ended,
          "105B of an address that is no RT description from a background program stops by name "
          "(not measured)");
    /* 100B StartRTProgram from a background program, nd-lang probe RTLA on lane 2 (LANE2 and SYSTEM at the @ prompt,
     * docs/measurements/moncall-220b-54b-rt-2026-12-12.md section 2): 100B of MONDB's RT description (from 151B)
     * printed ERROR 00 AT 24; ILLEGAL MONITOR CALL and 100, the error device the runtime-system lines, the program
     * ended; MONDB stayed PASSIVE. */
    nd100_list(0300, stop_regsa, 1);
    nd100_init(&c);
    c.a = 0300;
    check(run_nd100(&ctx, &c, 0100) == MON_SUCCESS && ctx.program_ended && !regsa->running,
          "RTLA: 100B of an RT description from a background program: ILLEGAL MONITOR CALL, the program ends, the "
          "RT program not started");
    nd100_list(0300, no_rt, 1);
    nd100_init(&c);
    c.a = 0300;
    /* MON lane high's probe MRGB on lane 2 (boot 418, row MHR20B, base8, SYSTEM): 100B with RTProgram 1 printed "S",
     * ERROR 00 AT 5; ILLEGAL MONITOR CALL and 100, and the program ended. BMCAL (026-S3IMPIT 032247B) refuses the call
     * before its routine runs, whatever the parameter. */
    const uint16_t one[1] = {1u};
    nd100_list(0300, one, 1);
    nd100_init(&c);
    c.a = 0300;
    check(run_nd100(&ctx, &c, 0100) == MON_SUCCESS && ctx.program_ended,
          "MRGB: 100B (1) from a background program: ILLEGAL MONITOR CALL, the program ends");
    nd100_list(0300, no_rt, 1);
    nd100_init(&c);
    c.a = 0300;
    check(run_nd100(&ctx, &c, 0100) == MON_SUCCESS && ctx.program_ended,
          "100B of an address that is no RT description from a background program: ILLEGAL MONITOR CALL (BMCAL)");
    ses->rt_program = self;
    nd100_list(0300, stop_regsa, 1);
    nd100_init(&c);
    c.a = 0300;
    check(run_nd100(&ctx, &c, 0100) != MON_SUCCESS && ctx.halt_requested && !ctx.program_ended,
          "100B from an RT program stops by name (not measured)");
    ses->rt_program = NULL;
    /* nd-lang probe RTSA on lane 2 (SYSTEM, docs/measurements/core-round32-2026-12-14.md): 105B with
     * RTProgram 0 from a background program ends it with ERROR 00 ILLEGAL MONITOR CALL; the call of
     * UE-PSERVER-C03 at 146251B. User LANE2 (not SYSTEM, probe MOTHU row j, lane2-commands OTH1,
     * docs/measurements/215b-105b-other-user-2026-12-18.md): the same, ERROR 00 AT 54 and the error device's lines. */
    char saved_user[sizeof ses->user];
    memcpy(saved_user, ses->user, sizeof saved_user);
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    nd100_list(0300, zero, 1);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && ctx.program_ended,
          "105B (0) from a background program of SYSTEM: ILLEGAL MONITOR CALL, the program ends (RTSA)");
    (void)snprintf(ses->user, sizeof ses->user, "%s", "LANE2");
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0105) == MON_SUCCESS && ctx.program_ended,
          "105B (0) from a background program of LANE2: ILLEGAL MONITOR CALL, the program ends (OTH1 j)");
    memcpy(ses->user, saved_user, sizeof saved_user);
    nd100_list(0300, own, 3);
    nd100_init(&c); c.a = 0300;
    /* nd-lang probe MPAQ on lane 2 (round 24): 124B (601B, 0, 0) from a background program ends it with ERROR 00
     * ILLEGAL MONITOR CALL (test_mon_handlers has the printed lines); nothing reserved */
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && ctx.program_ended && !mon_is_device_reserved(0601, 0),
          "124B (601B, 0, 0) from a program that is not an RT program: ILLEGAL MONITOR CALL, the program ends (MPAQ)");
    /* MON lane high's probe MRGC on lane 2 (boot 419, row MHR20C, base8, SYSTEM): 124B (1, 1, 0), device 1 output part,
     * printed "S", ERROR 00 AT 5; ILLEGAL MONITOR CALL and 124; BMCAL refuses before the routine runs. */
    const uint16_t dev1_out[3] = {1u, 1u, 0u};
    nd100_list(0300, dev1_out, 3);
    nd100_init(&c); c.a = 0300;
    check(run_nd100(&ctx, &c, 0124) == MON_SUCCESS && ctx.program_ended && !mon_is_device_reserved(1, 1),
          "MRGC: 124B (1, 1, 0) from a background program: ILLEGAL MONITOR CALL, the program ends, nothing reserved");
    mon_rt_forget();
    ses->rt_program = old_rt;
}

/* 125B ForceRelease from a background program on the ND-100, as nd-lang probes MFRA, MFRB and MFRC measured it
 * on lane 2 (SYSTEM on terminal 1, docs/measurements/moncall-125b-monb3-2026-12-14.md): A the address of a list
 * of two addresses, device and flag; the program ends with ERROR 00 ILLEGAL MONITOR CALL. (2240B, 1) is the
 * call of (TCP-IP)TCPP-D02. An RT program, another user and pairs not measured stop by name. */
static void test_125B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 125B ForceRelease from a background program (MFRA) ==\n");
    MonSession *ses = mon_session();
    MonRtProgram *const old_rt = ses->rt_program;
    char saved_user[sizeof ses->user];
    memcpy(saved_user, ses->user, sizeof saved_user);
    (void)snprintf(ses->user, sizeof ses->user, "%s", "SYSTEM");
    ses->rt_program = NULL;
    memset(nd100_mem, 0, sizeof nd100_mem);
    static const uint16_t cases[][2] = { {02240, 1}, {02240, 0}, {02241, 1} };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        nd100_list(0216, cases[i], 2);
        nd100_init(&c); c.a = 0216; c.d = 2; c.t = 3; c.x = 4;
        check(run_nd100(&ctx, &c, 0125) == MON_SUCCESS && ctx.program_ended,
              "125B from a background program of SYSTEM: ILLEGAL MONITOR CALL, the program ends (MFRA, MFRB, MFRC)");
    }
    /* MON lane high's probe MRGD on lane 2 (boot 420, row MHR20D, base8, SYSTEM): 125B (1, 0), device 1 input part,
     * never measured before, printed "S", ERROR 00 AT 5; ILLEGAL MONITOR CALL and 125. BMCAL (026-S3IMPIT 032247B)
     * refuses the class-1 call from a background program before the routine looks at the device, so every device
     * and flag ends the same way. */
    static const uint16_t dev1_in[2] = {1, 0};
    nd100_list(0216, dev1_in, 2);
    nd100_init(&c); c.a = 0216;
    check(run_nd100(&ctx, &c, 0125) == MON_SUCCESS && ctx.program_ended,
          "MRGD: 125B (1, 0) from a background program: ILLEGAL MONITOR CALL, the program ends");
    static const uint16_t other[2] = {0601, 0};
    nd100_list(0216, other, 2);
    nd100_init(&c); c.a = 0216;
    check(run_nd100(&ctx, &c, 0125) == MON_SUCCESS && ctx.program_ended,
          "125B (601B, 0) from a background program: ILLEGAL MONITOR CALL (BMCAL, MRGD)");
    /* User TCP-IP, made with CREATE-USER as SYSTEM on lane 2 (nd-lang lane2-commands/MFT2.cmds, round 4 of
     * the 125B measurements): the same three pairs gave the same end. */
    (void)snprintf(ses->user, sizeof ses->user, "%s", "TCP-IP");
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        nd100_list(0216, cases[i], 2);
        nd100_init(&c); c.a = 0216;
        check(run_nd100(&ctx, &c, 0125) == MON_SUCCESS && ctx.program_ended,
              "125B from a background program of TCP-IP: ILLEGAL MONITOR CALL, the program ends (MFT2)");
    }
    (void)snprintf(ses->user, sizeof ses->user, "%s", "GUEST");
    nd100_list(0216, cases[0], 2);
    nd100_init(&c); c.a = 0216;
    check(run_nd100(&ctx, &c, 0125) == MON_ERROR && ctx.halt_requested && !ctx.program_ended,
          "125B by another user than SYSTEM (not measured) stops by name");
    memcpy(ses->user, saved_user, sizeof saved_user);
    ses->rt_program = old_rt;
}

static void test_312B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 312B CheckMonCall ==\n");
    /* An ND-100 call answers by its return (skip or P+1), not by a K flag: a successful call
     * logs no error about a missing set_k_flag (sintranx BUGS S47: one per call in PED's run) */
    error_lines = 0;
    mon_log_set_callback(count_errors);
    mon_log_set_level(MON_LOG_ERROR);
    mon_log_enable(1);
    nd100_init(&c); c.a = 0312;
    check(run_nd100(&ctx, &c, 0312) == MON_SUCCESS && c.skip == 1, "ND-100 312B on 312B: skip");
    mon_log_set_callback(NULL);
    mon_log_enable(0);
    check(error_lines == 0, "and no error line in the log (no K flag on the ND-100)");
    static const uint16_t num[5] = {0312, 0310, 0, 0400, 0177777};
    static const uint16_t ent[5] = {032600, 0, 032673, 0, 0};
    for (int k = 0; k < 5; k++) {
        nd100_init(&c); c.a = num[k]; c.t = 0; c.x = 01234;
        check(run_nd100(&ctx, &c, 0312) == MON_SUCCESS && c.a == ent[k] && c.skip == (ent[k] != 0)
                  && c.t == 0 && c.x == 01234,
              ent[k] ? "ND-100 312B on a call that exists: skip, the MCTAB entry in A (MONP7 04, 06)"
                     : "ND-100 312B on a call that is not there: P+1, 0 in A (MONP7 05, 07, 08)");
    }
    /* The calls programs ask 312B about in round 44 (321B, 322B, 162B, 317B) and the other 200B-and-up calls at the
     * top of the Phase 1 ranking (nd-lang probe M2P12, lane 2, SYSTEM, 2026-12-22): each the skip with this entry in
     * A, T and X as loaded - the same words as the MCTAB carved from the L07 image. */
    static const uint16_t pn[18] = {0321, 0322, 0162, 0317, 0323, 0262, 0263, 0214, 0257,
                                    0241, 0256, 0221, 0220, 0242, 0347, 0336, 0327, 0267};
    static const uint16_t pe[18] = {065453,  041424,  0112671, 050701,  071066,  063022,
                                    0107104, 0105301, 0111212, 0106377, 0111015, 0105562,
                                    0103026, 0106562, 047072,  051745,  0111563, 040713};
    for (int k = 0; k < 18; k++)
    {
        nd100_init(&c);
        c.a = pn[k];
        c.t = 0;
        c.x = 0;
        check(run_nd100(&ctx, &c, 0312) == MON_SUCCESS && c.a == pe[k] && c.skip == 1 && c.t == 0 &&
                  c.x == 0,
              "ND-100 312B on a call programs ask about: skip, the entry lane 2 gave (M2P12)");
    }

    /* ND-500: the entry in the second argument, as the handler did before */
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0321u); mock_write_word(NULL, 0x104, 0xABCDu);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 0312;
    check(run_nd500(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x104) == 065453u,
          "ND-500 312B for 321B writes 065453B (MCTAB[321B]) to the second argument");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0310u); mock_write_word(NULL, 0x104, 0xABCDu);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 0312;
    check(run_nd500(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x104) == 0u,
          "ND-500 312B for 310B writes 0");
    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0312;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_MISSING_PARAMETER,
          "ND-500 312B with no argument is 157B, as before");
}

/* 262B on the machine the host sets (mon_config_set_nd100_machine): bytes 2 to 5, words 1 and 2 of the
 * ND-100 answer, as SINTRAN III VSX/500 L gave them on lane 2 with each nd100x machine (nd-lang probe MONP7
 * case 03, docs/measurements/262b-machine-variants-lane2-2026-12-18.md). The other ten words do not change. */
static void test_262B_machine(void)
{
    MonContext ctx; MonNd100 c;
    char why[160];
    printf("== 262B GetSystemInfo on each ND-100 machine ==\n");
    static const struct { int cpu, fpu; uint16_t w1, w2; } m[6] = {
        {100, 48, 01002, 0},      {100, 32, 01402, 0},
        {110, 48, 02007, 03410},  {110, 32, 02407, 03410},
        {120, 48, 03010, 0100014}, {120, 32, 03410, 0100014},
    };
    static const uint16_t rest[12] = {0144, 0, 0, 0156, 02514, 0, 0, 042, 011, 020, 014, 03704};
    for (int k = 0; k < 6; k++) {
        why[0] = '\0';
        check(mon_config_set_nd100_machine(m[k].cpu, m[k].fpu, why, sizeof why) == 0,
              "262B machine: the six measured machines are accepted");
        for (int i = 0; i < 12; i++) nd100_mem[02000 + i] = 0123456;
        nd100_init(&c); c.a = 0; c.x = 02000;
        check(run_nd100(&ctx, &c, 0262) == MON_SUCCESS && c.skip == 1,
              "262B machine: skip on every measured machine");
        check(nd100_mem[02001] == m[k].w1 && nd100_mem[02002] == m[k].w2,
              "262B machine: bytes 2 to 5 as SINTRAN III gave on that machine (lane 2, MONP7 03)");
        int same = 1;
        for (int i = 0; i < 12; i++) {
            if (i != 1 && i != 2) same &= (nd100_mem[02000 + i] == rest[i]);
        }
        check(same, "262B machine: the other ten words as on lane 2");
    }
    /* Refused by name: a CPU or floating point no machine was measured with */
    why[0] = '\0';
    check(mon_config_set_nd100_machine(105, 48, why, sizeof why) == -1 && strstr(why, "105") != NULL,
          "262B machine: CPU 105 refused, the value named");
    why[0] = '\0';
    check(mon_config_set_nd100_machine(100, 40, why, sizeof why) == -1 && strstr(why, "40") != NULL,
          "262B machine: floating point 40 refused, the value named");
    /* A machine record no measurement covers (set behind the setter's back): 262B stops by name */
    mon_system()->nd100_cpu = 105;
    nd100_init(&c); c.a = 0; c.x = 02000;
    check(run_nd100(&ctx, &c, 0262) == MON_ERROR && ctx.halt_requested && ctx.halt_reason
              && strstr(ctx.halt_reason, "262B") != NULL,
          "262B machine: a machine not measured stops by name");
    /* Back to the default: ND-100/CX, 48-bit, the bytes lane 2 gives as it is */
    check(mon_config_set_nd100_machine(100, 48, why, sizeof why) == 0, "262B machine: back to 100/48");
    int cpu = 0, fpu = 0;
    mon_config_get_nd100_machine(&cpu, &fpu);
    check(cpu == 100 && fpu == 48, "262B machine: the getter gives what was set");
}

/* 262B: the ND-100 answers of probe MONP7 cases 01 to 03; the ND-500 bytes of probe MC29. */
static void test_262B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 262B GetSystemInfo ==\n");
    static const uint16_t words[12] = {0144, 01002, 0, 0156, 02514, 0, 0, 042, 011, 020, 014, 03704};
    static const uint16_t bad[2] = {1, 0177777};
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 12; i++) nd100_mem[02000 + i] = 0123456;
        nd100_init(&c); c.a = bad[k]; c.x = 02000;
        int untouched = 1;
        check(run_nd100(&ctx, &c, 0262) == MON_ERROR && c.skip == 0 && c.a == 0174 && c.x == 02000,
              "ND-100 262B with A not 0: P+1, 174B in A (MONP7 01, 02)");
        for (int i = 0; i < 12; i++) untouched &= (nd100_mem[02000 + i] == 0123456);
        check(untouched, "ND-100 262B on an error leaves the buffer alone (MONP7 01, 02)");
    }
    for (int i = 0; i < 13; i++) nd100_mem[02000 + i] = 0123456;
    nd100_init(&c); c.a = 0; c.x = 02000;
    check(run_nd100(&ctx, &c, 0262) == MON_SUCCESS && c.skip == 1 && c.a == 0 && c.x == 02000,
          "ND-100 262B A 0: skip, A 0 (MONP7 03)");
    int same = 1;
    for (int i = 0; i < 12; i++) same &= (nd100_mem[02000 + i] == words[i]);
    check(same, "ND-100 262B: the 12 words SINTRAN III gave (MONP7 03)");
    check(nd100_mem[02000 + 12] == 0123456, "ND-100 262B: nothing written after the 12 words");

    /* ND-500: Number 0 writes the same bytes (test_mon_handlers checks all 24); Number 1 is 174B */
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 1u); mock_mem[0x400] = 0x23;
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x400; ctx.mon_number = 0262;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == 0174 && mock_mem[0x400] == 0x23,
          "ND-500 262B Number 1: K set, 174B, the buffer not written (inference: the ND-100 answer)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x400; ctx.mon_number = 0262;
    check(run_nd500(&ctx) == MON_SUCCESS && mock_mem[0x400 + 1] == 100 && mock_mem[0x400 + 23] == 196,
          "ND-500 262B Number 0: the bytes of MC29");
}

/* M24: 16B to a device that is no terminal. The work part gives the ND-100 codes; the generated
 * ND-500 return maps them to 1003B (nd-lang tests/moncall M16 cases 03 to 06, both CPUs). */
static void test_16B_errors(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 16B GetTerminalType, a device that is no terminal (M24) ==\n");
    static const uint16_t dev[4] = {0777, 0177777, 0100, 0101};
    static const uint16_t code[4] = {033, 033, 2, 2};
    for (int k = 0; k < 4; k++) {
        nd100_init(&c); c.t = dev[k]; c.a = 0555;
        check(run_nd100(&ctx, &c, 016) == MON_ERROR && c.skip == 0 && c.a == code[k] && c.t == dev[k],
              k < 2 ? "ND-100 16B to 777B or 177777B: P+1, 33B in A (M16 03, 06)"
                    : "ND-100 16B to 100B or 101B: P+1, 2 in A (M16 04, 05)");
    }
    static const uint32_t dev5[4] = {0777u, 0100u, 0101u, 0xFFFFFFFFu};
    static const int32_t code5[4] = {01003, 01003, 01003, 0174};
    for (int k = 0; k < 4; k++) {
        mock_init_ctx(&ctx);
        mock_write_word(NULL, 0x100, dev5[k]); mock_write_word(NULL, 0x104, 0123456u);
        ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 016;
        check(run_nd500(&ctx) == MON_ERROR && ctx.error_flag && ctx.error_code == code5[k]
                  && mock_read_word(NULL, 0x104) == 0123456u,
              k < 3 ? "ND-500 16B to 777B, 100B, 101B: K set, 1003B, the type not written (M16 03 to 05)"
                    : "ND-500 16B to -1: K set, 174B (M16 06)");
    }
}

/* 12B on the ND-100: A = the word address of the text; back at P+1 with the registers as they
 * were (nd-lang probe MONP8 cases 01 to 03). The text is not given back on device 0: after 12B
 * a read of device 0 waited for the terminal (MONP8), so the command line counts as read. */
static void test_12B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 12B SetCommandBuffer ==\n");
    nd100_put_text(03000, "HELLO-THERE'");
    nd100_init(&c); c.a = 03000; c.t = 0123; c.x = 0456; c.d = 03777;
    check(run_nd100(&ctx, &c, 012) == MON_SUCCESS && c.skip == 0 && c.a == 03000 && c.t == 0123
              && c.x == 0456 && c.d == 03777,
          "ND-100 12B: P+1, A, D, T, X as they were (MONP8 01)");
    check(mon_read_command_buffer_char() == -1, "ND-100 12B: device 0 gives neither the text nor a CR (MONP8)");
    nd100_mem[03000] = 023400;   /* an apostrophe, then 0: the empty text */
    nd100_init(&c); c.a = 03000;
    check(run_nd100(&ctx, &c, 012) == MON_SUCCESS && c.skip == 0 && mon_read_command_buffer_char() == -1,
          "ND-100 12B with an empty text: P+1, device 0 gives no CR (MONP8 03)");

    /* ND-500: the [count][address] descriptor, as the handler read it before */
    mock_init_ctx(&ctx);
    memcpy(&mock_mem[0x400], "CC -> B'", 8);
    mock_write_word(NULL, 0x300, 8u); mock_write_word(NULL, 0x304, 0x400u);
    ctx.arg_count = 1; ctx.arg_addresses[0] = 0x300; ctx.mon_number = 012;
    /* device 0 then reads the terminal, not the text (nd-lang probes G12X, G12E on lane 2) */
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0 && mon_read_command_buffer_char() == -1,
          "ND-500 12B through the descriptor: normal return, device 0 gives neither the text nor a CR (G12X)");
}

/* 3B on the ND-100: T the device, A the strategy, X the address of the 8-word table; back at
 * P+1 with A, D, T and X as loaded, every case (nd-lang tests/moncall/golden/nd100/M3.out,
 * SINTRAN III VSX/500 L on nd100x, two boots), strategy 8 too. On the ND-500 strategy 8 is 174B. */
static void test_3B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 3B SetEcho ==\n");
    for (int k = 0; k < 8; k++) nd100_mem[04000 + k] = 0177777;
    nd100_init(&c); c.t = 1; c.a = 7; c.x = 04000; c.d = 03777;
    check(run_nd100(&ctx, &c, 03) == MON_SUCCESS && c.skip == 0 && c.a == 7 && c.t == 1 && c.x == 04000
              && c.d == 03777 && mon_get_echo_strategy(1) == 7,
          "ND-100 3B strategy 7, table all set: P+1, registers as loaded (M3 02), strategy 7 set");
    nd100_init(&c); c.t = 1; c.a = 0177777; c.x = 04000;
    check(run_nd100(&ctx, &c, 03) == MON_SUCCESS && c.skip == 0 && c.a == 0177777 && mon_get_echo_strategy(1) == -1,
          "ND-100 3B strategy -1 (177777B): P+1, A as loaded (M3 04), read as -1 (no echo)");
    nd100_init(&c); c.t = 1; c.a = 010; c.x = 04000;
    (void)run_nd100(&ctx, &c, 03);
    check(c.skip == 0 && c.a == 010 && c.t == 1 && c.x == 04000,
          "ND-100 3B strategy 8: P+1, A as loaded, no error in A (M3 06)");
    nd100_init(&c); c.t = 0777; c.a = 0; c.x = 04000;
    check(run_nd100(&ctx, &c, 03) == MON_SUCCESS && c.skip == 0 && c.t == 0777 && mon_get_echo_strategy(1) == 0,
          "ND-100 3B device 777B: P+1, the own terminal set (M3 07)");

    /* ND-500: strategy 8 is 174B (nd-lang tests/moncall/golden/nd500/M3.out) */
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 1u); mock_write_word(NULL, 0x304, 8u);
    ctx.arg_count = 3; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304; ctx.arg_addresses[2] = 0x400;
    ctx.mon_number = 03;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_ILLEGAL_PARAMETER,
          "ND-500 3B strategy 8: 174B");
    mock_write_word(NULL, 0x304, 0u);
    check(run_nd500(&ctx) == MON_SUCCESS && mon_get_echo_strategy(1) == 0, "ND-500 3B strategy 0: normal return");

    /* Strategies 0 to 6 are SINTRAN's tables ECH0 to ECH6 (044-S3IDPIT 006510B..006570B): a
     * set bit, bit 15 - (c mod 16) of word c / 16, means no echo. */
    mon_set_echo_strategy(1, 0, NULL);
    check(mon_should_echo_char(1, 'A') && mon_should_echo_char(1, 1) && !mon_should_echo_char(1, 0177),
          "echo table ECH0: everything but DEL (word 7 is 000001B)");
    mon_set_echo_strategy(1, 1, NULL);
    check(mon_should_echo_char(1, 'a') && mon_should_echo_char(1, 7) && !mon_should_echo_char(1, 1)
              && !mon_should_echo_char(1, 015) && !mon_should_echo_char(1, 0177),
          "echo table ECH1 (word 0 177377B): printables and BEL, no other control character, no DEL");
    mon_set_echo_strategy(1, 2, NULL);
    check(mon_should_echo_char(1, 015) && mon_should_echo_char(1, 012) && mon_should_echo_char(1, 7)
              && !mon_should_echo_char(1, 033) && mon_should_echo_char(1, 'Z'),
          "echo table ECH2 (word 0 177333B): printables, BEL, LF and CR");
    mon_set_echo_strategy(1, 3, NULL);
    check(mon_should_echo_char(1, '1') && mon_should_echo_char(1, '9') && !mon_should_echo_char(1, '0')
              && !mon_should_echo_char(1, ':') && !mon_should_echo_char(1, 'A'),
          "echo table ECH3 (word 3 100077B): only the digits 1 to 9");
    mon_set_echo_strategy(1, 5, NULL);
    check(mon_should_echo_char(1, ' ') && mon_should_echo_char(1, 'z') && !mon_should_echo_char(1, 0176)
              && !mon_should_echo_char(1, 015),
          "echo table ECH5 (word 7 000003B): printables but ~ and DEL");
    mon_set_echo_strategy(1, 0, NULL);

    /* Break strategies 3 to 6 are SINTRAN's tables BRK3 to BRK6 (044-S3IDPIT 006450B..006500B):
     * a set bit breaks. The same answers came from 503B on lane 2 (nd-lang G503S, G503Y). */
    mon_set_break_strategy(1, 3, NULL, 0);
    check(!mon_is_break_char(1, '1') && !mon_is_break_char(1, '9') && mon_is_break_char(1, '0')
              && mon_is_break_char(1, 'A') && mon_is_break_char(1, ' '),
          "break table BRK3 (word 3 100077B): all but the digits 1 to 9");
    mon_set_break_strategy(1, 4, NULL, 0);
    check(!mon_is_break_char(1, 'b') && !mon_is_break_char(1, ' ') && mon_is_break_char(1, ',')
              && mon_is_break_char(1, '1'),
          "break table BRK4: all but space and letters");
    mon_set_break_strategy(1, 5, NULL, 0);
    check(!mon_is_break_char(1, 'b') && !mon_is_break_char(1, ',') && mon_is_break_char(1, 015)
              && mon_is_break_char(1, 0177),
          "break table BRK5 (word 7 000003B): control characters, ~ and DEL");
    mon_set_break_strategy(1, 6, NULL, 0);
    check(mon_is_break_char(1, 015) && !mon_is_break_char(1, 012) && !mon_is_break_char(1, ',')
              && !mon_is_break_char(1, 'b'),
          "break table BRK6 (word 0 000004B): CR only");
    check(mon_echo_drops_unechoed(3) && mon_echo_drops_unechoed(8) && !mon_echo_drops_unechoed(2)
              && !mon_echo_drops_unechoed(-1),
          "TECHO: echo strategies 3 to 8 drop what they do not echo, -1 to 2 do not");
    mon_terminal_state_reset();
}

/* ---- an input console: the bytes of in_text, then nothing (not the end: a wait) ---------- */
static const char *in_text;
static size_t in_pos;
static int in_read_char(void *c) { (void)c; return in_text[in_pos] ? (int)(uint8_t)in_text[in_pos++] : -1; }
static bool in_char_available(void *c) { (void)c; return in_text[in_pos] != '\0'; }
static ConsoleIO input_console = { .read_char = in_read_char, .write_char = capture_char,
                                   .char_available = in_char_available };

static MonResult run_with_input(MonContext *ctx, MonNd100 *c, const char *typed)
{
    in_text = typed; in_pos = 0;
    mon_file_table_set_console(&input_console);
    MonResult r = c ? mon_nd100_dispatch(ctx, c) : mon_dispatch(ctx);
    mon_file_table_set_console(NULL);
    return r;
}

/* 1B on the ND-100: T the device; the byte in A on the skip return; an error number in A at
 * P+1 (manual p.319 MAC example; nd-lang tests/moncall/golden/nd100/M1.out cases 01 and 04:
 * 777B and 177777B in T gave P+1 with 124B in A, SINTRAN III VSX/500 L on nd100x, two boots).
 * Nothing typed yet: the call waits, and nothing is written back on either CPU (the front end
 * makes the call again). ND-500: the byte in W1 and the second argument on success; on an
 * error neither is written (golden/nd500/M1.out). */
static void test_1B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 1B InByte ==\n");
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
    nd100_init(&c); c.t = 1; c.a = 0177;
    check(run_with_input(&ctx, &c, "Q") == MON_SUCCESS && c.skip == 1 && c.a == 0121 && c.t == 1,
          "ND-100 1B T=1, Q typed: skip return, 121B in A, T as loaded");
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
    nd100_init(&c); c.t = 1; c.a = 0177;
    (void)run_with_input(&ctx, &c, "");
    check(ctx.wait_requested == 1 && ctx.wait_device == 1 && c.skip == -1 && c.a == 0177,
          "ND-100 1B T=1, nothing typed: a wait, no return written (skip not set, A as loaded)");
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
    nd100_init(&c); c.t = 0777; c.a = 0177;
    check(run_with_input(&ctx, &c, "Q") == MON_ERROR && c.skip == 0 && c.a == 0124 && in_pos == 0,
          "ND-100 1B T=777B: P+1, 124B in A, nothing read (M1 case 01)");
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 01;
    nd100_init(&c); c.t = 0177777; c.a = 0177;
    check(run_with_input(&ctx, &c, "Q") == MON_ERROR && c.skip == 0 && c.a == 0124,
          "ND-100 1B T=177777B: P+1, 124B in A (M1 case 04)");

    /* ND-500 */
    mock_init_ctx(&ctx); ctx.set_i1 = mock_set_i1; last_i1 = 0;
    mock_write_word(NULL, 0x100, 1u); mock_write_word(NULL, 0x104, 0x55555555u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 01;
    check(run_with_input(&ctx, NULL, "Q") == MON_SUCCESS && ctx.error_flag == 0 && last_i1 == 0121
              && mock_read_word(NULL, 0x104) == 0121u,
          "ND-500 1B (1, v), Q typed: normal return, 121B in W1 and in v");
    mock_init_ctx(&ctx); ctx.set_i1 = mock_set_i1; last_i1 = 7;
    mock_write_word(NULL, 0x100, 1u); mock_write_word(NULL, 0x104, 0x55555555u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 01;
    (void)run_with_input(&ctx, NULL, "");
    check(ctx.wait_requested == 1 && last_i1 == 7 && mock_read_word(NULL, 0x104) == 0x55555555u,
          "ND-500 1B (1, v), nothing typed: a wait, W1 and v not written");
    mock_init_ctx(&ctx); ctx.set_i1 = mock_set_i1; last_i1 = 7;
    mock_write_word(NULL, 0x100, 0777u); mock_write_word(NULL, 0x104, 0x55555555u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 01;
    check(run_with_input(&ctx, NULL, "Q") == MON_ERROR && ctx.error_code == 0124 && last_i1 == 7
              && mock_read_word(NULL, 0x104) == 0x55555555u,
          "ND-500 1B (777B, v): K set, 124B, v not written (golden/nd500/M1.out case 01)");
}

/* 11B and 113B, nd-lang probe MONPA under SINTRAN III VSX/500 L on nd100x (lane 2):
 *   11B   case 06: P+1, the time in A (high) and D (low), T and X as loaded
 *   113B  case 07: A the list address; P+1, A D T X as loaded; the seven words units within the
 *                  second (46B), seconds, minutes, hours, day, month, the full year (3704B) */
static void test_11B_113B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 11B GetBasicTime, 113B GetCurrentTime ==\n");
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 011;
    nd100_init(&c); c.a = 7; c.d = 0; c.t = 0; c.x = 026;
    const uint32_t before = mon_clock_system_basic_units();
    check(run_nd100(&ctx, &c, 011) == MON_SUCCESS && c.skip == 0 && c.t == 0 && c.x == 026,
          "ND-100 11B: P+1, T and X as loaded (MONPA 06)");
    const uint32_t got = ((uint32_t)c.a << 16) | c.d;
    check(got >= before && got <= mon_clock_system_basic_units(), "ND-100 11B: the time as a double word, A high, D low");

    mock_init_ctx(&ctx); ctx.set_i1 = mock_set_i1; last_i1 = 0xFFFFFFFFu;
    ctx.arg_count = 0; ctx.mon_number = 011;
    check(run_nd500(&ctx) == MON_SUCCESS && last_i1 != 0xFFFFFFFFu, "ND-500 11B with no argument: the time in W1");

    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);   /* 1990-01-01 12:00:00 UTC */
    for (int k = 0; k < 7; k++) nd100_mem[05000 + k] = 0177777;
    nd100_mem[04700] = 05000;                                     /* the list: one entry */
    memset(&ctx, 0, sizeof ctx);
    nd100_init(&c); c.a = 04700; c.d = 0; c.t = 031; c.x = 032;
    check(run_nd100(&ctx, &c, 0113) == MON_SUCCESS && c.skip == 0 && c.a == 04700 && c.t == 031 && c.x == 032,
          "ND-100 113B: P+1, A D T X as loaded (MONPA 07)");
    check(nd100_mem[05000] == 0 && nd100_mem[05001] == 0 && nd100_mem[05002] == 0 && nd100_mem[05003] == 12
              && nd100_mem[05004] == 1 && nd100_mem[05005] == 1 && nd100_mem[05006] == 1990,
          "ND-100 113B: units in the second, s, min, h, day, month, full year in the 7 words");

    mock_init_ctx(&ctx);
    for (int k = 0; k < 7; k++) mock_write_word(NULL, 0x200 + 4u * (uint32_t)k, 0xFFFFFFFFu);
    ctx.arg_count = 1; ctx.arg_addresses[0] = 0x200; ctx.mon_number = 0113;
    check(run_nd500(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x200) == 0 && mock_read_word(NULL, 0x20C) == 12
              && mock_read_word(NULL, 0x218) == 1990,
          "ND-500 113B: seven 32-bit words, units in the second first, the full year last");
    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0113;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_MISSING_PARAMETER, "ND-500 113B with no argument: 157B");
    mon_clock_clear_deterministic();
}

/* 113B with the host clock: the host's local date 30 years back (nd-lang
 * docs/analysis-sintran-dates.md section 6). The rule itself: test_dates.c. */
static void test_113B_years_back(void)
{
    MonContext ctx; MonNd100 c;
    struct tm want;
    printf("== 113B, 30 years back ==\n");
    const time_t before = time(NULL);
    for (int k = 0; k < 7; k++) nd100_mem[05000 + k] = 0177777;
    nd100_mem[04700] = 05000;
    memset(&ctx, 0, sizeof ctx);
    nd100_init(&c); c.a = 04700;
    const int ok = run_nd100(&ctx, &c, 0113) == MON_SUCCESS;
    const time_t after = time(NULL);
    int match = 0;
    for (time_t t = before; t <= after; t++) {
        want = *localtime(&t);
        if (want.tm_mon == 1 && want.tm_mday == 29) want.tm_mday = 28;
        if (nd100_mem[05003] == want.tm_hour && nd100_mem[05002] == want.tm_min &&
            nd100_mem[05004] == want.tm_mday && nd100_mem[05005] == want.tm_mon + 1 &&
            nd100_mem[05006] == want.tm_year + 1900 - 30) match = 1;
    }
    check(ok && match, "ND-100 113B: the host's date, 30 years back");
    /* a pinned instant is SINTRAN III's date, given as it is, past 2000 too */
    mon_clock_set_deterministic((time_t)1391212800LL);   /* 2014-02-01 00:00:00 UTC */
    mock_init_ctx(&ctx);
    ctx.arg_count = 1; ctx.arg_addresses[0] = 0x200; ctx.mon_number = 0113;
    check(run_nd500(&ctx) == MON_SUCCESS && mock_read_word(NULL, 0x210) == 1 && mock_read_word(NULL, 0x214) == 2
              && mock_read_word(NULL, 0x218) == 2014,
          "ND-500 113B, pinned to 1 February 2014: the same, the full year");
    mon_clock_clear_deterministic();
}

/* 4B on the ND-100: T the device, A the strategy, X the table address, D the count; back at
 * P+1 with the registers as loaded, every case (nd-lang probe MONPA cases 01 to 05 and 13,
 * SINTRAN III VSX/500 L on nd100x), the strategy 12B too. */
static void test_4B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 4B SetBreak ==\n");
    nd100_init(&c); c.t = 022; c.a = 1; c.d = 0155242; c.x = 023;
    check(run_nd100(&ctx, &c, 04) == MON_SUCCESS && c.skip == 0 && c.a == 1 && c.d == 0155242 && c.t == 022
              && c.x == 023 && mon_get_break_strategy(1) == 1,
          "ND-100 4B strategy 1 with BASIC's registers: P+1, registers as loaded (MONPA 02), strategy 1 set");
    for (int k = 0; k < 8; k++) nd100_mem[04000 + k] = 0;
    nd100_mem[04001] = 002000;                                    /* CR (15B) */
    nd100_init(&c); c.t = 1; c.a = 7; c.d = 5; c.x = 04000;
    check(run_nd100(&ctx, &c, 04) == MON_SUCCESS && c.skip == 0 && c.a == 7 && c.d == 5 && c.x == 04000
              && mon_get_break_strategy(1) == 7,
          "ND-100 4B strategy 7, a table, 5 characters: P+1, registers as loaded (MONPA 04), strategy 7 set");
    nd100_init(&c); c.t = 0; c.a = 0; c.d = 0; c.x = 0;
    check(run_nd100(&ctx, &c, 04) == MON_SUCCESS && c.skip == 0 && c.a == 0 && mon_get_break_strategy(1) == 0,
          "ND-100 4B strategy 0 with GPM's registers (T 0): P+1 (MONPA 13), strategy 0 set");
    nd100_init(&c); c.t = 1; c.a = 012; c.d = 0; c.x = 04000;
    (void)run_nd100(&ctx, &c, 04);
    check(c.skip == 0 && c.a == 012 && c.t == 1 && c.x == 04000,
          "ND-100 4B strategy 12B: P+1, A as loaded, no error in A (MONPA 05)");

    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x300, 1u); mock_write_word(NULL, 0x304, 2u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x300; ctx.arg_addresses[1] = 0x304; ctx.mon_number = 04;
    check(run_nd500(&ctx) == MON_SUCCESS && mon_get_break_strategy(1) == 2, "ND-500 4B (1, 2) with two arguments: strategy 2 set");
    ctx.arg_count = 1;
    check(run_nd500(&ctx) == MON_ERROR && ctx.error_code == MON_ERR_MISSING_PARAMETER, "ND-500 4B with one argument: 157B");
}

static void test_64B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 64B WarningMessage ==\n");
    /* nd-lang probe MONPC case 01: A 56B, D 123456B, T 1234B, X 4321B */
    nd100_init(&c); c.a = 056; c.d = 0123456; c.t = 01234; c.x = 04321;
    check(run_nd100(&ctx, &c, 064) == MON_SUCCESS && c.skip == 0 &&
              strcmp(out_text, "\r\nNO SUCH FILE NAME\r\n") == 0,
          "ND-100 64B A=56B: CR LF NO SUCH FILE NAME CR LF, back at P+1 (MONPB, MONPC 01)");
    check(c.a == 056 && c.d == 056 && c.t == 01234 && c.x == 04321,
          "ND-100 64B: D holds the code, A, T and X as they were (MONPC 01)");
    nd100_init(&c); c.a = 1; c.d = 0123456;
    check(run_nd100(&ctx, &c, 064) == MON_SUCCESS &&
              strcmp(out_text, "\r\n\"      1\" ERROR CODE OUTSIDE RANGE\r\n") == 0 && c.d == 1,
          "ND-100 64B A=1: \"      1\" ERROR CODE OUTSIDE RANGE (MONPB, MONPC 02)");
    nd100_init(&c); c.a = 0177777; c.d = 0123456;
    check(run_nd100(&ctx, &c, 064) == MON_SUCCESS && strcmp(out_text, "\r\n\r\n") == 0 && c.d == 0177777,
          "ND-100 64B A=177777B: an empty line (MONPC 05)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0104u);
    ctx.arg_count = 1; ctx.arg_addresses[0] = 0x100; ctx.mon_number = 064;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0 &&
              strcmp(out_text, "\r\nNO SUCH ACCESS CODE\r\n") == 0,
          "ND-500 64B (104B): the same text as the ND-100 (not measured on the ND-500)");
}

static void test_114B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 114B GetTimeUsed ==\n");
    /* The CPU time of the calling program's machine since the log-in: instructions over the rate
     * (nd-lang probes GTPC and MONPD, lane 2: the ND-500 time for an ND-500 program, the ND-100 time
     * for an ND-100 one). Rates of 1000 and 2000 instructions a second; 3 s of ND-100, 75 s of ND-500. */
    memset(mon_session()->cpu_instructions, 0, sizeof mon_session()->cpu_instructions);
    mon_cpu_rate_set(MON_CPU_ND100, 1000u);
    mon_cpu_rate_set(MON_CPU_ND500, 2000u);
    mon_program()->cpu = MON_CPU_ND100;
    mon_cpu_executed(MON_CPU_ND100, 3019u);
    mon_cpu_executed(MON_CPU_ND500, 150000u);
    /* nd-lang probe MONPD: A 1, D 123456B, T 1234B, X 4321B; back at P+1, the time in A and D */
    nd100_init(&c); c.a = 1; c.d = 0123456; c.t = 01234; c.x = 04321;
    check(run_nd100(&ctx, &c, 0114) == MON_SUCCESS && c.skip == 0 && c.t == 01234 && c.x == 04321,
          "ND-100 114B: back at P+1, T and X as they were (MONPD)");
    check(c.a == 0 && c.d == 150u, "ND-100 114B: the ND-100 time (3.019 s cut to 150 units), high half in A, low half in D");
    {
        uint64_t u = 0;
        check(mon_cpu_time_units(NULL, MON_CPU_ND100, true, &u) == 0 && u == 150u,
              "the program's own CPU time: the ND-100 instructions while it ran");
    }
    mon_program()->cpu = MON_CPU_ND500;
    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0114; last_i1 = 0xFFFFFFFFu; ctx.set_i1 = mock_set_i1;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0 && last_i1 == 3750u,
          "ND-500 114B: the ND-500 time in W1 (75 s, 3750 units: GTPC)");
    mon_cpu_rate_set(MON_CPU_ND500, 0u);
    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0114; ctx.set_i1 = mock_set_i1;
    (void)run_nd500(&ctx);
    check(ctx.halt_requested, "114B with no rate given by the host: stops by name");
    /* An ND-500 program calling 114B when the host has reported no ND-500 instructions at all: the program is
     * running, so its machine has run instructions, and 0 would be an answer nothing measured (COBOL-85-K01 on
     * sintranx printed "Lines/minute (CPU time): n17727" from two such 0s; the application lane, 2026-12-23).
     * It stops by name, with or without a rate. */
    memset(mon_session()->cpu_instructions, 0, sizeof mon_session()->cpu_instructions);
    mon_cpu_rate_set(MON_CPU_ND500, 2000u);
    mock_init_ctx(&ctx); ctx.arg_count = 0; ctx.mon_number = 0114; ctx.set_i1 = mock_set_i1;
    (void)run_nd500(&ctx);
    check(ctx.halt_requested, "ND-500 114B with no ND-500 instructions reported: stops by name");
    mon_cpu_rate_set(MON_CPU_ND500, 0u);
    mon_program()->cpu = MON_CPU_NONE;
}

static void test_43B(void)
{
    MonContext ctx; MonNd100 c;
    static const uint16_t skips[] = { 0101, 0777, 0, 1, 0177777, 0177776 };
    printf("== 43B CloseFile ==\n");
    /* nd-lang tests/moncall/golden/nd100/M43.out: these skipped; 177775B (-3) gave 127B at P+1 */
    for (size_t k = 0; k < sizeof skips / sizeof skips[0]; k++) {
        nd100_init(&c); c.t = skips[k]; c.a = 0123;
        check(run_nd100(&ctx, &c, 043) == MON_SUCCESS && c.skip == 1 && c.t == skips[k],
              "ND-100 43B: skip for 101B, 777B, 0, 1, 177777B and 177776B (M43 01 to 08)");
    }
    nd100_init(&c); c.t = 0177775;
    check(run_nd100(&ctx, &c, 043) == MON_ERROR && c.skip == 0 && c.a == 0127,
          "ND-100 43B T=177775B (-3): P+1, 127B in A (M43)");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0xFFFFFFFDu);
    ctx.arg_count = 1; ctx.arg_addresses[0] = 0x100; ctx.mon_number = 043;
    check(run_nd500(&ctx) == MON_SUCCESS && ctx.error_flag == 0,
          "ND-500 43B -3: the normal return (M43)");
}

static void test_76B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 76B SetBlockSize ==\n");
    /* nd-lang tests/moncall/golden/nd100/M76.out: 101B, 777B and 177777B gave 132B at P+1; the
     * sizes on the open scratch file are in test/integration (test_nd100_50B) */
    static const uint16_t nofile[] = { 0101, 0777, 0177777 };
    for (size_t k = 0; k < sizeof nofile / sizeof nofile[0]; k++) {
        nd100_init(&c); c.t = nofile[k]; c.a = 512;
        check(run_nd100(&ctx, &c, 076) == MON_ERROR && c.skip == 0 && c.a == 0132,
              "ND-100 76B on 101B, 777B, 177777B: P+1, 132B in A (M76)");
    }
}

/* 36B NoWaitSwitch and 307B TerminalNoWait on the ND-100: A = the address of a list of three
 * addresses (device, IOFlag, flag); back at P+1 always, A 0 on success, A 177777B on an error;
 * the other registers as loaded. nd-lang tests/moncall/golden/nd100/M36.out and M307.out, SINTRAN
 * III VSX/500 L on nd100x, twice on two boots: device 1 gave 0 for every IOFlag and flag (cases
 * 01 to 04, 09 to 11); devices 0, 777B, 100B and 177777B gave 177777B (cases 05 to 08). */
static void test_36B_307B(void)
{
    MonContext ctx; MonNd100 c;
    static const uint16_t mons[2] = { 036, 0307 };
    static const uint16_t dev[11] = { 1, 1, 1, 1, 0, 0777, 0100, 0177777, 1, 1, 1 };
    static const uint16_t iof[11] = { 0, 0, 1, 1, 0, 0, 0, 0, 2, 0, 0 };
    static const uint16_t flg[11] = { 1, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0 };
    static const uint16_t want[11] = { 0, 0, 0, 0, 0177777, 0177777, 0177777, 0177777, 0, 0, 0 };
    printf("== 36B NoWaitSwitch and 307B TerminalNoWait ==\n");
    for (int m = 0; m < 2; m++) {
        for (int k = 0; k < 11; k++) {
            nd100_mem[0500] = 0510; nd100_mem[0501] = 0511; nd100_mem[0502] = 0512;
            nd100_mem[0510] = dev[k]; nd100_mem[0511] = iof[k]; nd100_mem[0512] = flg[k];
            nd100_init(&c); c.a = 0500; c.d = 0123456; c.t = 0123456; c.x = 0123456;
            run_nd100(&ctx, &c, mons[m]);
            check(!ctx.halt_requested && c.skip == 0 && c.a == want[k]
                      && c.d == 0123456 && c.t == 0123456 && c.x == 0123456,
                  m == 0 ? "ND-100 36B: P+1, A 0 for device 1, 177777B for 0, 777B, 100B, 177777B (M36)"
                         : "ND-100 307B: P+1, A 0 for device 1, 177777B for 0, 777B, 100B, 177777B (M307)");
        }
        mon_set_input_no_wait(1u, false);
    }
}

/* 66B InBufferSpace on the ND-100: T the device; the skip return with the count in A for
 * device 1; 240B in A at P+1 for any other (nd-lang tests/moncall/golden/nd100/M66.out, SINTRAN
 * III VSX/500 L on nd100x, two boots: T 0, 777B, 100B, 101B and 177777B gave 240B). */
static size_t in_peek(void *c, uint8_t *out, size_t max)
{
    (void)c;
    size_t n = strlen(in_text + in_pos);
    for (size_t i = 0; i < n && i < max; i++) out[i] = (uint8_t)in_text[in_pos + i];
    return n;
}
/* 14B ClearOutBuffer on the ND-100, as the real COS-CONN-TO-E02 calls it before it prints
 * "-- CONNECTION TIMEOUT --": T 1, the skip return, A D T X as loaded (lane 2 guest MON trace,
 * P=135066B: [GMON 14B] A=000001 D=000027 T=000001 X=004153, [GRET 14B] skip with the same; nd-lang
 * docs/measurements/connect-to-sintranx-lane2-2026-12-08.md section 2). Any other T was not
 * measured and stops by name. */
static void test_14B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 14B ClearOutBuffer ==\n");
    nd100_init(&c); c.t = 1; c.a = 1; c.d = 027; c.x = 04153;
    run_nd100(&ctx, &c, 014);
    check(!ctx.halt_requested && c.skip == 1 && c.a == 1 && c.d == 027 && c.t == 1 && c.x == 04153,
          "ND-100 14B T 1: the skip return, A D T X as loaded (lane 2, COS-CONN-TO-E02 P=135066B)");
    check(out_len == 0, "ND-100 14B T 1 prints nothing");
    nd100_init(&c); c.t = 2; c.a = 1;
    run_nd100(&ctx, &c, 014);
    check(ctx.halt_requested, "ND-100 14B T 2: not measured, stopped by name");
}

static void test_66B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 66B InBufferSpace ==\n");
    static const uint16_t bad[5] = { 0, 0777, 0100, 0101, 0177777 };
    for (int k = 0; k < 5; k++) {
        nd100_init(&c); c.t = bad[k]; c.a = 0555; c.d = 0123456;
        run_nd100(&ctx, &c, 066);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 0240 && c.t == bad[k] && c.d == 0123456,
              "ND-100 66B T 0, 777B, 100B, 101B, 177777B: P+1, 240B in A (M66 02 to 06)");
    }
    input_console.peek_waiting = in_peek;
    nd100_init(&c); c.t = 1; c.a = 0555;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 066;
    run_with_input(&ctx, &c, "");
    check(!ctx.halt_requested && c.skip == 1 && c.a == 0 && c.t == 1,
          "ND-100 66B T 1, nothing typed: the skip return, 0 in A (M66 01)");
    nd100_init(&c); c.t = 1; c.a = 0555;
    memset(&ctx, 0, sizeof ctx); ctx.mon_number = 066;
    run_with_input(&ctx, &c, "QWE");
    check(!ctx.halt_requested && c.skip == 1 && c.a == 3,
          "ND-100 66B T 1, three bytes waiting: the skip return, 3 in A (count as MC27)");
    input_console.peek_waiting = NULL;
}

/* 32B OutMessage on the ND-100: X the word address of a text that ends with an apostrophe
 * (047B); the text up to the apostrophe is printed; back at P+1 with A D T as loaded and X at the
 * word after the one that holds the apostrophe. SINTRAN III VSX/500 L on nd100x (lane 2):
 * nd-lang tests/moncall/golden/nd100/M32.out, two boots (HELLO' at 153B gave X 156B, A' at
 * 201B 202B, AB CD EF' at 225B 232B, 72 characters at 255B 322B, ' at 345B 346B), and probe
 * MONQM run again 2026-12-01 (ABC' at 110B gave 112B, A B 240B 247B C ' at 123B 126B). The
 * carved MSG worker adds the bytes it scanned, halved to words, to the saved X (NDInsight
 * mon-analysis 32B-OutMessage, 102506B..102512B). */
static void test_32B(void)
{
    MonContext ctx; MonNd100 c;
    static const char *const text[5] = { "HELLO'", "A'", "AB CD EF'", "'", "AB'" };
    static const uint16_t at[5] = { 0153, 0201, 0225, 0345, 0110 };
    static const uint16_t after[5] = { 0156, 0202, 0232, 0346, 0112 };
    static const char *const printed[5] = { "HELLO", "A", "AB CD EF", "", "AB" };
    printf("== 32B OutMessage ==\n");
    for (int k = 0; k < 5; k++) {
        nd100_put_text(at[k], text[k]);
        nd100_init(&c); c.a = 1; c.d = 2; c.t = 3; c.x = at[k];
        run_nd100(&ctx, &c, 032);
        check(!ctx.halt_requested && c.skip == 0 && c.a == 1 && c.d == 2 && c.t == 3 && c.x == after[k]
                  && strcmp(out_text, printed[k]) == 0,
              "ND-100 32B: the text printed, P+1, A D T as loaded, X past the word with the apostrophe (M32, MONQM)");
    }
}

/* 56B SetUserParam and 57B GetUserParam on the ND-100: A the parameter list, its entry 0 the
 * address of five words. Measured on SINTRAN III VSX/500 L on nd100x (lane 2), nd-lang probes
 * MONUP and MONUQ (docs/measurements/nd100-user-param-2026-12-09.md): after log-in 57B gave five
 * zeros; 56B with 1 2 3 4 5; 57B then gave 1 2 3 4 5, and so did 57B in the next program of the
 * same log-in. Each call came back at P+1 with A = 0. */
static void test_56B_57B(void)
{
    MonContext ctx; MonNd100 c;
    printf("== 56B SetUserParam, 57B GetUserParam ==\n");
    mon_terminal_state_init();
    for (int k = 0; k < 5; k++) nd100_mem[02000 + k] = 0177777;
    nd100_mem[01770] = 02000;
    nd100_init(&c); c.a = 01770; c.d = 4; c.t = 5; c.x = 6;
    run_nd100(&ctx, &c, 057);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0 && c.d == 4 && c.t == 5 && c.x == 6,
          "ND-100 57B: P+1, A 0, D T X as loaded (MONUP row a)");
    check(nd100_mem[02000] == 0 && nd100_mem[02001] == 0 && nd100_mem[02002] == 0
              && nd100_mem[02003] == 0 && nd100_mem[02004] == 0,
          "ND-100 57B after log-in: five zeros (MONUP row a)");
    for (int k = 0; k < 5; k++) nd100_mem[02100 + k] = (uint16_t)(k + 1);
    nd100_mem[01771] = 02100;
    nd100_init(&c); c.a = 01771;
    run_nd100(&ctx, &c, 056);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0, "ND-100 56B: P+1, A 0 (MONUP row b)");
    nd100_init(&c); c.a = 01770;
    run_nd100(&ctx, &c, 057);
    check(!ctx.halt_requested && c.skip == 0 && c.a == 0 && nd100_mem[02000] == 1
              && nd100_mem[02001] == 2 && nd100_mem[02002] == 3 && nd100_mem[02003] == 4
              && nd100_mem[02004] == 5,
          "ND-100 57B after 56B: the five words set (MONUP row c, MONUQ row a)");
    mon_terminal_state_init();
}

/* Logical device 3, paper tape punch 1, the one character device on the lane-2 pack that is no terminal
 * (mon_is_plain_char_device). nd-lang probe nd500-probes/DEV504.PLNC, lane 2 2026-12-10 (SINTRAN III
 * VSX/500 L, PLANC-500 program, user LANE2; nd-lang BUGS.md H19): with device 3 not reserved 2B, 22B, 24B,
 * 162B and 504B all gave ERRCODE 5; after 122B (output part, WaitFlag 1, status 0) 2B, 162B and 504B
 * returned normally and 22B and 24B gave 240B. Here no punch exists, so a call that would take the bytes
 * stops by name; nothing may reach the console. */
static void put_desc_call(MonContext *ctx, uint32_t mon, uint32_t dev)
{
    mock_init_ctx(ctx);
    memcpy(&mock_mem[0x400], "PQPQPQPQ", 8);
    mock_write_word(NULL, 0x300, dev);
    mock_write_word(NULL, 0x310, 8u); mock_write_word(NULL, 0x314, 0x400u);
    ctx->arg_count = 2; ctx->arg_addresses[0] = 0x300; ctx->arg_addresses[1] = 0x310; ctx->mon_number = mon;
    if (mon == 0504u) {   /* 504B: DeviceNo, NoOfBytes, the bytes */
        mock_write_word(NULL, 0x304, 8u);
        ctx->arg_count = 3; ctx->arg_addresses[1] = 0x304; ctx->arg_addresses[2] = 0x400;
    }
}

static void test_plain_device(void)
{
    MonContext ctx; MonNd100 c;
    static const uint32_t calls[4] = { 022u, 024u, 0162u, 0504u };
    static const char *const names[4] = { "22B", "24B", "162B", "504B" };
    char what[160];
    printf("== output calls on logical device 3 (DEV504) ==\n");
    check(mon_is_plain_char_device(3u) && !mon_is_plain_char_device(1u) && !mon_is_plain_char_device(2u) &&
          !mon_is_plain_char_device(011u) && !mon_is_plain_char_device(044u) && !mon_is_plain_char_device(0100u),
          "3 is the one plain character device (not 1, 2, 11B, a terminal, a file number)");
    for (int k = 0; k < 4; k++) {
        put_desc_call(&ctx, calls[k], 3u);
        MonResult r = run_nd500(&ctx);
        snprintf(what, sizeof what, "ND-500 %s to device 3 not reserved: ERRCODE 5, nothing printed (DEV504)", names[k]);
        check(r == MON_ERROR && ctx.error_flag && ctx.error_code == 5 && out_len == 0 && !ctx.halt_requested, what);
    }
    check(mon_reserve_device(3u, IO_FLAG_OUTPUT, false) == 0, "122B of device 3, output part: reserved");
    for (int k = 0; k < 2; k++) {
        put_desc_call(&ctx, calls[k], 3u);
        MonResult r = run_nd500(&ctx);
        snprintf(what, sizeof what, "ND-500 %s to device 3 reserved: ERRCODE 240B, nothing printed (DEV504)", names[k]);
        check(r == MON_ERROR && ctx.error_flag && ctx.error_code == 0240 && out_len == 0 && !ctx.halt_requested, what);
    }
    for (int k = 2; k < 4; k++) {
        put_desc_call(&ctx, calls[k], 3u);
        MonResult r = run_nd500(&ctx);
        snprintf(what, sizeof what, "ND-500 %s to device 3 reserved: SINTRAN III takes the bytes, no punch here: "
                 "stops by name, nothing printed", names[k]);
        check(r == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "no such device here") != NULL &&
              out_len == 0, what);
    }
    nd100_init(&c); c.t = 3;
    nd100_put_text(0, "PQ");
    check(run_nd100(&ctx, &c, 022) == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "not measured") != NULL &&
          out_len == 0, "ND-100 22B to device 3: not measured, stops by name, nothing printed");
    check(mon_release_device(3u, IO_FLAG_OUTPUT) == 0, "123B of device 3, output part");
}

/* Logical device 0: nd-lang probe nd500-probes/DEV505.PLNC, lane 2 2026-12-10 (SINTRAN III VSX/500 L,
 * PLANC-500 program, user LANE2; nd-lang BUGS.md H19): 2B, 22B, 24B, 162B and 504B all returned normally and
 * nothing was printed (162B ReturnStatus 0), before and after 122B of 0 (status -1). As 2B of 0 (M2 case 05). */
static void test_device_0(void)
{
    MonContext ctx; MonNd100 c;
    static const uint32_t calls[4] = { 022u, 024u, 0162u, 0504u };
    static const char *const names[4] = { "22B", "24B", "162B", "504B" };
    char what[160];
    printf("== output calls on logical device 0 (DEV505) ==\n");
    for (int k = 0; k < 4; k++) {
        put_desc_call(&ctx, calls[k], 0u);
        if (calls[k] == 0162u) { ctx.set_i1 = mock_set_i1; last_i1 = 0xF8000072u; }
        MonResult r = run_nd500(&ctx);
        snprintf(what, sizeof what, "ND-500 %s to device 0: normal return, nothing printed (DEV505)", names[k]);
        check(r == MON_SUCCESS && !ctx.error_flag && out_len == 0 && !ctx.halt_requested &&
              (calls[k] != 0162u || last_i1 == 0u), what);
    }
    nd100_init(&c); c.t = 0;
    check(run_nd100(&ctx, &c, 022) == MON_ERROR && ctx.halt_requested && strstr(ctx.halt_reason, "not measured") != NULL &&
          out_len == 0, "ND-100 22B to device 0: not measured, stops by name, nothing printed");
}

/* The host checks that it was built against the same MonSystem, MonSession and MonProgram as the library
 * (mon_layout_check, MON_LAYOUT_CHECK): a program and a library from two versions of mon_session.h read
 * fields at the wrong place with no error (sintranx BUGS S108). A size that differs is refused, named. */
static void test_layout_check(void)
{
    char why[200];
    printf("== the host's record sizes against the library's ==\n");
    why[0] = 'x';
    check(MON_LAYOUT_CHECK(why, sizeof why) == 0 && why[0] == '\0', "the same sizes: accepted, no reason");
    check(mon_layout_check(sizeof(MonSystem) - 8u, sizeof(MonSession), sizeof(MonProgram), why, sizeof why) == -1 &&
          strstr(why, "MonSystem") != NULL, "MonSystem 8 bytes smaller: refused, MonSystem named");
    check(mon_layout_check(sizeof(MonSystem), sizeof(MonSession) + 2u, sizeof(MonProgram), why, sizeof why) == -1 &&
          strstr(why, "MonSession") != NULL, "MonSession 2 bytes larger: refused, MonSession named");
    check(mon_layout_check(sizeof(MonSystem), sizeof(MonSession), sizeof(MonProgram) + 1u, why, sizeof why) == -1 &&
          strstr(why, "MonProgram") != NULL && strstr(why, "two versions") != NULL,
          "MonProgram 1 byte larger: refused, MonProgram named and why");
}

int main(void)
{
    mon_init();
    test_layout_check();
    test_1B();
    test_4B();
    test_11B_113B();
    test_113B_years_back();
    test_114B();
    test_43B();
    test_76B();
    test_3B();
    test_12B();
    test_2B();
    test_64B();
    test_22B();
    test_162B();
    test_plain_device();
    test_device_0();
    test_0B();
    test_312B();
    test_262B();
    test_262B_machine();
    test_16B_errors();
    test_32B();
    test_36B_307B();
    test_66B();
    test_14B();
    test_255B();
    test_322B();
    test_56B_alt();
    test_221B_alt();
    test_10B_alt();
    test_inbuf_alt();
    test_out_alt();
    test_out_no_writer();
    test_336B();
    test_343B();
    test_200B();
    test_200B_tadadm();
    test_200B_xfsmc();
    test_200B_xfsnd_rou_magic();
    test_200B_xfget_wtf();
    test_200B_xfcls_port0();
    test_200B_xfgst();
    test_200B_xfprv_other_user();
    test_200B_xfsin();
    test_200B_xfdmm();
    test_200B_xfscm_current();
    test_200B_xfsnd_hip_local();
    test_200B_xfsnd_last_sender();
    test_200B_remote_door();
    test_200B_tadadm_rt();
    test_200B_xfgst_wake_rt();
    test_xslet_uexpm();
    test_200B_background_wake();
    test_200B_xfgst_wake();
    test_200B_route_answer_wake();
    test_rt_run_end_xmsg();
    test_105B_124B();
    test_125B();
    test_513B();
    test_56B_57B();
    test_no_form();
    test_host_call();
    return test_finish("calling");
}
