/*
 * MON 307B (199 decimal): TerminalNoWait (TNOWAI)
 *
 * Switches No Wait on and off. In No Wait, the program does not wait for input or output.
 * Monitor calls like InByte return the error code 3 instead.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [I] IOFlag (INTEGER2): input, 0 input, 1 output
 *   [I] NoWaitFlag (INTEGER2): input, 0 off, anything else on
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC27,
 * docs/measurements/moncalls-lane2-break-2026-11-30.md), PLANC-500 through #MON_P:
 * MONITOR_CALL(307B, 1, 0, 1) took no error return; then MONITOR_CALL(1B, 1, v) with nothing
 * typed took the error return with ErrCode 3 and left v alone; MONITOR_CALL(307B, 1, 0, 0)
 * took no error return. 36B and 307B answered the same. Only the input part (IOFlag 0) of the
 * own terminal was measured there; the rest by nd-lang tests/moncall M307 (below).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"

MonResult mon_307B_TerminalNoWait(MonContext* ctx) {
    if (ctx->arg_count < 3) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");
    MON_LOG_IN_WORD(ctx, 2, "NoWaitFlag");
    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t io_flag = mon_read_param_word(ctx, 1);
    uint32_t flag = mon_read_param_word(ctx, 2);
    /* SINTRAN III, a PLANC-500 program on the ND-5000, twice on two boots (nd-lang
     * tests/moncall M307, BUGS.md M17): device 1 returned normally for IOFlag 0, 1 and 2 and
     * flags 0, 1 and 2; devices 0, 777B and 100B gave 1003B Error in monitor call; -1
     * (37777777777B) gave 174B Illegal parameter. From an ND-100 program devices 0, 777B,
     * 100B and 177777B gave 177777B in A, device 1 0 (that path is not wired here yet).
     * Another terminal number was not measured; ndmonlib has only the own terminal and
     * answers 1003B for it (inference from 0, 777B and 100B). */
    if (device_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);       /* 174B */
        return MON_ERROR;
    }
    if (device_no != 1) {
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);    /* 1003B */
        return MON_ERROR;
    }
    /* IOFlag 1 (output) and 2 returned normally. What No Wait on output changes was not
     * measured; output on the host never waits, so nothing is kept for it (inference). */
    if (io_flag != 0) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    mon_set_input_no_wait(1u, flag != 0);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
