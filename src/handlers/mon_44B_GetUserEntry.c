/*
 * MON 44B (36 decimal): GetUserEntry (RUSER)
 *
 * The answers SINTRAN III VSX/500 L gave an ND-100 program (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2):
 * 045B for an empty name or one that fits several users, 047B for no such user, 025B for the entry
 * of another user asked for by a user other than SYSTEM; the buffer is not touched then. The entry
 * itself stops by name: USERS.JSON has no enter count, no dates created and entered, and not bytes
 * 38, 39 and 42 to 47 (BUGS.md M55).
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
    static char reason[200]; /* halt_reason is kept as a pointer */
    char name[MON_USER_NAME_MAX], why[120];
    size_t len = a->UserName_len;
    if (len > 0u && a->UserName[len - 1u] == 047u) len--;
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
    mon_request_halt(ctx, "GetUserEntry (44B): the entry cannot be given: USERS.JSON holds no enter count, "
                          "no dates created and entered, and not bytes 38, 39 and 42 to 47");
    return MON_ERROR;
}

/* ND-500: not measured. */
MonResult mon_44B_GetUserEntry(MonContext* ctx) {
    mon_request_halt(ctx, "GetUserEntry (44B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
