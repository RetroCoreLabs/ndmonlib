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
 * Probe MONQW on lane 2 (2026-12-11, each case first in its own program, nd-lang
 * docs/measurements/moncall-104b-units-nd100-2026-12-11.md): (177777B,1) and (100000B,2), a
 * negative count, came back at once at P+1 with A D T X as loaded; (1,0), (1,5) and (1,177777B)
 * ended the program with CR LF "  ERROR 12 AT     30; ILLEGAL TIME PARAMETER" CR LF, CR LF, CR LF
 * before the "@" (30B the address after the MON), and the error device got the report
 * "ERROR * 15B:14B ... BAK01.30B", "SINTRAN III Runtime System", "Illegal time parameter" (not
 * written here, as for 65B). MONQV's (1,0) "did not come back within 150 s" was not seen again.
 * Probes MQXA, MQXB, MQXD on lane 2 (2026-12-14, docs/measurements/moncall-104b-67b-monb1-2026-12-14.md
 * in nd-lang): a count of 0 with unit 0, 5 or 177777B came back at once at P+1, A D T X as loaded.
 * Not measured, so stopped by name: from an ND-500 program a negative count and unit types above 4
 * (unit 0 there gave ERROR 12 AT 112504, bytes not kept); from an ND-100 program a negative count with a
 * bad unit (MQXC, MQXE: no answer seen, BUGS.md M142).
 * LINKAGE-LOAD-H02 calls 2, 2 after 50B gave 105B for its DESCRIPTION-FILE:DESC.
 */

#include "mon.h"
#include "mon_clock.h"
#include "mon_file_table.h"       /* mon_end_program */
#include "ndmon/mon_illegal_call.h" /* mon_nd100_illegal_time_parameter */
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"
#include "mon_wait.h"
#include "mon_rt.h"

/* The ND-500 entry the registry calls: the generated one (CALLG SuspendProgram, 2, TimeUnits,
 * UnitType). The ND-100 entry (A the list; back at P+1 with the registers as loaded) is
 * mon_nd100_104B. Both run the work part below. */
MonResult mon_104B_SuspendProgram(MonContext* ctx) {
    return mon_nd500_104B(ctx);
}

/* The work part, the same for both CPUs. */
/* The restart flag of the served session's background program (MonSystem.background_restart), or
 * NULL for an RT program or a session with none. */
static uint8_t* restart_flag(void) {
    const MonSession* s = mon_session();
    if (!s || s->rt_program || s->background_no < 1u || s->background_no > MON_BACKGROUND_MAX) return NULL;
    return &mon_system()->background_restart[s->background_no - 1u];
}

MonResult mon_work_104B_SuspendProgram(MonContext* ctx, MonArgs_104B* a) {
    int32_t count = (int32_t)a->TimeUnits;
    int32_t unit = (int32_t)a->UnitType;

    if (ctx->caller_nd100) {
        /* ND-100 words: the count is signed (MONQW: 177777B and 100000B are negative) */
        count = (int16_t)(uint16_t)a->TimeUnits;
        unit = (int32_t)(uint16_t)a->UnitType;
        if (count > 0 && (unit < 1 || unit > 4)) {
            /* MONQW (1,0), (1,5), (1,177777B): the run-time error, the program ended (mon_illegal_call.c;
             * the next program's 321B function 7 gets "12", 2 and the address, round19-lane2-2026-12-13.md) */
            mon_nd100_illegal_time_parameter(ctx, (unsigned)(uint16_t)ctx->return_address,
                                             "104B SuspendProgram: ERROR 12 ILLEGAL TIME PARAMETER");
            return MON_SUCCESS;
        }
        if (count < 0 && unit >= 1 && unit <= 4) {
            mon_set_success(ctx);   /* MONQW (177777B,1), (100000B,2): back at once, P+1 */
            return MON_SUCCESS;
        }
        if (count == 0 && (unit < 1 || unit > 4)) {
            /* Probes MQXA, MQXB, MQXD on lane 2 (0,0), (0,5), (0,177777B): back at once at P+1, A D T X as
             * loaded, 0 basic time units gone (nd-lang docs/measurements/moncall-104b-67b-monb1-2026-12-14.md) */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (count < 0 && (unit < 1 || unit > 4)) {
            /* Probes MQXC (177777B,0) and MQXE (177777B,5) on lane 2: no @ within 40 s or 90 s, and after the
             * ESCAPE the console showed only "@", not even the program's own first line; what happened
             * is not known (BUGS.md M142). */
            mon_request_halt(ctx, "104B SuspendProgram from an ND-100 program: a negative count with "
                                  "unit type 0 or above 4 is not measured");
            return MON_ERROR;
        }
    }
    if (unit == 0) {
        mon_request_halt(ctx, "104B SuspendProgram: unit type 0; SINTRAN III stopped the program with "
                              "ERROR 12 ILLEGAL TIME PARAMETER from an ND-500 program "
                              "and did not come back from an ND-100 program, not built");
        return MON_ERROR;
    }
    if (mon_is_input_no_wait(1u) && mon_session()->tmout_arm == 1u) {
        /* A 267B ends at a typed byte in this state (nd-lang probe MONTO 5); whether 104B does is not
         * measured (BUGS.md M68). */
        mon_request_halt(ctx, "104B SuspendProgram after a 1B miss under No Wait: whether a typed byte ends "
                              "it, as it ends 267B, is not measured"); /* BUGS.md M68 */
        return MON_ERROR;
    }
    const int64_t ms = mon_clock_hold_ms(count, unit);
    if (ms < 0) {
        mon_request_halt(ctx, "104B SuspendProgram: a negative count or a unit type above 4 is not measured");
        return MON_ERROR;
    }
    MonRtProgram* const rtp = mon_session() ? mon_session()->rt_program : NULL;
    if (rtp && ctx->wait_retry && rtp->hold_cut) {
        /* RT of this program while it waited (nd-lang probe RTWT, rt-of-waiting-rt-lane2-2026-12-19.md): the wait ends
         * at once, back at P+1 (E written at once after the 104B) */
        rtp->hold = 0;
        rtp->hold_cut = 0;
        mon_timeq_hold_end(mon_session());   /* out of the time queue */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    uint8_t* const flag = restart_flag();
    if (flag && !ctx->wait_retry) {
        if (*flag == 2u) {
            mon_request_halt(ctx, "104B SuspendProgram: the restart flag was left set by an earlier program "
                                  "(a message reached its woken port before it ended): not measured");
            return MON_ERROR;
        }
        if (*flag == 1u) {
            /* The program's restart flag (an XMSG message reached a port whose wake-up bit it set):
             * back at once, P+1, the registers as loaded (nd-lang probes MONYL H, U, \ and MONYP H, b
             * on lane 2: 0 basic time units of 250; docs/measurements/xmsg-background-wake-2026-12-06.md
             * there). The manual (ND-860228.2, 104B): "The execution continues immediately if the
             * program has the restart flag set." */
            *flag = 0u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    /* A message to the woken port while the program waited (a letter by name, or an XMTNO answer, to a port it
     * armed with XFRCV+XFWAK): the HOLD ends at once, back at P+1, the flag taken. Lane 2: probes XWTB with XWTS and
     * XWTM with XWRP (nd-lang docs/measurements/bg-hold-letter-lane2-2026-12-19.md, bg-hold-answer-lane2-2026-12-19.md). */
    if (flag && ctx->wait_retry && *flag != 0u) {
        *flag = 0u;
        mon_session()->hold_wait.restart = NULL;
        mon_timeq_hold_end(mon_session());   /* out of the time queue */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* A byte typed during the wait wakes the program (mon_clock_hold_call_typed): the bytes go through
     * the terminal driver as they come in, and an ESCAPE among them ends the program at once with
     * USER BREAK AT the address after this MON. Lane 2: probe TAH (its MON 104 is at 5B, the word after it 6B), WHO-IS-ON
     * RETURN and then ESCAPE typed during the wait gave "USER BREAK AT 6B" and the @ at once, and
     * WHO-IS-ON was never echoed or run (nd-lang docs/measurements/type-ahead-2026-12-09.md section 2
     * case f; mon_console_poll_user_break throws the bytes before the ESCAPE away). A byte that is not
     * an ESCAPE: the wait goes on for what is left. The same on lane 2 for COS-XFTRA-E02 (MON at 057162B, USER
     * BREAK AT 57163B in three runs; silent-rows lane, nd-lang docs/measurements/silent-rows-2026-12-23.md) and
     * FTP-SERVER-C07 (100065B). The address printed is the host's: today it prints the MON's own address here,
     * because the call is made again after the wait (BUGS M194). */
    if (ctx->wait_retry && ctx->wait_result == MON_WAIT_WOKEN && mon_console_poll_user_break()) {
        mon_timeq_hold_end(mon_session());   /* out of the time queue */
        if (mon_get_user_escape_enabled(1)) {
            mon_request_halt(ctx, "104B SuspendProgram: ESCAPE during the wait with a user escape handler "
                                  "(300B) on: not measured");
            return MON_ERROR;
        }
        mon_end_program_user_break(ctx);   /* the program's files closed (lane 2, probe MPEH) */
        return MON_ERROR;
    }
    /* An RT program (no terminal of its own) waits so that RT of it can end the wait (RTWT); a terminal's program waits
     * so that a typed byte can. */
    if (rtp ? mon_clock_hold_call_cut(ctx, ms, &rtp->hold_cut, "104B SuspendProgram")
            : mon_clock_hold_call_typed_or_restart(ctx, ms, "104B SuspendProgram", flag)) {   /* waits, made again */
        if (rtp) rtp->hold = 1;
        return MON_SUCCESS;
    }
    if (rtp) rtp->hold = 0;
    if (mon_session()) mon_session()->hold_wait.restart = NULL;
    mon_timeq_hold_end(mon_session());   /* the restart flag can end it before its tick */
    if (flag && *flag != 0u) {
        /* the flag set during the wait (seen at the end of a slice, or of the time): as above, the HOLD ends, P+1 */
        *flag = 0u;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
