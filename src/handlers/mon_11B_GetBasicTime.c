/*
 * MON 11B [TIME/GetBasicTime]
 *
 * Gets the current internal time. The internal time is specified in basic time units.
 * There are 50 basic time units in a second.
 *
 * - The internal time is set to 0 each time SINTRAN III is started.
 *
 * Parameters:
 *   [O] BasicTime (LONGINT): output - current time in basic time units
 *
 * Implementation:
 *   Uses CPU instruction counter divided by 40000 to approximate basic time units.
 *   At ~2 MHz execution, 40000 instructions = 1/50th second = 1 basic time unit.
 *
 * Note: Result is returned in W1 register for ASSEMBLY-500 compatibility,
 * and also written to memory if an output parameter address is provided
 * (for high-level language compatibility).
 */

#include "mon.h"
#include "mon_clock.h"
#include "mon_log.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of
 * 11B_GetBasicTime.yaml: the time in W1, and in the argument when one is passed). The ND-100
 * entry is mon_nd100_11B: no parameters; back at P+1 with the time as a double word in A
 * (high half) and D (low half), T and X as they were - SINTRAN III VSX/500 L on nd100x, nd-lang
 * probe MONPA case 06 (A 000000, D 002124B about 22 s after the start). */
MonResult mon_11B_GetBasicTime(MonContext* ctx) {
    return mon_nd500_11B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_11B_GetBasicTime(MonContext* ctx, MonArgs_11B* a) {
    /* Get instruction count from CPU via callback and convert to basic time units */
    /* At ~2 MHz execution, 40000 instructions = 1/50th second = 1 basic time unit */
    /* SINTRAN III counts the internal time from its start, 50 units a second (probe
     * MC29: 101 units over a TimeOut of 2 seconds). It was the instruction count / 40000,
     * a time that ran with the CPU, not with the clock. */
    uint32_t time_value = mon_clock_system_basic_units();
    a->BasicTime = time_value;   /* the generated return puts it where each CPU takes it */

    mon_log(MON_LOG_DEBUG, MON_ID_11B ": IN: (none)");
    mon_log(MON_LOG_DEBUG, MON_ID_11B ": OUT: BasicTime=%u (%.2f sec)",
            time_value, (double)time_value / 50.0);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
