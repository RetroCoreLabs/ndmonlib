/*
 * MON 32B [MSG/OutMessage]
 *
 * Writes a message to the user's terminal. This is convenient for error
 * messages in background programs.
 *
 * Parameters:
 *   [I] Message (STRING): String message to write to user's terminal
 *       (max 512 characters).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#include "mon.h"
#include "mon_terminal_state.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>

#define MAX_MESSAGE_LEN 512

MonResult mon_32B_OutMessage(MonContext* ctx) {
    char message[MAX_MESSAGE_LEN + 1];
    int len;

    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_32B ": Missing parameters (need 1, got %u)", ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read the message string from parameter (Pascal/FORTRAN use descriptors). Trailing
     * spaces are printed: the ND C run-time library ends "program " and "elapsed time  " with
     * spaces, and SINTRAN III printed "program HW terminated" and "elapsed time     0:00:01"
     * for an NC-A06 program on the ND-5000 (nd-lang docs/measurements/nc-hello-2026-11-30.md).
     * Read as a name (spaces dropped) it gave "programHW terminated". */
    len = mon_read_descriptor_text(ctx, 0, message, MAX_MESSAGE_LEN);

    /* Output the message to user's terminal via console interface */
    /* Note: SINTRAN messages already contain \r\n terminators, don't add extra */
    if (len > 0) {
        ConsoleIO* console = mon_file_table_get_console();
        for (int i = 0; i < len; i++) {
            mon_terminal_put_byte(1u, (uint8_t)message[i]);  /* own terminal */
        }
        if (!console || !console->write_char) {
            fflush(stdout);
        }
    }

    /* Log the call */
    mon_log(MON_LOG_INFO, MON_ID_32B ": IN: Message=\"%s\" (%d chars)", message, len);

    /* Set success */
    mon_set_success(ctx);

    return MON_SUCCESS;
}
