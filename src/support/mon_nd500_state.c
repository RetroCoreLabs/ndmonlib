/*
 * mon_nd500_state.c - the ND-500 CPUs of one SINTRAN III system (mon_nd500_state.h).
 */
#include "mon_nd500_state.h"
#include "mon_session.h"

#include <string.h>

MonNd500Cpu* mon_nd500_cpu(unsigned n) {
    if (n >= MON_ND500_CPUS) return NULL;
    return &mon_system()->nd500_cpu[n];
}

void mon_nd500_forget(void) {
    memset(mon_system()->nd500_cpu, 0, sizeof mon_system()->nd500_cpu);
}
