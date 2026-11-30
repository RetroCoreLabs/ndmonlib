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
 * Not measured: a negative count, unit types above 4, the ND-100 form. Those, and unit 0 (how
 * SINTRAN III ends the program is not modelled), stop the program by name.
 * LINKAGE-LOAD-H02 calls 2, 2 after 50B gave 105B for its DESCRIPTION-FILE:DESC.
 */

#include "mon.h"
#include "mon_clock.h"

MonResult mon_104B_SuspendProgram(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "TimeUnits");
    MON_LOG_IN_WORD(ctx, 1, "UnitType");

    int32_t count = (int32_t)mon_read_param_word(ctx, 0);
    int32_t unit = (int32_t)mon_read_param_word(ctx, 1);

    if (unit == 0) {
        mon_request_halt(ctx, "104B SuspendProgram: unit type 0; SINTRAN III stopped the program with "
                              "ERROR 12 ILLEGAL TIME PARAMETER (nd-lang probe G104), not modelled");
        return MON_ERROR;
    }
    if (mon_clock_hold(count, unit) != 0) {
        mon_request_halt(ctx, "104B SuspendProgram: a negative count or a unit type above 4 is not measured");
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
