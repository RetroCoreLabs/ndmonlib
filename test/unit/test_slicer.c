/*
 * test_slicer.c - RTSLI, the ND-100 time slicer (mon_slicer.h), against the carved tables and run
 * (NDInsight .../re/RTSLI/README.md) and lane 2 (nd-lang docs/measurements/rtsli-time-slicer-2026-12-09.md).
 */
#define _XOPEN_SOURCE 700 /* nftw, mkdtemp */
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mon.h"
#include "mon_config.h"
#include "mon_password.h"
#include "mon_session.h"
#include "mon_slicer.h"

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

/* The host: the program of the console session is READY and on the CPU when s_busy, else waits. */
static int s_busy;
static void host(void *ctx, MonSession *s, MonSlicerNow *out)
{
    (void)ctx;
    (void)s;
    out->state = s_busy ? MON_SLICER_READY : MON_SLICER_IO_WAIT;
    out->on_cpu = s_busy != 0;
    out->p_known = s_busy != 0;
    out->p = 01234u;
    out->act1s = 3u;
    out->act2s = 01072u;
}

static MonRtDescription *bak01(void)
{
    return &mon_system()->background_rt[0];
}

/* Runs `ticks` basic time units, and gives the priorities seen at each RTSLI run (every 25th) */
static size_t walk(unsigned ticks, unsigned *seen, size_t max)
{
    size_t n = 0;
    for (unsigned i = 0; i < ticks; i++) {
        mon_slicer_tick();
        if (mon_slicer_ticks() % 25u == 0u && n < max) seen[n++] = bak01()->slicer.prity;
    }
    return n;
}

static void generated_and_log_in(void)
{
    MonRtDescription *rt = bak01();
    check(rt->slicer.prity == 0100u && rt->slicer.state == MON_SLICER_PASSIVE, "BAK01 as generated: 100B, PASSIVE");
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "log-in");
    check(rt->slicer.in_list, "log-in puts BAK01 in the list");
    check((rt->slicer.status & (MON_SLICER_SLICED | MON_SLICER_ESCF)) == (MON_SLICER_SLICED | MON_SLICER_ESCF),
          "log-in sets status bits 2 and 3");
    check(rt->slicer.prity == 0100u && rt->slicer.cputi == 0u, "log-in starts it: priority 100B, CPUTI 0");
}

/* Waiting for input it is not in the execution queue: the run passes it over, the escape bit waits. */
static void waiting_keeps_priority(void)
{
    unsigned seen[4];
    s_busy = 0;
    const size_t n = walk(100u, seen, 4u);
    check(n == 4u && seen[0] == 0100u && seen[3] == 0100u, "waiting: the priority stays");
    check((bak01()->slicer.status & MON_SLICER_ESCF) != 0u, "waiting: the escape bit stays set");
}

/* A CPU-bound program: escape priority 60B at the first run, then down class 0's chain to 24B (element 5), and
 * stays there; lane 2 printed 44B, 30B, 30B, 24B and then 24B for 20 s (measurement section 6). */
static void cpu_bound_walks_down(void)
{
    unsigned seen[64];
    s_busy = 1;
    const size_t n = walk(25u * 64u, seen, 64u);
    check(n == 64u, "64 runs");
    check(seen[0] == 060u, "first run after the log-in: escape priority 60B");
    int had[5] = {0};
    for (size_t i = 0; i < n; i++) {
        if (seen[i] == 055u) had[0] = 1;
        if (seen[i] == 044u) had[1] = 1;
        if (seen[i] == 040u) had[2] = 1;
        if (seen[i] == 030u) had[3] = 1;
    }
    check(had[0] && had[1] && had[2] && had[3], "55B, 44B, 40B, 30B on the way down");
    check(seen[n - 1] == 024u || seen[n - 1] == 020u, "at the end: element 5 (24B) or 6 (20B)");
    check((bak01()->slicer.tslst & 077u) == 5u || (bak01()->slicer.tslst & 077u) == 6u, "element 5 or 6");
    check(bak01()->slicer.cputi == 25u * 64u, "CPUTI counted every tick on the CPU");
}

/* Break: only at or under the break limit 40B (lane 2: after 40B a RETURN gave 55B, after 44B it did not). */
static void break_priority(void)
{
    MonRtDescription *rt = bak01();
    rt->slicer.prity = 024u;
    mon_slicer_break(rt);
    mon_slicer_run();
    check(rt->slicer.prity == 055u, "break at 24B: 55B (element 1)");
    /* at 44B the break bit is cleared and the chain goes on */
    rt->slicer.tslst = 2u;
    rt->slicer.prity = 044u;
    rt->slicer.tslco = -100;
    mon_slicer_break(rt);
    mon_slicer_run();
    check(rt->slicer.prity == 044u, "break at 44B: no break priority");
    check((rt->slicer.status & MON_SLICER_BRKF) == 0u, "the break bit is cleared");
}

/* A typed byte gives the break bit only while a program waits for input (TSTBA 005200B, ISTAT). */
static void break_only_when_waiting(void)
{
    MonSession *s = mon_session();
    MonRtDescription *rt = bak01();
    rt->slicer.status &= (uint16_t)~MON_SLICER_BRKF;
    s->tin_reader_waits = false;
    mon_slicer_line_typed(s);   /* the @ prompt: the command processor waited, so the bit is set */
    check((rt->slicer.status & MON_SLICER_BRKF) != 0u, "a line at the @ prompt: break bit");
    rt->slicer.status &= (uint16_t)~MON_SLICER_BRKF;
}

static void escape_and_log_out(void)
{
    MonRtDescription *rt = bak01();
    s_busy = 1;
    mon_slicer_escape(rt);
    mon_slicer_run();
    check(rt->slicer.prity == 060u, "escape: 60B");
    mon_slicer_run();
    rt->slicer.prity = 055u;
    check(mon_session_set_user(NULL, NULL) == MON_PASSWORD_OK, "log-out");
    mon_slicer_refresh(rt);
    check(rt->slicer.state == MON_SLICER_PASSIVE && rt->slicer.prity == 055u, "log-out: PASSIVE, the priority stays");
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "log-in again");
    mon_slicer_run();
    check(rt->slicer.prity == 060u, "the next log-in: 60B at the first run (lane 2: 48)");
}

/* A host that logs in before the session has its terminal (sintranx): the slicer's log-in step when the terminal
 * and its background program are given. */
static MonSession s_second;
static void log_in_before_terminal(void)
{
    mon_session_init(&s_second);
    check(mon_session_set_user(&s_second, "SYSTEM") == MON_PASSWORD_OK, "second session logged in");
    check(mon_session_add(&s_second, 0) != 0u, "second session gets a terminal");
    const MonRtDescription *rt = mon_session_rt(&s_second);
    check(rt != NULL && rt->slicer.in_list && (rt->slicer.status & MON_SLICER_ESCF) != 0u,
          "its background program is in the slicer's list, escape wanted");
    mon_session_remove(&s_second);
}

/* nftw: remove one entry of the test's folder, the deepest first */
static int rm_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(path);
}

int main(void)
{
    char root[64], path[128];
    (void)snprintf(root, sizeof root, "/tmp/ndmon_slicer_XXXXXX");
    if (mkdtemp(root) == NULL) return 2;
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "w");
    if (f == NULL) return 2;
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0}]}", f);
    (void)fclose(f);
    mon_config_set_sintran_root(root);
    mon_init();
    mon_slicer_set_host(host, NULL);
    generated_and_log_in();
    waiting_keeps_priority();
    cpu_bound_walks_down();
    break_priority();
    break_only_when_waiting();
    escape_and_log_out();
    log_in_before_terminal();
    printf("slicer: %d checks, %d failed\n", s_checks, s_failed);
    /* the whole folder: the log-ins make SCRATCH/SCRATCHnn.DATA (the terminal scratch file) */
    (void)nftw(root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    return s_failed ? 1 : 0;
}
