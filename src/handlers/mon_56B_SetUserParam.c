/*
 * MON 56B (46 decimal): SetUserParam (PASET)
 *
 * Sets the five user parameters of the background user (USPAR in SINTRAN III); GetUserParam
 * (57B) reads them.
 *
 * SINTRAN III (NPL RP-P2-MONCALLS.NPL 34.37 MPASET): CALL GETP0 (the array address), MOVUS five
 * words from the caller to USPAR, 0=:ZAREG; GO RET - no error path.
 *
 * ND-100 (measured on lane 2, nd-lang probe MONUP, 2026-12-09): A the parameter list, its entry 0
 * the address of five words; back at P+1 with A 0; 57B then gave the five words, also in the next
 * program of the same log-in. The entry is mon_nd100_56B, generated from 56B_SetUserParam.yaml.
 *
 * ND-500: not measured; stopped by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

MonResult mon_56B_SetUserParam(MonContext* ctx) {
    mon_request_halt(ctx, "SetUserParam (56B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The work part: the five words into the session (MonSession.user_param). */
MonResult mon_work_56B_SetUserParam(MonContext* ctx, MonArgs_56B* a) {
    MonSession* s = mon_session();
    for (int k = 0; k < 5; k++) s->user_param[k] = (uint16_t)a->Params[k];
    mon_set_success(ctx);
    return MON_SUCCESS;
}
