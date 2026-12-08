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
 *   back at the first byte typed, after 243B units, with A 1 (break restarted). The same with
 *   nothing typed: the whole time (765B units), A 0 (MONTO run again 2026-12-05, no input).
 * The time is waited for by the one wait of 104B (mon_clock_hold_call_until); after a 1B miss under
 * No Wait it also ends at the first byte waiting on the own terminal (MonSession.tmout_arm).
 * With the program's restart flag set when it starts (an XMSG message reached a port it armed with
 * XFWAK): back at once, RestartReason -1, D T X as loaded (nd-lang probe MONZF, BUGS.md M89).
 * Not built, and stopped by name: a call with No Wait on after a 1B miss that a byte read or an
 * earlier 267B has followed; such a call with bytes already waiting when it starts (BUGS.md M68);
 * unit type 0, a negative count and unit types above 4 (not measured).
 */

#include "mon.h"
#include "mon_clock.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_file_table.h"

/* A byte waiting on the own terminal ends the wait (MONTO run 2, case 5). */
static int typed_byte_waiting(void) {
    size_t in_buffer = 0, until_break = 0;
    return mon_console_count_input(&in_buffer, &until_break) && in_buffer > 0u;
}

/* The restart flag of the served session's background program (MonSystem.background_restart), or
 * NULL for an RT program or a session with none (as 104B SuspendProgram). */
static uint8_t* restart_flag(void) {
    const MonSession* s = mon_session();
    if (!s || s->rt_program || s->background_no < 1u || s->background_no > MON_BACKGROUND_MAX) return NULL;
    return &mon_system()->background_restart[s->background_no - 1u];
}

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

    /* ESCAPE while it waits, with a handler set by 300B: the program goes on at the handler and the
     * 267B does not come back (BUGS.md M84; nd-lang user-escape-nd100-2026-12-07.md, probe EUSLB).
     * Looked at on every entry, so in every slice of the wait. */
    if (mon_console_escape_to_handler(ctx)) return MON_SUCCESS;
    /* The LOCAL character with a 276B handler on: the same (nd-lang probe LOCFB on lane 2). */
    if (mon_console_local_to_handler(ctx)) return MON_SUCCESS;

    MonSession* s = mon_session();
    /* After the early end and a byte read (4): the whole time, A 0, a byte typed during it or waiting
     * at its start does not end it (nd-lang probe MONZB B and C on lane 2,
     * docs/measurements/moncall-267b-nd100-2026-12-05.md there, section MONZB). */
    const int armed = mon_is_input_no_wait(1u) && s->tmout_arm != 0u && s->tmout_arm != 4u;
    if (armed && s->tmout_arm != 1u) {
        mon_request_halt(ctx, "267B TimeOut: No Wait is on for the own terminal and a byte read or an earlier "
                              "267B has come after the 1B that found no byte, not the measured early end and "
                              "byte read; whether a typed byte still ends the call is not measured (BUGS.md M68)");
        return MON_ERROR;
    }
    if (armed && !ctx->wait_retry) {
        size_t in_buffer = 0, until_break = 0;
        if (!mon_console_count_input(&in_buffer, &until_break)) {
            mon_request_halt(ctx, "267B TimeOut after a 1B miss under No Wait: the console cannot show its "
                                  "bytes waiting, so a typed byte cannot end the call (BUGS.md M68)");
            return MON_ERROR;
        }
        if (in_buffer > 0u) {
            mon_request_halt(ctx, "267B TimeOut after a 1B miss under No Wait, with bytes already waiting "
                                  "when it starts: not measured (BUGS.md M68)");
            return MON_ERROR;
        }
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
    /* The program's restart flag (an XMSG message reached a port whose wake-up bit it set) when the call
     * starts: back at once at P+1, RestartReason -1 (A 177777B on the ND-100), D T X as loaded (nd-lang
     * probe MONZF 1 on lane 2: 0 basic time units of 5670B; the next 267B ran its whole time, MONZF 2;
     * docs/measurements/timeout-restart-flag-2026-12-08.md there). A message with no wake-up bit set
     * does not end it (MONZE 1 and 2). BUGS.md M89: a flag left by an earlier program stops by name, as
     * in 104B; a message to the woken port while the call already waits is not measured (open). */
    uint8_t* const flag = restart_flag();
    if (flag && !ctx->wait_retry) {
        if (*flag == 2u) {
            mon_request_halt(ctx, "267B TimeOut: the restart flag was left set by an earlier program "
                                  "(a message reached its woken port before it ended): not measured (BUGS.md M89)");
            return MON_ERROR;
        }
        if (*flag == 1u) {
            *flag = 0u;
            a->RestartReason = -1;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    const int held = mon_clock_hold_call_until(ctx, ms, "267B TimeOut", armed ? typed_byte_waiting : NULL);
    if (held == 1) return MON_SUCCESS;   /* waits, made again */
    /* ended at a typed byte: 3 (a byte read next gives 4); ran its time: 2, what a further 267B does
     * is not measured */
    if (armed) s->tmout_arm = (held == 2) ? 3u : 2u;
    /* 1 break restarted: ended at a typed byte (MONTO run 2, 5); 0 time elapsed: lane 2 MC27, MC29
     * (ND-500), MONTO 1 to 4 and 5 with No Wait and nothing typed (ND-100) */
    a->RestartReason = (held == 2) ? 1 : 0;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
