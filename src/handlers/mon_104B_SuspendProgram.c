/*
 * MON 104B (68 decimal): SuspendProgram (HOLD)
 *
 * Suspends the execution of your program for a given time. The execution then continues after
 * the time specified by the monitor call.
 *
 * Parameters:
 *   [I] TimeUnits (INTEGER): the number of units
 *   [I] UnitType (INTEGER): 1 basic time units (1/50 s), 2 seconds, 3 minutes, 4 hours
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN).
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (lane 2), nd-lang probe G104
 * (PLANC-500 G), with 113B GetCurrentTime before and after
 * (nd-lang docs/measurements/moncall-104b-2026-12-01.md):
 *   2, 2   normal return, the clock 2 seconds later (1 s 32 units -> 3 s 32 units)
 *   50, 1  normal return, 1 second later
 *   0, 2   normal return at once
 *   1, 0   the program stopped: "ERROR 12 AT 112504; ILLEGAL TIME PARAMETER" on the terminal and
 *          the ERS message 15B:14B "Illegal time parameter"; no error return to the program.
 * From an ND-100 program (nd-lang probe MONQV on lane 2, A the address of a list of two
 * addresses, D T X loaded 2 3 4): (1,1), (62B,1), (0,2) and (1,2) came back at P+1 with A D T X
 * as loaded after 1, 62B, 0 and 62B basic time units; (1,0) did not come back within 150 seconds.
 * Not measured: a negative count, unit types above 4. Those, and unit 0 (how SINTRAN III ends
 * or keeps the program is not modelled), stop the program by name.
 * LINKAGE-LOAD-H02 calls 2, 2 after 50B gave 105B for its DESCRIPTION-FILE:DESC.
 */

#include "mon.h"
#include "mon_clock.h"
#include "mon_wait.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (CALLG SuspendProgram, 2, TimeUnits,
 * UnitType). The ND-100 entry (A the list; back at P+1 with the registers as loaded) is
 * mon_nd100_104B. Both run the work part below. */
MonResult mon_104B_SuspendProgram(MonContext* ctx) {
    return mon_nd500_104B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_104B_SuspendProgram(MonContext* ctx, MonArgs_104B* a) {
    int32_t count = (int32_t)a->TimeUnits;
    int32_t unit = (int32_t)a->UnitType;

    if (unit == 0) {
        mon_request_halt(ctx, "104B SuspendProgram: unit type 0; SINTRAN III stopped the program with "
                              "ERROR 12 ILLEGAL TIME PARAMETER from an ND-500 program (nd-lang probe G104) "
                              "and did not come back from an ND-100 program (MONQV), not modelled");
        return MON_ERROR;
    }
    const int64_t ms = mon_clock_hold_ms(count, unit);
    if (ms < 0) {
        mon_request_halt(ctx, "104B SuspendProgram: a negative count or a unit type above 4 is not measured");
        return MON_ERROR;
    }
    if (!ctx->waits_made) {
        mon_clock_hold(ms);
    } else {
        /* The wait is made on the program's thread: this one serves every program. Made again
         * after it; woken before the time is up, it waits for what is left. */
        const int64_t left = !ctx->wait_retry ? ms
                             : ctx->wait_result == MON_WAIT_TIMEOUT ? 0 : ctx->wait_left_ms;
        if (left > 0) {
            const MonCallWait w = {mon_wait_time, (void*)ctx->run_stop, 0, "104B SuspendProgram", left};
            mon_request_wait(ctx, &w);
            return MON_SUCCESS;
        }
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
