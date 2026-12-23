/*
 * MON 242B (162 decimal): OldUser (RUSCN)
 *
 * The user the session logged in as again; nothing when there was no 241B. From an ND-100 program
 * the skip return with A 0 each time (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_password.h"
#include "mon_session.h"

#include <stdio.h>

MonResult mon_work_242B_OldUser(MonContext* ctx, MonArgs_242B* a) {
    MonSession* s = mon_session();
    (void)a;
    if (s->old_user[0] != '\0') {
        /* the enter moves back to the user logged in, its time left (mon_session_back_user) */
        if (mon_session_back_user(s, s->old_user) != MON_PASSWORD_OK)
        {
            mon_request_halt(ctx,
                             "OldUser (242B): the user logged in is not to be had from USERS.JSON");
            return MON_ERROR;
        }
        s->old_user[0] = '\0';
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_242B_OldUser(MonContext* ctx) {
    mon_request_halt(ctx, "OldUser (242B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
