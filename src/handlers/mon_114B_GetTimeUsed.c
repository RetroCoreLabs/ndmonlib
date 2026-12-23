/*
 * MON 114B [TUSED/GetTimeUsed]
 *
 * Gets the time you have used the CPU since you logged in. In batch jobs,
 * you get the time since you entered the job.
 *
 * - The CPU time used is given in basic time units (1/50th of a second = 20ms).
 * - Can also be used from RT-programs.
 *
 * Parameters:
 *   [O] TimeUsed (LONGINT): CPU time used in basic time units. Output in W1 (I1).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_clock.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

/* Reset session time (can be called from mon_init or debugger).
 * The TUSED baseline now lives in mon_clock; kept as a thin alias so existing
 * callers continue to work. */
void mon_reset_session_time(void) {
    mon_clock_reset_session();
}

/* The ND-500 entry the registry calls: the generated fetch (no arguments), the work below, the
 * generated return (the time in W1). The ND-100 entry (back at P+1, the time as a double word,
 * high half in A, low half in D, T and X as they were: nd-lang probe MONPD) is mon_nd100_114B.
 * Both come from the calling: block of 114B_GetTimeUsed.yaml. */
MonResult mon_114B_GetTimeUsed(MonContext* ctx) {
    return mon_nd500_114B(ctx);
}

/* The work part, the same for both CPUs: the CPU time the user has used on the machine of the
 * calling program since the log-in, in basic time units, cut. Measured on SINTRAN III VSX/500 L
 * (lane 2): an ND-500 program that called 114B in a loop until it gave 7246B (3750) had used
 * 1 MINS 15 SECS of ND-500 CPU (TIME-USED after it, probe GTPC); an ND-100 program of the same user
 * then got 12B and 54B, its ND-100 time, not the ND-500 time (MONPD). The time is the instructions
 * the run library reported (mon_cpu_executed) over the machine's rate (mon_cpu_rate_set); until
 * 2026-12-03 it was the host's monotonic clock since the session start, which is not CPU time. A
 * host that gives no rate stops by name. */
MonResult mon_work_114B_GetTimeUsed(MonContext* ctx, MonArgs_114B* a) {
    uint64_t units;
    const MonCpuKind cpu = mon_program()->cpu;
    /* The calling program runs on this machine, so the host must have reported instructions for it by now
     * (mon_cpu_executed at each monitor call). None reported means the host does not count them; 0 would be an
     * answer nothing measured (COBOL-85-K01 on sintranx, BUGS M201). */
    if ((cpu == MON_CPU_ND100 || cpu == MON_CPU_ND500) && mon_session()->cpu_instructions[cpu] == 0u) {
        mon_request_halt(ctx, "GetTimeUsed (114B): the host has reported no instructions run on this "
                              "machine's CPU, so the CPU time is not known");
        return MON_ERROR;
    }
    if (mon_cpu_time_units(mon_session(), cpu, false, &units) != 0) {
        mon_request_halt(ctx, "GetTimeUsed (114B): the host gives no instructions-a-second of this "
                              "machine's CPU");
        return MON_ERROR;
    }
    a->TimeUsed = units > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)units;
    mon_log(MON_LOG_INFO, MON_ID_114B ": OUT: TimeUsed=%o", a->TimeUsed);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
