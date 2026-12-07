/*
 * MON 277B (191 decimal): DisableLocal (DLOFU)
 *
 * Disables the user's own handling of the LOCAL key. NPL RP-P2-MONCALLS.NPL DLOFU: FLAGB BZERO 5LCHAR
 * BZERO 5WLOC, skip, A 0.
 *
 * From an ND-100 background program on terminal 1: the skip return with A 0, with and without a 276B
 * before, twice in a row too (nd-lang docs/measurements/local-function-2026-12-07.md, probe LOCFA,
 * lane 2). Not measured, stopped by name: a program with no terminal (NPL: 33B), an RT program, the
 * ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_277B_DisableLocal(MonContext* ctx, MonArgs_277B* a) {
    const MonSession* s = mon_session();
    if (s->terminal_no == 0u || s->rt_program != NULL) {
        mon_request_halt(ctx, "DisableLocal (277B) from an RT program or a program with no terminal was not measured");
        return MON_ERROR;
    }
    mon_set_local_handler(1u, false, 0u);
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_277B_DisableLocal(MonContext* ctx) {
    mon_request_halt(ctx, "DisableLocal (277B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
