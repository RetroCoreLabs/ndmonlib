/*
 * MON 302B (194 decimal): OnEscLocalFunction (ELON)
 *
 * Normal escape and local functions for your terminal again: clears FLAGB 5ESCLOFF (NPL
 * RP-P2-MONCALLS.NPL, ELON). An ESCAPE or LOCAL kept while they were off is carried out here in
 * SINTRAN; ndmonlib does not keep one (BUGS.md M83), so there is never one to carry out.
 *
 * From an ND-100 background program on its terminal: the skip return with A 0, also when it is
 * already on (nd-lang docs/measurements/escape-local-off-2026-12-07.md, probe ELOFA, lane 2).
 * Not measured, stopped by name: a program with no terminal (NPL gives 33B) and an ND-500 program.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_302B_OnEscLocalFunction(MonContext* ctx, MonArgs_302B* a) {
    if (mon_session()->terminal_no == 0u) {
        mon_request_halt(ctx, "OnEscLocalFunction (302B) from a program with no terminal was not measured "
                              "(NPL: error 33B)");
        return MON_ERROR;
    }
    mon_set_escape_local_off(1u, false);
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_302B_OnEscLocalFunction(MonContext* ctx) {
    mon_request_halt(ctx, "OnEscLocalFunction (302B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
