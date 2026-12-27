/*
 * MON 241B (161 decimal): NewUser (SUSCN)
 *
 * The answers SINTRAN III VSX/500 L gave an ND-100 program (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2):
 *   called by SYSTEM: the password word right: A 0, 1 for user RT, 2 for SYSTEM (the manual has
 *   1 and 2 the other way round); wrong: 060B; no such user: 047B;
 *   called by another user, also after a NewUser to one: 025B.
 * A project password in T changes none of these while background accounting is not started
 * (nd-lang docs/measurements/moncall-241b-project-password-2026-12-09.md, probe MONNP).
 * The new user stays after the end of the program, until 242B OldUser.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include "mon_errors.h"
#include "mon_password.h"
#include "mon_session.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The name SYSTEM in any case (USERS.JSON is looked up so too). */
static bool is_system(const char *name)
{
    static const char system_name[] = "SYSTEM";
    size_t i = 0;
    while (i < sizeof system_name && toupper((unsigned char)name[i]) == system_name[i])
        i++;
    return i == sizeof system_name;
}

MonResult mon_work_241B_NewUser(MonContext* ctx, MonArgs_241B* a) {
    MonSession* s = mon_session();
    MonPasswordValues v;
    char why[200], old[MON_USER_NAME_MAX], name[sizeof a->UserName + 1u];
    size_t len = a->UserName_len;
    int r;
    /* User RT after a NewUser from SYSTEM to RT: NewUser to RONNY with the right word gave skip,
     * A 0 (nd-lang docs/measurements/moncall-241b-project-password-2026-12-09.md, probe MONNP,
     * case G); to SYSTEM: skip, A 2 (M2NU). A program logged in as RT (nd-lang lane2-commands/M2NUR.cmds, probe M2NU
     * on lane 2, 2026-12-22): RONNY skip A 0, RT skip A 1, RON skip A 0, SYSTEM 025B. */
    const bool rt_by_newuser = strcmp(s->user, "RT") == 0 && strcmp(s->old_user, "SYSTEM") == 0;
    const bool rt_logged_in = strcmp(s->user, "RT") == 0 && !rt_by_newuser;
    if (strcmp(s->user, "SYSTEM") != 0 && !rt_by_newuser && !rt_logged_in)
    {
        mon_set_error(ctx, MON_ERR_NOT_AUTHORIZED);  /* 025B */
        return MON_ERROR;
    }
    /* The project password (T) is not checked. Measured on lane 2 with no background accounting
     * (the pack has no PROJNAM:DATA, INIT-ACCOUNTING never given; nd-lang
     * docs/measurements/moncall-241b-project-password-2026-12-09.md, probe MONNP): XYZ, 40 letters,
     * an empty text and the user name's own text (T = X) gave the same answers as no project
     * password. Project passwords are the background accounting's (PROJNAM:DATA, System Supervisor
     * ND-30.003.7 chapter 9), not the user's; ndmonlib has no background accounting
     * (INIT-ACCOUNTING and START-ACCOUNTING are not built), so this is the only state there is.
     * 241B with accounting started was not measured (BUGS M105). */
    (void)a->ProjectPassword;
    if (len > 0u && a->UserName[len - 1u] == 047u) len--;
    memcpy(name, a->UserName, len);
    name[len] = '\0';
    /* RT after a NewUser from SYSTEM to RT asking for SYSTEM: skip, A 2, the user SYSTEM (nd-lang probe M2NU on
     * lane 2, 2026-12-22, cases E then F), as from SYSTEM. */
    r = mon_password_read(name, &v, why, sizeof why);
    if (r == MON_PASSWORD_NO_USER && name[0] != '\0') {
        char full[MON_USER_NAME_MAX], match_why[120];
        /* nd-lang probe M2NU on lane 2 (2026-12-22), as SYSTEM: the start of one user's name is that user (RON'
         * RONNY, SYS' SYSTEM), PACK-ONE: before it the same (PACK-ONE:RONNY'), the start of two users 045B (R',
         * RONNY and RT); 047B was measured for a name no user has or begins with. "(PACK-ONE:RONNY)'" gave 021B.
         * Carved: SUSCN (L07 006-S3FS) copies the name (031075B, called at 106412B) and calls FLPAR 046231B with
         * A 043334B, kind "SU" (106416B-106420B), the same call 213B's MUIDI makes (105102B-105104B); its kind U loop
         * turns away every byte outside letters, digits, "-", "'" and ":" with 021B. 241B has no REMCH step before
         * it, so "." is one of those bytes here. A name with such a byte never names a user, so the test is made on
         * this path only. */
        for (size_t i = 0; i < len; i++)
        {
            if (!mon_flpar_user_byte(name[i]))
            {
                mon_set_error(ctx, 021);
                return MON_ERROR;
            }
        }
        const int m =
            mon_user_match_shortened(name, len, full, sizeof full, match_why, sizeof match_why);
        if (m == MON_ERR_NO_SUCH_USER_MAIN || m == 045)
        {
            mon_set_error(ctx, (uint16_t)m); /* 047B or 045B */
            return MON_ERROR;
        }
        if (m != 0)
        {
            snprintf(why, sizeof why, "NewUser (241B): %s", match_why);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        snprintf(name, sizeof name, "%s", full);
        r = mon_password_read(name, &v, why, sizeof why);
    }
    /* Logged in as RT, SYSTEM is refused with 025B (M2NUR F, measured with the right word only: whether a wrong
     * word gives 060B first is not known). */
    if (rt_logged_in && r == MON_PASSWORD_OK && is_system(name))
    {
        mon_password_wipe(&v, sizeof v);
        mon_set_error(ctx, MON_ERR_NOT_AUTHORIZED); /* 025B */
        return MON_ERROR;
    }
    if (r != MON_PASSWORD_OK || (v.has_hash && !v.has_word)) {
        mon_password_wipe(&v, sizeof v);
        mon_request_halt(ctx, "NewUser (241B): the user's password word is not to be had from USERS.JSON, "
                              "or the name is empty");
        return MON_ERROR;
    }
    const uint16_t word = v.has_word ? v.word : 0u;
    mon_password_wipe(&v, sizeof v);
    if (word != (uint16_t)a->UserPassword) {
        mon_set_error(ctx, MON_ERR_WRONG_PASSWORD);  /* 060B */
        return MON_ERROR;
    }
    snprintf(old, sizeof old, "%s", s->user);
    if (mon_session_switch_user(s, name) != MON_PASSWORD_OK) {
        mon_request_halt(ctx, "NewUser (241B): USERS.JSON could not be read again");
        return MON_ERROR;
    }
    /* the user first logged in as: what 242B gives back, however many times this is called */
    if (s->old_user[0] == '\0') snprintf(s->old_user, sizeof s->old_user, "%s", old);
    a->UserType = strcmp(s->user, "RT") == 0 ? 1u : strcmp(s->user, "SYSTEM") == 0 ? 2u : 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: the generated entry (calling.nd500), the same work part. nd-lang probe M2NY on lane 2 (2026-12-22), a direct
 * call by SYSTEM with the name and project password as descriptors: NOSUCH W1 047B, RONNY with word 1 060B, SYS W1 0
 * and the type 2 in all 32 bits, RONNY 0 with type 0, then SYSTEM by RONNY 025B; nothing written on an error. */
MonResult mon_241B_NewUser(MonContext* ctx) {
    return mon_nd500_241B(ctx);
}
