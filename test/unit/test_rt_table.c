/*
 * test_rt_table.c - SINTRAN III's RT description table as the L07 carve has it (mon_rt_table.h):
 * 348 places of 26B words from RTSTA 012071B, the generated programs named from the carved RT file.
 * NDInsight tools/sintran-segment-carver/versions/L-VSX-500/segments/044-S3IDPIT.bin and
 * 010-S3RTFIL.bin; nd-lang docs/sintran-guide-vs-sintranx-2026-12-19.md section 2a.
 */
#include <stdio.h>
#include <string.h>

#include "mon_rt_table.h"

static int s_failed;
static int s_checks;

static void check(int ok, const char *what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

static const MonRtTablePlace *named(const char *name)
{
    return mon_rt_table_find(name);
}

int main(void)
{
    size_t names = 0u;
    for (size_t n = 0; n < MON_RT_TABLE_PLACES; n++)
        if (mon_rt_table[n].name != NULL) names++;
    check(MON_RT_TABLE_PLACES == 348u, "348 places from 012071B to 031041B (cells 004020B and 004323B)");
    check(names == 198u, "198 places named: 106 by the carved RT file before the RT LOADER's part, 92 by SYMBOL-2-LIST (BAK35-BK121, BCH06-BCH10)");

    check(mon_rt_table_address(0) == 012071u && mon_rt_table_address(347) == 031013u, "place n at 012071B + 26B n");
    check(mon_rt_table_number(012071u) == 0 && mon_rt_table_number(023337u) == 0331 &&
              mon_rt_table_number(014411u) == 070 && mon_rt_table_number(030505u) == 0522,
          "numbers: DUMMY 0, BAK01 331B (XFM2P on lane 2), XROUT 70B, BCH01 522B");
    check(mon_rt_table_number(012072u) == -1 && mon_rt_table_number(031041u) == -1 && mon_rt_table_number(012070u) == -1,
          "an address that is not the start of a place has no number");

    const MonRtTablePlace *d = named("DUMMY");
    check(d && d == &mon_rt_table[0] && d->w[1] == 2u && d->w[3] == 0u && d->w[010] == 040441u,
          "DUMMY: status 2, priority 0, start 040441B (lane 2: START ADDRESS 40441B)");
    const MonRtTablePlace *s = named("STSIN");
    check(s && s->w[010] == 006101u && s->w[011] == 027u && s->w[012] == 5u,
          "STSIN: start 006101B, segments 27B and 5B (lane 2 LIST-RT-DESCRIPTION STSIN)");
    const MonRtTablePlace *r = named("RTSLI");
    check(r && r->w[2] == 0200u && r->w[3] == 0200u && r->w[010] == 042107u,
          "RTSLI: priority 200B, start STSLI 042107B (NDInsight re/RTSLI/README.md)");
    const MonRtTablePlace *b = named("BAK01");
    check(b && b->w[1] == 7u && b->w[2] == 0100u && b->w[010] == 042105u, "BAK01: status 7, priority 100B, start 042105B");
    check(named("TIMRT") && named("XROUT") && named("RTERR") && named("BCH05") && named("UDR06"),
          "the other generated programs are named");
    check(named("BAK35") && named("BAK35")->w[010] == 042105u && named("BCH10") && named("BAK81") &&
              mon_rt_table_number(026677u) == (int)(named("BAK81") - mon_rt_table),
          "the background programs past BAK34 are named from SYMBOL-2-LIST (BAK81, not GETOL of SYMBOL-1-LIST)");
    check(named("XFTRAD") == NULL && named("FSART") == NULL,
          "the RT LOADER's programs of the carved pack are not part of the generated table");
    check(named("DUMMY'") == NULL && named("dummy") == NULL && named("") == NULL, "names match whole and in capitals");

    const MonRtTablePlace *x = named("XROUT");
    check(x && x->w[011] == 077u && x->w[012] == 076u, "XROUT: segments 77B and 76B (lane 2 LIST-RT-PROGRAMS)");
    check(mon_rt_table[mon_rt_table_number(014773u)].name == NULL && mon_rt_table[mon_rt_table_number(014773u)].w[1] == 0u,
          "014773B, XFTRAD's place on the carved pack, is free");

    printf("rt_table: %d of %d checks passed\n", s_checks - s_failed, s_checks);
    return s_failed ? 1 : 0;
}
