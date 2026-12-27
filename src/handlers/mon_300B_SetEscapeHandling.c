/*
 * MON 300B (192 decimal): SetEscapeHandling (EUSEL)
 *
 * Enables user-defined escape handling. When the ESCAPE key is pressed,
 * execution continues at the specified address in the program.
 *
 * Parameters (ND-860228-2 SINTRAN III Monitor Calls, p.442):
 *   [I] EscapeHandler (INTEGER): contents of the start of the escape-handler
 *                                routine. The MAC example is "LDA PROG %Address
 *                                of user escape handler routine", so the value
 *                                passed is the handler's address.
 *   Standard error code, appendix A.
 *
 * Manual facts worth keeping, because they are not obvious from the number:
 *   - The manual's ND-100/ND-500 overview table (p.047) marks 300B for BOTH,
 *     but the body page is the specific statement and it says ASSEMBLY-500
 *     "Not available", gives a MAC example, and its footer reads
 *     "ND-100 | All users | Background programs". EUSEL/DUSEL are the ND-100
 *     form of this facility.
 *   - The ND-500 form is MON 405B USTBRK, whose own body page (p.500/501)
 *     carries a CALLG example and the footer "ND-500 | All users | All
 *     programs", and says MAC is "Not available". It takes the on/off flag and
 *     the address as two parameters, i.e. 405B is 300B and 301B combined.
 *   - "The normal escape handling is reset when the program aborts", so this
 *     state is per-run, not persistent.
 *
 * All three calls drive ONE per-terminal handler state - see
 * mon_terminal_state (user_escape_*) and mon_405B_SwitchUserBreak.c.
 *
 * Built for the ND-100 (below): the call sets the handler, and an ESCAPE typed during 1B, 267B, 310B or while
 * the program computes goes on at it (mon_console_*_to_handler; BUGS.md M84).
 *
 * The ND-500 entry stops by name: no ND-500 300B was measured, and the manual's 300B page says ASSEMBLY-500
 * "Not available" (405B USTBRK is the ND-500 form). Until 2026-12-27 it set the handler and gave the normal
 * return, an answer nobody measured (BUGS.md M84).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_log.h"
#include "mon_terminal_state.h"

/* ND-100 (the generated entry fetches A as EscapeHandler): the skip return with A 0, measured from a
 * background program on terminal 1 (nd-lang docs/measurements/user-escape-nd100-2026-12-07.md, probe
 * EUSLA, lane 2). The ESCAPE that reaches the handler is measured there too; its delivery is BUGS.md M84. */
MonResult mon_work_300B_SetEscapeHandling(MonContext* ctx, MonArgs_300B* a) {
    mon_set_user_escape_handler(1, true, a->EscapeHandler & 0xFFFFu);
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured, and not available from the ND-500 by the manual's 300B page (BUGS.md M84). */
MonResult mon_300B_SetEscapeHandling(MonContext* ctx) {
    mon_request_halt(ctx, "SetEscapeHandling (300B) from an ND-500 program was not measured on SINTRAN III (the "
                          "manual: not available from the ND-500; 405B is the ND-500 form)");
    return MON_ERROR;
}
