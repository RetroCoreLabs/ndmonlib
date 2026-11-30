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
 * own terminal (0 or 1) was measured; anything else is refused by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include <stdio.h>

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
    if (device_no > 1 || io_flag != 0) {
        static char why[112];
        snprintf(why, sizeof why,
                 "TerminalNoWait (307B) on logical device %oB, IOFlag %u: only the own terminal's input is measured",
                 device_no, io_flag);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    mon_set_input_no_wait(1u, flag != 0);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
