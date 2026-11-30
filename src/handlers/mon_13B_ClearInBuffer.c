/*
 * MON 13B (11 decimal): ClearInBuffer (CIBUF)
 *
 * Clears a device input buffer. Input from character devices, e.g. terminals, are temporarily stored in this buffer.
 * 
 * - You can use logical device number 1 for your own terminal in background programs.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): input
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>

MonResult mon_13B_ClearInBuffer(MonContext* ctx) {
    /* CIBUF throws away the unread, typed-ahead input of a terminal. Measured under
     * SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC26,
     * docs/measurements/moncalls-lane2-break-2026-11-30.md): after
     * MONITOR_CALL(13B, 1) with 2 to 5 typed bytes waiting, 313B gave 0 bytes in the
     * buffer every time. So the keys typed ahead are dropped. Only the own terminal
     * (0 or 1) was measured; any other device is refused by name. Not measured: 13B
     * when the input comes from a MODE file; here such input is kept (below). */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_13B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    uint32_t device_no = mon_read_param_word(ctx, 0);
    if (device_no > 1) {
        static char why[96];
        snprintf(why, sizeof why,
                 "ClearInBuffer (13B) on logical device %oB: only the own terminal is measured",
                 device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    /* The console says what "typed ahead" is: a terminal drops the keys waiting; a
     * console fed by a script (discard_typeahead NULL: a pipe, a file, a MODE file)
     * keeps them, since they are the next lines of the script (mon_file_table.h).
     * Reading the console empty here instead ended the ND Linker under a script. */
    ConsoleIO* console = mon_file_table_get_console();
    if (console && console->discard_typeahead) {
        console->discard_typeahead(console->context);
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
