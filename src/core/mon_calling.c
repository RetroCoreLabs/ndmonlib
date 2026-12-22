/*
 * mon_calling.c - the hand-written part of the per-CPU call entries (mon_calling.h).
 */
#include "mon_calling.h"
#include "mon_call_log.h"
#include "mon_terminal_input.h"
#include "mon.h"
#include "mon_session.h"
#include "mon_dump.h"
#include <stdio.h>
#include <string.h>

/* A call number with no ND-100 calling form in its YAML: the call is stopped by name, never
 * guessed. The registers and the return are left as they were. */
MonResult mon_nd100_no_form(MonContext *ctx, MonNd100 *cpu)
{
    static char why[160];
    (void)cpu;
    /* The user sees only that the call is not built from an ND-100 program; which of the two
     * developer cases it is goes to the log. */
    if (ctx->mon_number < MON_ND100_CALLS && mon_nd100_form_waiting[ctx->mon_number]) {
        /* sintranx BUGS S44: 214B had a block and the old text said it had none */
        mon_log(MON_LOG_WARN, "MON %oB: its YAML has a calling.nd100 block, but the handler has no "
                "work part mon_work_%oB", (unsigned)ctx->mon_number, (unsigned)ctx->mon_number);
    } else {
        mon_log(MON_LOG_WARN, "MON %oB: no calling.nd100 block in its YAML", (unsigned)ctx->mon_number);
    }
    snprintf(why, sizeof why, "MON %oB from an ND-100 program is not built", (unsigned)ctx->mon_number);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}

/* The host program's own calls (mon_calling.h): written before programs run, then only read. */
static MonNd100Entry host_calls[MON_ND100_CALLS];

int mon_nd100_set_host_call(uint32_t mon_number, MonNd100Entry entry)
{
    if (mon_number >= MON_ND100_CALLS || mon_nd100_calls[mon_number]) return -1;
    host_calls[mon_number] = entry;
    return 0;
}

void mon_nd100_clear_host_calls(void)
{
    memset(host_calls, 0, sizeof host_calls);
}

MonResult mon_nd100_dispatch_call(MonContext *ctx, MonNd100 *cpu)
{
    MonSession *before = mon_session_serve(ctx->session);
    /* The bytes typed since the last call come in through the terminal driver now
     * (mon_terminal_input.h, BUGS.md M36). */
    mon_tin_arrive();
    mon_program_note_nd100_call((uint16_t)ctx->return_address, cpu->a, cpu->d, cpu->t, cpu->x,
                                cpu->l, cpu->b);
    ctx->caller_nd100 = 1;
    MonCallLogRecord log;
    mon_call_log_begin(&log, ctx, cpu);
    const uint16_t before_regs[6] = { cpu->t, cpu->a, cpu->d, cpu->x, cpu->l, cpu->b };
    const uint32_t kept = mon_call_ring_begin(ctx, before_regs);
    MonResult r;
    cpu->out_unseen = 0;
    if (mon_session_call_refused(ctx)) {
        r = MON_ERROR;
    } else if (ctx->mon_number >= MON_ND100_CALLS) {
        r = mon_nd100_no_form(ctx, cpu);
    } else {
        MonNd100Entry e = mon_nd100_calls[ctx->mon_number];
        if (!e) e = host_calls[ctx->mon_number];
        r = e ? e(ctx, cpu) : mon_nd100_no_form(ctx, cpu);
    }
    if (cpu->out_unseen && !ctx->halt_requested)
    {
        /* An output word the host's alternative page table does not show: SINTRAN III writes it behind page
         * table 2 (after MON 33B), and the host gives no writer for that (MonNd100.write_list_word; BUGS.md M183,
         * nd-lang plan Question 40). The own word was put back. */
        char why[200];
        snprintf(why, sizeof why,
                 "MON %oB from an ND-100 program: an output word at %06oB goes behind page table 2 "
                 "(after MON 33B), "
                 "and this host gives no writer for page table 2",
                 (unsigned)ctx->mon_number, (unsigned)cpu->out_unseen_addr);
        mon_request_halt(ctx, why);
        r = MON_ERROR;
    }
    const uint16_t after_regs[6] = { cpu->t, cpu->a, cpu->d, cpu->x, cpu->l, cpu->b };
    mon_call_ring_end(kept, ctx, (int)r, after_regs);
    mon_call_log_end(&log, r);
    /* Question 30: a call that asked for a wait leaves the session marked as inside a monitor call
     * that waits, until its next call is taken (MonSession.mon_call_waits). */
    {
        MonSession *served = mon_session();
        if (served != NULL)
        {
            served->mon_call_waits = (r == MON_SUCCESS && ctx->wait_requested != 0);
            served->mon_call_waits_number = served->mon_call_waits ? ctx->mon_number : 0u;
        }
    }
    (void)mon_session_serve(before);
    return r;
}

void mon_area_put(const MonArea *area, const uint8_t *src, uint32_t n)
{
    if (area->c) {
        for (uint32_t k = 0; k < n; k += 2u) {
            const uint16_t lo = (k + 1u < n) ? src[k + 1u] : 0u;
            mon_nd100_put_word(area->c, (uint16_t)(area->addr + k / 2u),
                               (uint16_t)((src[k] << 8) | lo));
        }
    } else if (area->ctx) {
        for (uint32_t k = 0; k < n; k++) area->ctx->write_byte(area->ctx->cpu, area->addr + k, src[k]);
    }
}

void mon_area_get(const MonArea *area, uint8_t *dst, uint32_t n)
{
    if (area->c) {
        for (uint32_t k = 0; k < n; k += 2u) {
            /* Through the list hook: after MON 33B SINTRAN reads an area through page table 2 (nd-lang probe M2SGX
             * case 2, lane 2, 2026-12-22: 10B wrote the words behind page table 2, not the program's own). Measured for
             * an area at a register address (10B); an area whose address is in a parameter list is read here too,
             * that one not measured (ndmonlib docs/BUGS.md M183). */
            const uint16_t w = mon_nd100_list_word(area->c, (uint16_t)(area->addr + k / 2u));
            dst[k] = (uint8_t)(w >> 8);
            if (k + 1u < n) dst[k + 1u] = (uint8_t)w;
        }
    } else if (area->ctx) {
        for (uint32_t k = 0; k < n; k++) dst[k] = area->ctx->read_byte(area->ctx->cpu, area->addr + k);
    }
}
