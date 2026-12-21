/*
 * test_call_log.c - the monitor-call log (mon_call_log.h): every call of a session, in order,
 * with its number and name, the machine, the inputs (ND-100 registers, ND-500 argument
 * addresses), every word the call read or wrote in the program's memory (with the bytes as
 * text), the outputs and how the call returned. Numbers in octal with a B suffix.
 *
 * Cases (the calls' own behaviour is tested in test_calling.c; here only what the log says):
 *   ND-100 322B 'DS1D'  A -> list -> name; skip return, A 132B   (test_calling test_322B)
 *   ND-100 2B T=777B    no memory touched; P+1, 123B in A          (test_calling test_2B)
 *   ND-500 2B dev 777B  two argument words read; K set, error 123B (test_calling test_2B)
 *   log off             nothing is written
 */
#include "mon.h"
#include "mon_call_log.h"
#include "mon_calling.h"
#include "mon_segments.h"
#include "mon_session.h"
#include "test_utils.h"
#include <stdio.h>
#include <string.h>

static uint16_t nd100_mem[65536];
static uint16_t fake_read_word(void *cpu, uint16_t a) { (void)cpu; return nd100_mem[a]; }
static void fake_write_word(void *cpu, uint16_t a, uint16_t v) { (void)cpu; nd100_mem[a] = v; }

static char log_text[8192];
static size_t log_len;
static void log_sink(void *host, const char *text, size_t n)
{
    (void)host;
    if (log_len + n + 1 < sizeof log_text) {
        memcpy(log_text + log_len, text, n);
        log_len += n;
        log_text[log_len] = '\0';
    }
}

static void nd100_init(MonNd100 *c)
{
    memset(c, 0, sizeof *c);
    c->read_word = fake_read_word;
    c->write_word = fake_write_word;
    c->skip = -1;
}

static int has(const char *line)
{
    if (strstr(log_text, line) != NULL) return 1;
    printf("  not in the log: [%s]\n--- log ---\n%s-----------\n", line, log_text);
    return 0;
}

static void test_nd100(void)
{
    printf("== ND-100 ==\n");
    MonContext ctx; MonNd100 c;
    log_len = 0; log_text[0] = '\0';
    check(mon_call_log_on(mon_session(), "ND-100", log_sink, NULL) == 0, "log on");
    check(mon_segment_set("DS1D", 0132) == 0, "DS1D is segment 132B");
    nd100_init(&c);
    memset(nd100_mem, 0, sizeof nd100_mem);
    nd100_mem[01000] = 01010;
    nd100_mem[01010] = ('D' << 8) | 'S';
    nd100_mem[01011] = ('1' << 8) | 'D';
    nd100_mem[01012] = ('\'' << 8);
    c.a = 01000; c.d = 01111; c.t = 02222; c.x = 03333;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0322;
    ctx.return_address = 0123;
    check(mon_nd100_dispatch(&ctx, &c) == MON_SUCCESS, "322B DS1D succeeds");
    check(has("#1 ND-100 MON 322B "), "the call's number, machine and MON number");
    check(has("  in     A=001000B D=001111B T=002222B X=003333B L=000000B B=000000B\n"), "registers in");
    check(has("  read   001000B: 001010B  \"..\"\n"), "the list word read");
    /* the work part reads the name words more than once; the log shows each read */
    check(has("  read   001010B..001011B, 2 words: 042123B 030504B  \"DS1D\"\n"),
          "the name read, as words and as text");
    check(has("  read   001011B..001012B, 2 words: 030504B 023400B  \"1D'.\"\n"),
          "the name's end read, with the apostrophe");
    check(has("  out    A=000132B D=001111B T=002222B X=003333B L=000000B B=000000B\n"), "registers out");
    check(has("  return skip (P+2), ok\n"), "skip return");

    nd100_init(&c);
    c.t = 0777; c.a = 01102;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 02;
    check(mon_nd100_dispatch(&ctx, &c) == MON_ERROR, "2B T=777B fails");
    check(has("#2 ND-100 MON 2B "), "second call counted");
    check(has("  return P+1, error 123B\n"), "P+1 with the error code");

    /* 205B Debug is built for the ND-100 only and kept out of the registry on purpose (no ND-500 form,
     * metadata/calls/205B_Debug.yaml): its name comes from the ND-100 calling table. Function 374B: P+1,
     * A D T X as loaded (lane 2, nd-lang round28-lane2-2026-12-13.md section 1). */
    nd100_init(&c);
    c.t = 0374;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0205;
    (void)mon_nd100_dispatch(&ctx, &c);
    check(has("#3 ND-100 MON 205B Debug  return to"),
          "an ND-100-only call is named from its calling table");
    mon_segments_forget();
    mon_call_log_off(mon_session());
}

static void test_nd500(void)
{
    printf("== ND-500 ==\n");
    MonContext ctx;
    log_len = 0; log_text[0] = '\0';
    check(mon_call_log_on(mon_session(), "ND-500", log_sink, NULL) == 0, "log on");
    mock_init_ctx(&ctx);
    mock_write_word(NULL, 0x100, 0777u); mock_write_word(NULL, 0x104, 65u);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    ctx.return_address = 0x1000;
    check(mon_dispatch(&ctx) == MON_ERROR, "ND-500 2B dev 777B fails");
    check(has("#1 ND-500 MON 2B "), "the call's number, machine and MON number");
    check(has("  in     2 arguments at 00000000400B 00000000404B\n"), "argument addresses");
    check(has("  read   00000000400B..00000000404B, 2 words: 00000000777B 00000000101B  \".......A\"\n"),
          "the two argument words read");
    check(has("  out    K=1\n"), "K set");
    check(has("  return error 123B\n"), "the error code");
    mon_call_log_off(mon_session());

    log_len = 0; log_text[0] = '\0';
    mock_init_ctx(&ctx);
    ctx.arg_count = 2; ctx.arg_addresses[0] = 0x100; ctx.arg_addresses[1] = 0x104; ctx.mon_number = 2;
    (void)mon_dispatch(&ctx);
    check(log_len == 0, "log off: nothing written");
}

int main(void)
{
    mon_init();
    test_nd100();
    test_nd500();
    return test_finish("call_log");
}
