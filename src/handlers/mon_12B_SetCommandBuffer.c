/*
 * MON 12B [SETCM/SetCommandBuffer]
 *
 * Transfers a string to the command buffer. The command buffer contains the
 * last command input from the terminal. You may read the command buffer by
 * reading from logical device number 0.
 *
 * - The command @TERMINAL-STATISTICS lists the command buffer.
 * - You may use this to erase sensitive information like passwords.
 *
 * Parameters:
 *   [I] Command (STRING): Command string to set
 *
 * THREAD SAFETY: Uses shared command buffer functions from mon_file_table.c
 * which have static global state without mutex protection. External
 * synchronization required if accessed from multiple threads.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <string.h>

/* The ND-500 entry the registry calls. Its parameter read is still written here and not
 * generated: the YAML has no calling.nd500 part for 12B yet, because the form is not settled -
 * the VDM front ends (NC) pass a [Length:4][Pointer:4] descriptor, and the read falls back to
 * an inline text for callers that pass one (not measured). The ND-100 entry (A = the word
 * address of the text; back at P+1 with the registers as they were, nd-lang probe MONP8) is
 * mon_nd100_12B, generated from the calling.nd100 block of 12B_SetCommandBuffer.yaml. Both
 * run the work part below. */
MonResult mon_12B_SetCommandBuffer(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_12B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read command string. Like 317B UECOM, the VDM front-ends (NC etc.) pass a
     * [Length:4][Pointer:4] descriptor (arg0 = {maxlen, ptr, ...}; text at the
     * pointer, 0x27-terminated), not an inline string. Try the descriptor form
     * first, fall back to the direct read. */
    char command[sizeof(((MonArgs_12B*)0)->Command)];
    if (mon_read_descriptor_string(ctx, 0, command, sizeof(command)) <= 0) {
        mon_read_sintran_string(ctx, 0, command, sizeof(command));
    }

    MonArgs_12B a;
    a.Command_len = (uint32_t)strnlen(command, sizeof(command) - 1u);
    memcpy(a.Command, command, a.Command_len);
    return mon_work_12B_SetCommandBuffer(ctx, &a);
}

/* The work part, the same for both CPUs: the text up to an apostrophe (047B) or its length
 * goes into the shared command buffer (the buffer a read of device 0 gives back). */
MonResult mon_work_12B_SetCommandBuffer(MonContext* ctx, MonArgs_12B* a) {
    char command[sizeof(a->Command) + 1u];
    uint32_t n = 0;
    while (n < a->Command_len && a->Command[n] != 047u && a->Command[n] != 0u) {
        command[n] = (char)a->Command[n];
        n++;
    }
    command[n] = '\0';

    mon_log(MON_LOG_DEBUG, MON_ID_12B ": IN: Command='%s'", command);

    /* From an ND-100 program SINTRAN III did not give the text back on device 0: after 12B
     * a read of device 0 waited for the terminal (nd-lang probe MONP8 on lane 2), and
     * PLANC-100-C, which calls 12B at its start, read its first command from the terminal
     * with no empty line before it (one "*" prompt on lane 2). From an ND-500 program the
     * same: after 12B with the text XY or with an empty text, 1B on device 0 waited for the
     * terminal and gave the typed bytes (nd-lang probes G12X and G12E on lane 2, 2026-12-02);
     * FORTRAN-500-K02 calls 12B with an empty text at its start and then reads its first
     * command from device 0 (one "FTN:" prompt on lane 2). So the command line counts as read.
     * What SINTRAN III does with the text itself was not measured; it is not used here. */
    mon_log(MON_LOG_INFO, MON_ID_12B ": text '%s' not used (what SINTRAN III does with it is "
                          "not measured)", command);
    mon_end_command_buffer();
    mon_set_success(ctx);
    return MON_SUCCESS;
}
