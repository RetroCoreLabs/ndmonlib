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
#include "mon_calling_gen.h"
#include <stdio.h>

#define MAX_MESSAGE_LEN 512

/* Writes n bytes to the own terminal, as they are (mon_terminal_put_byte clears bit 7 unless
 * 8-bit output is set). Shared by the ND-500 entry and the ND-100 work part. */
static void out_message_bytes(const uint8_t* text, uint32_t n) {
    ConsoleIO* console = mon_file_table_get_console();
    for (uint32_t i = 0; i < n; i++) {
        mon_terminal_put_byte(1u, text[i]);  /* own terminal */
    }
    if (!console || !console->write_char) {
        fflush(stdout);
    }
}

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
        out_message_bytes((const uint8_t*)message, (uint32_t)len);
    }

    /* Log the call */
    mon_log(MON_LOG_INFO, MON_ID_32B ": IN: Message=\"%s\" (%d chars)", message, len);

    /* Set success */
    mon_set_success(ctx);

    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_32B: X the address of the text, back at
 * P+1 with A D T as they were and X at the word after the one with the 047B, as SINTRAN III
 * left it: nd-lang tests/moncall M32 and probe MONQM, YAML register_after: past_text). The bytes from X up to the first 047B are written; the
 * apostrophe is not. Measured on SINTRAN III VSX/500 L with nd-lang probe MONQM (lane 2): a CR LF
 * inside the text is written, lower case is kept, an empty text writes nothing, and 247B (the
 * apostrophe with bit 7 set) does not end the text. A NUL inside the text is written here; on
 * lane 2 it could not be seen, because the nd100x terminal card drops a 0 byte. A text with no
 * 047B in its first 512 bytes was not measured and stops by name. */
MonResult mon_work_32B_OutMessage(MonContext* ctx, MonArgs_32B* a) {
    uint32_t n = 0;
    while (n < a->Message_len && a->Message[n] != 047u) {
        n++;
    }
    if (n >= a->Message_len) {
        mon_request_halt(ctx, "OutMessage (32B) from an ND-100 program: no apostrophe (047B) in the "
                              "first 512 bytes of the text; not measured");
        return MON_ERROR;
    }
    out_message_bytes(a->Message, n);
    mon_log(MON_LOG_INFO, MON_ID_32B ": ND-100 text of %u bytes", (unsigned)n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
