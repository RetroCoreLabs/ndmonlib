/*
 * MON 54B [MDLFI/DeleteFile]
 *
 * Deletes a file. The pages of the file are released.
 *
 * - You must have directory access to the file in order to delete it.
 * - RT programs can delete a file if user RT has directory access to it.
 * - Include a version number in the file name to delete specific versions.
 *
 * Parameters:
 *   [I] FileName (STRING): File name to delete
 *
 * Returns:
 *   K flag set on error, error code in W1:
 *     46 = File not found
 *     52 = Invalid parameter
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>
#include <string.h>

MonResult mon_54B_DeleteFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_54B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read filename string.
     * ND-500 passes filename args as DESCRIPTORS ([len, ptr]) - the same shape
     * MON 50B OPEN reads via mon_read_descriptor_string. The old raw-inline
     * mon_read_sintran_string read the descriptor words as characters and got an
     * empty string, so NC's scratch cleanup/finalization (its 54B deletes) all
     * failed silently. Read as a descriptor first; fall back to the raw reader
     * only if the descriptor is not usable. */
    char filename[65];
    int dn = mon_read_descriptor_string(ctx, 0, filename, 65);
    if (dn <= 0 || filename[0] == '\0') {
        mon_read_sintran_string(ctx, 0, filename, 65);
    }

    mon_log(MON_LOG_DEBUG, MON_ID_54B ": IN: FileName='%s'", filename);

    /* Validate filename */
    if (filename[0] == '\0') {
        mon_log(MON_LOG_WARN, MON_ID_54B ": Empty filename");
        mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME);  /* 056B No such file name */
        return MON_ERROR;
    }

    /* The one delete routine of the file layer, also used by DELETE-FILE through 70B
     * (mon_file_delete, mon_file_table.h). Before it, 54B built the path with
     * mon_build_host_path, which puts no SINTRAN root and no user folder in front of the
     * name, so it looked in the working folder of the emulator. The error numbers are the
     * answers SINTRAN III printed for DELETE-FILE (nd-lang tests/moncall M70 cases 13 to
     * 28); that 54B gives the same numbers as its error return is an inference (the manual
     * names MDLFI as the call of the command), not measured for 54B. */
    static char reason[200]; /* halt_reason is kept as a pointer */
    char why[160];
    int r = mon_file_delete(filename, why, sizeof why);
    if (r == MON_FILE_DELETE_STOP) {
        snprintf(reason, sizeof reason, "DeleteFile (54B) '%.40s': %.120s", filename, why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_log(MON_LOG_WARN, MON_ID_54B ": '%s' -> error %o (octal)", filename, (unsigned)r);
        mon_set_error(ctx, (uint32_t)r);
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, MON_ID_54B ": OUT: deleted '%s'", filename);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
