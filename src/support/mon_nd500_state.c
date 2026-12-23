/*
 * mon_nd500_state.c - the ND-500 CPUs of one SINTRAN III system (mon_nd500_state.h).
 */
#include "mon_nd500_state.h"
#include "mon_session.h"

#include "mon.h"

#include <stdio.h>
#include <string.h>

MonNd500Cpu* mon_nd500_cpu(unsigned n) {
    if (n >= MON_ND500_CPUS) return NULL;
    return &mon_system()->nd500_cpu[n];
}

void mon_nd500_forget(void) {
    memset(mon_system()->nd500_cpu, 0, sizeof mon_system()->nd500_cpu);
}

int mon_nd500_escape_break_stop(MonContext *ctx)
{
    const uint16_t at = mon_system()->nd500_cpu[0].break_addr;
    if (at == 0u)
        return 0;
    const MonNd500Cpu *cpu = &mon_system()->nd500_cpu[0];
    /* Only the terminal whose program made the 15B: on lane 2 PLANC-100-C on another terminal got "USER BREAK AT
     * 2176B" while ND-500-MON-J held the address (MON lane high 2026-12-23, BUGS.md M190). */
    if (cpu->break_terminal != mon_session()->terminal_no)
        return 0;
    if (!cpu->have_regs60 || !ctx->escape_b_host)
    {
        static char why[200];
        snprintf(why, sizeof why,
                 "ESCAPE after N500M (60B) 15B set the ESC restart address %06o: %s", (unsigned)at,
                 cpu->have_regs60 ? "the host cannot set B for the restart"
                                  : "no 60B registers kept for the restart");
        mon_request_halt(ctx, why);
        return 1;
    }
    /* Lane B 2026-12-23 (WSL ~/laneB-keep/qmonjrec): 150344B stores SGBRK-1 as the record's P and 141571B steps it
     * to SGBRK; level 2 then loads the record (MOVEW 034765B into 051776B, LRB) and level 1 goes on there. */
    ctx->escape_to_handler = 1;
    ctx->escape_p = at;
    ctx->escape_a = cpu->regs60_a;
    ctx->escape_t = cpu->regs60_t;
    ctx->escape_x = cpu->regs60_x;
    ctx->escape_l = cpu->regs60_l;
    ctx->escape_set_d = 1;
    ctx->escape_d = cpu->regs60_d;
    ctx->escape_set_b = 1;
    ctx->escape_b = cpu->regs60_b;
    return 1;
}
