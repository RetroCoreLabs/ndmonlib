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
    static char why[200];
    snprintf(why, sizeof why,
             "ESCAPE after N500M (60B) 15B set the ESC restart address %06o: SINTRAN restarts the "
             "program there, with registers that are not measured",
             (unsigned)at);
    mon_request_halt(ctx, why);
    return 1;
}
