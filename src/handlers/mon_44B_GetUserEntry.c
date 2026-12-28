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
#include "mon_host_files.h"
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
    /* A ':' in the name (nd-lang probe M44C on lane 2, MON lane low boot 8a 2026-12-25, as SYSTEM, WSL
     * ~/mlow-keep/b8a-transcript.txt lines 298-311; BUGS M222). The carve (MRUSE, L07 006-S3FS): SEPST splits the text at
     * its first ':' into a directory part and a user part; a directory part that is not empty goes to GDIRI 047402B,
     * the directory look-up (mon_directory_find), then GUSEI. "XX:SYSTEM" with no directory XX entered gave P+1 with
     * A 026B, the buffer untouched: GDIRI's DIRECTORY NOT ENTERED. "::SYSTEM" gave P+1 with A 021B, the buffer
     * untouched: the directory part is empty and the user part ":SYSTEM" is refused as an illegal character; which
     * routine refuses it (GMUSI or the second FLPAR) is not read in the carve. A directory that is entered and is not
     * PACK-ONE is not measured: mon_user_match stops on it by name. */
    {
        size_t colon = len;
        for (size_t i = 0; i < len; i++)
            if (a->UserName[i] == ':') { colon = i; break; }
        if (colon < len && colon == 0u && colon + 1u < len && a->UserName[1] == ':') {
            mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER);   /* 021B, M44C case 4 */
            return MON_ERROR;
        }
        if (colon < len && colon > 0u) {
            char dir[MON_USER_NAME_MAX + 2];
            if (colon >= sizeof dir) {
                mon_request_halt(ctx, "GetUserEntry (44B): a directory name this long before the ':' (not measured)");
                return MON_ERROR;
            }
            memcpy(dir, a->UserName, colon);
            dir[colon] = '\0';
            MonDirectoryInfo di;
            const int d = mon_directory_find(dir, &di);
            if (d == MON_ERR_DIRECTORY_NOT_ENTERED) {
                mon_set_error(ctx, MON_ERR_DIRECTORY_NOT_ENTERED);   /* 026B, M44C case 7 */
                return MON_ERROR;
            }
            if (d < 0) {
                mon_request_halt(ctx, "GetUserEntry (44B): the host gives no list of the entered directories");
                return MON_ERROR;
            }
            if (d != 0) {
                snprintf(reason, sizeof reason, "GetUserEntry (44B): the directory look-up of %s answered %o (not measured)", dir, (unsigned)d);
                mon_request_halt(ctx, reason);
                return MON_ERROR;
            }
            /* found: PACK-ONE goes on below; another entered directory stops by name in mon_user_match */
        }
    }
    /* A shortened name that fits one user only is that user (NOTIS lane boot 389, lane 2: DS-XCOM's
     * "ND-OPERATION'" with user ND-OPERATIONS gave the skip; BUGS M244), the same rule as 213B
     * (mon_user_match_shortened, COMPS). That the entry written is the whole user's was not read on lane 2. */
    const int r = mon_user_match_shortened((const char*)a->UserName, len, name, sizeof name, why, sizeof why);
    if (r < 0) {
        snprintf(reason, sizeof reason, "GetUserEntry (44B): %s", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r > 0) {
        mon_set_error(ctx, r);                       /* 045B, 047B */
        return MON_ERROR;
    }
    /* Whose rights: user RT's for an RT program (mon_session_rights_user; lane 2, NOTIS lane row RT44, MON lane low
     * boot 767: an RT program's 44B of "SYSTEM'" and "RT'" both took the skip return with the entry). A terminal
     * session logged in as RT was not measured and still stops. */
    const char* rights = mon_session_rights_user(mon_session());
    const bool rt_program = mon_session()->rt_program != NULL;
    if (!rt_program && strcmp(rights, "RT") == 0) {
        mon_request_halt(ctx, "GetUserEntry (44B) by user RT at a terminal was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (!rt_program && strcmp(rights, "SYSTEM") != 0 && strcasecmp(rights, name) != 0) {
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
