/*
 * MON 66B (54 decimal): InBufferSpace (ISIZE)
 *
 * Gets the current number of bytes in the input buffer. Terminals and other character devices place input in a buffer. All input monitor calls read from this buffer.
 *
 * - Use ExecutionInfo to get the logical device number for terminals. You can specify 1 for your own terminal.
 * - The buffer size depends on the device.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [O] NoOfBytes (INTEGER2): output, also in W1
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC27,
 * docs/measurements/moncalls-lane2-break-2026-11-30.md), PLANC-500 through #MON_P,
 * MONITOR_CALL(66B, 1, n): n 0 with nothing typed; 3 with "QWE" typed ahead (313B gave 3 too);
 * 0 again after the three bytes were read with 1B. No error return. The count is the
 * bytes waiting on the console in use (mon_console_count_input), the same count 313B
 * gives; a console that cannot show them makes the call refused by name (ndmonlib
 * BUGS.md M7: it used to count the queued console only, and gave 0 under nd500x with
 * bytes waiting on standard input). Only the own terminal (0 or 1) was measured; any
 * other device is refused by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>

MonResult mon_66B_InBufferSpace(MonContext* ctx) {
    if (ctx->arg_count < 1) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    uint32_t device_no = mon_read_param_word(ctx, 0);
    if (device_no > 1) {
        static char why[96];
        snprintf(why, sizeof why,
                 "InBufferSpace (66B) on logical device %oB: only the own terminal is measured",
                 device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    size_t waiting = 0;
    if (!mon_console_count_input(&waiting, NULL)) {
        mon_request_halt(ctx, "InBufferSpace (66B): the console in use cannot show the bytes "
                              "waiting without reading them (no peek_waiting)");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    uint32_t n = (uint32_t)waiting;
    if (ctx->set_i1) ctx->set_i1(ctx->cpu, n);
    if (ctx->arg_count >= 2) mon_write_param_word(ctx, 1, n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
