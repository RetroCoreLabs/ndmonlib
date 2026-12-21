/*
 * MON 44B (36 decimal): GetUserEntry (RUSER)
 *
 * The answers SINTRAN III VSX/500 L gave an ND-100 program (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2):
 * 045B for an empty name or one that fits several users, 047B for no such user, 025B for the entry
 * of another user asked for by a user other than SYSTEM; the buffer is not touched then.
 *
 * The entry: the 64 bytes of the user entry, skip return, A as loaded (nd-lang
 * docs/measurements/user-entry-enter-count-2026-12-07.md, probe MONUS, lane 2). They are built from
 * USERS.JSON (mon_config_user_entry); byte 1 is the number of log-ins of the user that have not
 * logged out (mon_config_user_entered). A key that is not there stops by name. A name has at most 16
 * characters: one of 16 fills the name words with no apostrophe; 17 and 18 give 044B (probe UE44, nd-lang
 * docs/measurements/user-entry-16-characters-lane2-2026-12-21.md); longer stops by name. The worker MRUSE copies the
 * stored 64-byte entry to the buffer, 40B words through SUCPB (read in the L07 carve: NDInsight
 * mon-analysis/44B-GetUserEntry/CARVE-2026-12-21-MRUSE.md).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include "mon_errors.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

MonResult mon_work_44B_GetUserEntry(MonContext* ctx, MonArgs_44B* a) {
    static char reason[300]; /* halt_reason is kept as a pointer */
    char name[MON_USER_NAME_MAX], why[200];
    size_t len = a->UserName_len;
    if (len > 0u && a->UserName[len - 1u] == 047u) len--;
    /* The user name's length, after a directory name and its colon if one is given (PACK-ONE:P-HANSEN). */
    size_t user_len = len;
    for (size_t i = 0; i < len; i++)
        if (a->UserName[i] == ':')
            user_len = len - i - 1u;
    /* 17 and 18 characters: P+1 with A 44B, the buffer untouched (USER-ENVIRONMENTX and ...XY, nd-lang probe UE44
     * on lane 2, docs/measurements/user-entry-16-characters-lane2-2026-12-21.md section 2). The carve shows FLPAR's
     * 44B exit (046543, 046655) after a counted loop, but not where its limit comes from (NDInsight
     * mon-analysis/44B-GetUserEntry/CARVE-2026-12-21-MRUSE.md section 3), so a longer name, not measured, stops. */
    if (user_len > 18u)
    {
        snprintf(reason, sizeof reason,
                 "GetUserEntry (44B): a user name of %u characters (17 and 18 were measured: 44B)",
                 (unsigned)user_len);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (user_len > 16u)
    {
        mon_set_error(ctx, MON_ERR_TOO_LONG_PARAMETER); /* 044B */
        return MON_ERROR;
    }
    const int r = mon_user_match((const char*)a->UserName, len, name, sizeof name, why, sizeof why);
    if (r < 0) {
        snprintf(reason, sizeof reason, "GetUserEntry (44B): %s", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r > 0) {
        mon_set_error(ctx, r);                       /* 045B, 047B */
        return MON_ERROR;
    }
    if (strcmp(mon_session()->user, "RT") == 0) {
        mon_request_halt(ctx, "GetUserEntry (44B) by user RT was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (strcmp(mon_session()->user, "SYSTEM") != 0 && strcasecmp(mon_session()->user, name) != 0) {
        mon_set_error(ctx, MON_ERR_NOT_AUTHORIZED);  /* 025B */
        return MON_ERROR;
    }
    if (mon_config_user_entry(name, a->Buff, why, sizeof why) != 0) {
        snprintf(reason, sizeof reason, "GetUserEntry (44B): the entry of %s cannot be given: %s", name, why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    a->Buff_len = 64u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_44B_GetUserEntry(MonContext* ctx) {
    mon_request_halt(ctx, "GetUserEntry (44B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
