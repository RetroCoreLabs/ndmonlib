/*
 * MON 241B (161 decimal): NewUser (SUSCN)
 *
 * The answers SINTRAN III VSX/500 L gave an ND-100 program (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2):
 *   called by SYSTEM: the password word right: A 0, 1 for user RT, 2 for SYSTEM (the manual has
 *   1 and 2 the other way round); wrong: 060B; no such user: 047B;
 *   called by another user, also after a NewUser to one: 025B.
 * The new user stays after the end of the program, until 242B OldUser.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include "mon_errors.h"
#include "mon_password.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>

MonResult mon_work_241B_NewUser(MonContext* ctx, MonArgs_241B* a) {
    MonSession* s = mon_session();
    MonPasswordValues v;
    char why[200], old[MON_USER_NAME_MAX], name[sizeof a->UserName + 1u];
    size_t len = a->UserName_len;
    int r;
    if (strcmp(s->user, "SYSTEM") != 0) {
        if (strcmp(s->user, "RT") == 0) {
            mon_request_halt(ctx, "NewUser (241B) by user RT was not measured on SINTRAN III");
            return MON_ERROR;
        }
        mon_set_error(ctx, MON_ERR_NOT_AUTHORIZED);  /* 025B */
        return MON_ERROR;
    }
    if (a->ProjectPassword_len != 0u && a->ProjectPassword[0] != 047u) {
        mon_request_halt(ctx, "NewUser (241B) with a project password was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (len > 0u && a->UserName[len - 1u] == 047u) len--;
    memcpy(name, a->UserName, len);
    name[len] = '\0';
    r = mon_password_read(name, &v, why, sizeof why);
    if (r == MON_PASSWORD_NO_USER && name[0] != '\0') {
        char full[MON_USER_NAME_MAX], match_why[120];
        /* 047B was measured for a name no user has or begins with */
        if (mon_user_match(name, len, full, sizeof full, match_why, sizeof match_why) != MON_ERR_NO_SUCH_USER_MAIN) {
            mon_request_halt(ctx, "NewUser (241B) with a shortened user name or a directory name was not "
                                  "measured on SINTRAN III");
            return MON_ERROR;
        }
        mon_set_error(ctx, MON_ERR_NO_SUCH_USER_MAIN); /* 047B */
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

/* ND-500: not measured. */
MonResult mon_241B_NewUser(MonContext* ctx) {
    mon_request_halt(ctx, "NewUser (241B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
