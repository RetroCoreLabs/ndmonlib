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

/* The work part, the same for both CPUs. Elapsed time in basic time units. In deterministic
 * (pinned-clock) mode this is 0 so the run is bit-reproducible; otherwise it is the host
 * CLOCK_MONOTONIC time since the session start, not the CPU time SINTRAN counts (YAML
 * emulation.unverified). */
MonResult mon_work_114B_GetTimeUsed(MonContext* ctx, MonArgs_114B* a) {
    a->TimeUsed = mon_clock_tused_basic_units();
    mon_log(MON_LOG_INFO, MON_ID_114B ": OUT: TimeUsed=%o (%.2f seconds)",
            a->TimeUsed, (double)a->TimeUsed / 50.0);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
