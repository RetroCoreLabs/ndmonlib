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
 *   - lower case letters as upper case; "NR" as R; an empty text leaves that tier as it was
 *     (probe G50U);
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
#include "mon_calling_gen.h"
#include "mon_config.h"   /* mon_config_get_user_index, mon_config_get_user_at */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* The work of both CPUs: the letters of the three tiers (public, friend, own), then the file. */
static MonResult set_access(MonContext* ctx, const char* name, char text[3][65]) {
    static char why[1200];   /* mon_request_halt keeps the pointer */
    const char* const letters[3] = {text[0], text[1], text[2]};

    mon_log(MON_LOG_DEBUG, MON_ID_237B ": IN: FileName=%s public=%s friend=%s own=%s",
            name, text[0], text[1], text[2]);
    /* the work SET-FILE-ACCESS does too: one routine (mon_file_set_access_letters) */
    int r =
        mon_file_set_access_letters(name, letters, MON_SET_ACCESS_MONITOR_CALL, why, sizeof why);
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

MonResult mon_237B_SetFileAccess(MonContext* ctx) {
    char name[65];
    char text[3][65];

    if (ctx->arg_count < 4) {
        mon_request_halt(ctx, "SetFileAccess (237B) with fewer than four arguments was not measured on SINTRAN III");
        return MON_ERROR;
    }
    mon_read_descriptor_string(ctx, 0, name, (int)sizeof name);
    for (int i = 0; i < 3; i++) mon_read_descriptor_string(ctx, i + 1, text[i], (int)sizeof text[i]);
    return set_access(ctx, name, text);
}

/* An ND-100 text up to its apostrophe, as a C string; -1 when there is no apostrophe in the bytes
 * read or a byte has bit 7 set (neither was measured). */
static int nd100_text(const uint8_t* bytes, uint32_t len, char* out, size_t max) {
    size_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (bytes[i] == 047u) { out[n] = '\0'; return 0; }
        if (bytes[i] > 0177u || n + 1u >= max) return -1;
        out[n++] = (char)bytes[i];
    }
    return -1;
}

/* The ND-100 form (calling.nd100 in the YAML): X the file name, T the public, D the friend and A the
 * own letters, each text ended by an apostrophe; skip on success, the code in A at P+1, the other
 * registers as loaded. Measured on lane 2 with nd-lang probe MONWE rows m and n (docs/measurements/
 * nd100-calling-forms-batch4-2026-12-09.md): the probe's own MONWE:BRF with R, RW, RWACD skip;
 * ZZNOFIL:DATA 056B. The rest is the same work as from the ND-500 (G50R, G50S, G50U). */
MonResult mon_work_237B_SetFileAccess(MonContext* ctx, MonArgs_237B* a) {
    char name[65];
    char text[3][65];
    if (nd100_text(a->FileName, a->FileName_len, name, sizeof name) != 0 ||
        nd100_text(a->PublicAccess, a->PublicAccess_len, text[0], sizeof text[0]) != 0 ||
        nd100_text(a->FriendAccess, a->FriendAccess_len, text[1], sizeof text[1]) != 0 ||
        nd100_text(a->OwnAccess, a->OwnAccess_len, text[2], sizeof text[2]) != 0) {
        mon_request_halt(ctx, "SetFileAccess (237B) from the ND-100: a text with no apostrophe in its 64 or 16 "
                              "bytes, or a byte with bit 7 set, was not measured"); /* BUGS.md M105 */
        return MON_ERROR;
    }
    /* A directory part, (DIR:USER)NAME, measured from the ND-100 as SYSTEM (nd-lang probe MONGA rows i
     * to p, docs/measurements/moncall-334b-237b-nd100-2026-12-10.md): PACK-ONE, PACK (an abbreviation)
     * and an empty directory skip; NODIR gives 026B DIRECTORY NOT ENTERED; an empty user part is the
     * caller's own; a user not in the user list 047B; then the name as without the directory part
     * (no such file 056B, another user's file as SYSTEM skip). The directory is matched with the carved
     * COMPS against PACK-ONE, the one directory the root holds. The ND-500 entry was not measured with
     * a directory part and keeps stopping by name in the file layer. */
    if (name[0] == '(') {
        const char* close = strchr(name, ')');
        const char* colon = strchr(name, ':');
        if (close && colon && colon < close) {
            char dir[65], user[65], rest[200];
            size_t dl = (size_t)(colon - name - 1), ul = (size_t)(close - colon - 1);
            for (size_t i = 0; i < dl; i++) dir[i] = (char)toupper((unsigned char)name[1 + i]);
            dir[dl] = '\0';
            for (size_t i = 0; i < ul; i++) user[i] = (char)toupper((unsigned char)colon[1 + i]);
            user[ul] = '\0';
            if (mon_sintran_comps(dir, "PACK-ONE") == 0) {
                mon_set_error(ctx, 026);   /* DIRECTORY NOT ENTERED (MONGA k) */
                return MON_ERROR;
            }
            if (user[0] != '\0' && !mon_config_get_user_index(user, NULL, NULL)) {
                char first[65];
                if (mon_config_get_user_at(0, first, sizeof first)) {
                    mon_set_error(ctx, 047);   /* NO SUCH USER NAME IN MAIN DIRECTORY (MONGA l) */
                    return MON_ERROR;
                }
            }
            if (user[0] != '\0') snprintf(rest, sizeof rest, "(%s)%s", user, close + 1);
            else snprintf(rest, sizeof rest, "%s", close + 1);
            size_t rl = strlen(rest);
            if (rl >= sizeof name) {
                mon_request_halt(ctx, "SetFileAccess (237B) from the ND-100: a name longer than 64 characters "
                                      "after its directory part (not measured)");
                return MON_ERROR;
            }
            memcpy(name, rest, rl + 1);
        }
    }
    return set_access(ctx, name, text);
}
