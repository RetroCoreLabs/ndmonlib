/*
 * MON 267B (183 decimal): TimeOut (TMOUT)
 *
 * Suspends the execution of your program for a given time. The execution then continues after the
 * monitor call. The restart cause is indicated. (ND-860228.2 EN, page 541.)
 *
 * Parameters:
 *   [I] NoTimeUnits (INTEGER): the number of units
 *   [I] UnitType (INTEGER): 1 basic time units (1/50 s), 2 seconds, 3 minutes, 4 hours
 *   [O] RestartReason (INTEGER): 0 time elapsed, 1 break restarted, -1 scheduled for repeated
 *       execution
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (lane 2):
 *   ND-500 (nd-lang probes MC27, MC29, PLANC-500): (10,1), (1,2), (2,2) no error return,
 *   RestartReason 0; (2,2) took 101 units of 11B.
 *   ND-100 (nd-lang probe MONTO, A the address of a list of two addresses, D T X loaded 2 3 4,
 *   11B before and after): (1,1), (62B,1), (0,2), (1,2) back at P+1 with A 0 and D T X as loaded,
 *   after 1, 62B, 1 and 62B basic time units. With 307B TerminalNoWait on for the input of
 *   device 1 and nothing read: (764B,1) ran its whole time (765B units) although a line was typed
 *   3 s into it, A 0. After 307B on and one 1B of device 1 (no byte there), the same call came
 *   back at the first byte typed, after 243B units, with A 1 (break restarted).
 * The time is waited for by the one wait of mon_clock_hold_call, as 104B. Not built, and stopped
 * by name: a call made while No Wait is on for the input of the own terminal (the early end on a
 * typed byte, measured above, needs a wait that ends on typed input as well as on time; BUGS.md
 * M68), unit type 0, a negative count and unit types above 4 (not measured).
 */

#include "mon.h"
#include "mon_clock.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (CALLG TimeOut, 3, NoTimeUnits,
 * UnitType, RestartReason). The ND-100 entry (A the list; back at P+1, RestartReason in A) is
 * mon_nd100_267B. Both run the work part below. */
MonResult mon_267B_TimeOut(MonContext* ctx) {
    return mon_nd500_267B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_267B_TimeOut(MonContext* ctx, MonArgs_267B* a) {
    const int32_t count = (int32_t)a->NoTimeUnits;
    const int32_t unit = (int32_t)a->UnitType;

    if (mon_is_input_no_wait(1u)) {
        mon_request_halt(ctx, "267B TimeOut: No Wait is on for the input of the own terminal; SINTRAN III "
                              "then ends the call at a typed byte with RestartReason 1 (nd-lang probe MONTO), "
                              "and a wait that ends on typed input as well as on time is not built (BUGS.md M68)");
        return MON_ERROR;
    }
    if (unit == 0) {
        mon_request_halt(ctx, "267B TimeOut: unit type 0 is not measured");
        return MON_ERROR;
    }
    const int64_t ms = mon_clock_hold_ms(count, unit);
    if (ms < 0) {
        mon_request_halt(ctx, "267B TimeOut: a negative count or a unit type above 4 is not measured");
        return MON_ERROR;
    }
    if (mon_clock_hold_call(ctx, ms, "267B TimeOut")) return MON_SUCCESS;   /* waits, made again */
    a->RestartReason = 0;   /* time elapsed: lane 2 MC27, MC29 (ND-500), MONTO 1 to 4 (ND-100) */
    mon_set_success(ctx);
    return MON_SUCCESS;
}
