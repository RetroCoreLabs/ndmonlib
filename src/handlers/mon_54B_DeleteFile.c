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
 *   ND-500: K flag set on error, error code in W1.
 *   ND-100: the skip return on success; P+1 with the error number in A (mon_nd100_54B,
 *   generated from the calling.nd100 block of 54B_DeleteFile.yaml: X the word address of
 *   the name, left byte first, ending with an apostrophe).
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN), page 137. The ND-100 form and its
 * answers were measured on lane 2 (nd-lang probe MOND5, as SYSTEM and as LANE2;
 * nd-lang docs/measurements/moncall-54b-nd100-2026-12-09.md).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "mon_config.h"
#include "mon_session.h"

/* The ND-500 entry. ND-500 passes the file name as a DESCRIPTOR ([len, ptr]) - the same shape
 * MON 50B OPEN reads via mon_read_descriptor_string. The old raw-inline mon_read_sintran_string
 * read the descriptor words as characters and got an empty string, so NC's scratch
 * cleanup/finalization (its 54B deletes) all failed silently. Read as a descriptor first; fall
 * back to the raw reader only if the descriptor is not usable. */
MonResult mon_54B_DeleteFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_54B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }
    char filename[sizeof(((MonArgs_54B*)0)->FileName) + 1u];
    int dn = mon_read_descriptor_string(ctx, 0, filename, sizeof filename);
    if (dn <= 0 || filename[0] == '\0') {
        mon_read_sintran_string(ctx, 0, filename, sizeof filename);
    }
    /* An empty name from an ND-500 program was not measured (only the ND-100 form, BUGS.md M111). */
    if (filename[0] == '\0') {
        mon_request_halt(ctx, "DeleteFile (54B) with an empty name from an ND-500 program was not measured");
        return MON_ERROR;
    }
    MonArgs_54B a;
    a.FileName_len = (uint32_t)strnlen(filename, sizeof filename - 1u);
    memcpy(a.FileName, filename, a.FileName_len);
    return mon_work_54B_DeleteFile(ctx, &a);
}

/* The work part, the same for both CPUs: the name up to an apostrophe (047B), a 0 byte or its
 * length, then the one delete routine of the file layer, also used by DELETE-FILE through 70B
 * (mon_file_delete, mon_file_table.h). On lane 2 54B gave the numbers DELETE-FILE printed:
 * 056B no such file (also a name with no type), 021B an illegal character, 047B no such user,
 * 070B another user's file (also as SYSTEM) and an own file without D access, 105B an open
 * file (probe MOND5). */
MonResult mon_work_54B_DeleteFile(MonContext* ctx, MonArgs_54B* a) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    char filename[sizeof a->FileName + 1u];
    char why[160];
    uint32_t n = 0;
    while (n < a->FileName_len && n < sizeof a->FileName && a->FileName[n] != 047u && a->FileName[n] != 0u) {
        filename[n] = (char)a->FileName[n];
        n++;
    }
    filename[n] = '\0';
    mon_log(MON_LOG_DEBUG, MON_ID_54B ": IN: FileName='%s'", filename);

    /* An empty name (the apostrophe alone), measured from an ND-100 program on lane 2 (nd-lang probes
     * MOND5 row i and MONE6, docs/measurements/moncall-54b-nd100-2026-12-09.md section 5): 057B
     * (AMBIGUOUS FILE NAME) when the logged-in user is SYSTEM (95 files); 056B (NO SUCH FILE NAME)
     * for LANE2 with 0, 1, 2 and 3 files and SCRATCH with 41, also when LANE2 ran SYSTEM's copy of
     * the program. So the logged-in user decides, not the number of files nor whose program it is.
     * Which part of SINTRAN's name scan makes SYSTEM different was not carved. An RT program was not
     * measured: it stops by name (BUGS.md M111). */
    if (filename[0] == '\0') {
        const char* me = mon_config_get_current_user();
        if (mon_session()->rt_program != NULL || me == NULL || me[0] == '\0') {
            mon_request_halt(ctx, "DeleteFile (54B) with an empty name from an RT program or with no user "
                             "logged in was not measured");
            return MON_ERROR;
        }
        mon_set_error(ctx, strcasecmp(me, "SYSTEM") == 0 ? MON_ERR_AMBIGUOUS_FILE_NAME : MON_ERR_NO_SUCH_FILE_NAME);
        return MON_ERROR;
    }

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
