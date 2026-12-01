/*
 * MON 237B (159 decimal): SetFileAccess (SFACC)
 *
 * Sets the access protection for a file. You should specify the access for yourself, friends, and other users. The default file access for yourself is full access. Your friends have read access only. Other users have no access.
 *
 * - You need directory access to a file to change the file access. User SYSTEM and RT may set the access protection for any files.
 * - Use the characters R, W, A, C, D, and N to specify the legal file access. R means Read. W means Write. A means Append to the end of a file. C means Common, i.e. more than one user may access the file at a time. D means Directory access, i.e. the file may be deleted, new versions created, etc. N means No access.
 * - Use @FILE-STATISTICS to check the file access.
 *
 * Parameters:
 *   [I] FileName (STRING): input
 *   [I] PublicAccess (STRING): input
 *   [I] FriendAccess (STRING): input
 *   [I] OwnAccess (STRING): input
 *
 * What SINTRAN III VSX/500 L answered an ND-500 program (lane 2: SINTRAN III on nd100x with its
 * ND-5000, user LANE2; nd-lang probes tools/image/nd500-probes/G50R.PLNC and G50S.PLNC, the
 * access read back each time with ndtool --stat; nd-lang
 * docs/measurements/file-access-2026-12-01.md):
 *   - the owner set N/N/R, N/N/RWA and R/RWA/RWACD in a row: normal returns, although the own
 *     tier had no D (the manual's "you need directory access" does not hold for the owner);
 *   - lower case letters as upper case; "NR" as R;
 *   - a letter X: 021B; a file that is not there: 056B;
 *   - LANE2 on (SYSTEM)MON-CALL-NAMES-A:DATA (public R): 070B;
 *   - NC-LIB's fopen(.., "w") calls it with four descriptors and the texts R, R, RWACD
 *     (nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md section 1).
 * The file work is in the file layer (mon_file_set_access, mon_file_rights.c).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_file_rights.h"
#include <stdio.h>

MonResult mon_237B_SetFileAccess(MonContext* ctx) {
    static const char* const TIER_NAMES[3] = {"public", "friend", "own"};
    char name[65];
    char text[3][65];
    unsigned bits[3];
    char why[1200];

    if (ctx->arg_count < 4) {
        mon_request_halt(ctx, "SetFileAccess (237B) with fewer than four arguments was not measured on SINTRAN III");
        return MON_ERROR;
    }
    mon_read_descriptor_string(ctx, 0, name, (int)sizeof name);
    for (int i = 0; i < 3; i++) mon_read_descriptor_string(ctx, i + 1, text[i], (int)sizeof text[i]);
    mon_log(MON_LOG_DEBUG, MON_ID_237B ": IN: FileName='%s' public='%s' friend='%s' own='%s'",
            name, text[0], text[1], text[2]);

    /* The letters first: whether SINTRAN looks at the file or the letters first was not
     * measured (021B came on a file that is there, 056B with good letters). Inference. */
    for (int i = 0; i < 3; i++) {
        int r = mon_rights_letters(text[i], &bits[i]);
        if (r == MON_RIGHTS_NOT_MEASURED) {
            snprintf(why, sizeof why, "SetFileAccess (237B): the %s access '%s' (empty) was "
                     "not measured on SINTRAN III", TIER_NAMES[i], text[i]);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (r != 0) {
            mon_set_error(ctx, r); /* 021B ILLEGAL CHARACTER IN PARAMETER (G50R case 10) */
            return MON_ERROR;
        }
    }

    int r = mon_file_set_access(name, MON_RIGHTS_WORD(bits[0], bits[1], bits[2]), why, sizeof why);
    if (r == MON_FILE_DELETE_STOP) {
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_set_error(ctx, r);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
