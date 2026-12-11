/*
 * MON 57B (47 decimal): GetUserParam (PAGET)
 *
 * Gets the five user parameters of the background user (USPAR in SINTRAN III). SetUserParam (56B)
 * sets them; SINTRAN III sets some of them after @ENABLE-TERMINATION-HANDLING (not modelled).
 *
 * SINTRAN III (NPL RP-P2-MONCALLS.NPL 34.37 MPAGET): CALL GETP0 (the array address), MOVUS five
 * words from USPAR to the caller, 0=:ZAREG; GO RET - no error path.
 *
 * ND-100 (measured on lane 2, nd-lang probes MONUP and MONUQ, 2026-12-09): A the parameter list,
 * its entry 0 the address of five words; back at P+1 with A 0. After log-in the five words were
 * zero; after 56B they were what 56B gave, also in the next program of the same log-in. The
 * entry is mon_nd100_57B, generated from the calling: block of 57B_GetUserParam.yaml.
 *
 * ND-500: not measured (the manual has H BLOCK 5, its description 32-bit words); stopped by name.
 * A log-out sets the five words to zero (mon_session_logout; measured with MONUP and MONUQ as LANE2,
 * 2026-12-11).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

MonResult mon_57B_GetUserParam(MonContext* ctx) {
    mon_request_halt(ctx, "GetUserParam (57B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The work part: the five words of the session (MonSession.user_param). */
MonResult mon_work_57B_GetUserParam(MonContext* ctx, MonArgs_57B* a) {
    const MonSession* s = mon_session();
    for (int k = 0; k < 5; k++) a->Buff[k] = s->user_param[k];
    mon_set_success(ctx);
    return MON_SUCCESS;
}
