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
#include "mon_terminal_input.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch (fewer than 1 argument is 157B), the
 * work below, the generated return. The ND-100 entry mon_nd100_13B takes T; anything but 1 gives
 * 002B Bad file number there before the work part runs, as SINTRAN III gave for 0, 777B and 100B
 * (nd-lang probe MONPH). Both come from the calling: block of 13B_ClearInBuffer.yaml. */
MonResult mon_13B_ClearInBuffer(MonContext* ctx) {
    return mon_nd500_13B(ctx);
}

MonResult mon_work_13B_ClearInBuffer(MonContext* ctx, MonArgs_13B* a) {
    /* CIBUF throws away the unread, typed-ahead input of a terminal. Measured under
     * SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC26,
     * docs/measurements/moncalls-lane2-break-2026-11-30.md): after
     * MONITOR_CALL(13B, 1) with 2 to 5 typed bytes waiting, 313B gave 0 bytes in the
     * buffer every time. So the keys typed ahead are dropped. Only the own terminal
     * (0 or 1) was measured; any other device is refused by name. Not measured: 13B
     * when the input comes from a MODE file; here such input is kept (below). */
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);
    /* The error device and another terminal (44B), at the console and at 47B: nd-lang probe GTNX. */
    if (device_no == 2u || mon_is_other_terminal(device_no)) {
        mon_set_error(ctx, device_no == 2u ? MON_ERR_BAD_FILE_NUMBER : MON_ERR_DEVICE_NOT_RESERVED);   /* 2, 5 */
        return MON_ERROR;
    }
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
        mon_tin_discard();   /* the bytes that came in through the driver (BUGS.md M36) */
        console->discard_typeahead(console->context);
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
