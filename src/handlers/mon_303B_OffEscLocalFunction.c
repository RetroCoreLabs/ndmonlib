/*
 * MON 303B (195 decimal): OffEscLocalFunction (ELOFF)
 *
 * Delays the escape and local functions for your terminal: sets FLAGB 5ESCLOFF of the terminal
 * (NPL RP-P2-MONCALLS.NPL, ELOFF: "X.FLAGB BONE 5ESCLOFF; MIN ZPREG", A 0).
 *
 * From an ND-100 background program on its terminal: the skip return with A 0, also when it is
 * already off (nd-lang docs/measurements/escape-local-off-2026-12-07.md, probe ELOFA, lane 2).
 * Not measured, stopped by name: a program with no terminal (NPL gives 33B) and an ND-500 program.
 * Not built: the delay itself, an ESCAPE typed while it is set (BUGS.md M83).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_303B_OffEscLocalFunction(MonContext* ctx, MonArgs_303B* a) {
    if (mon_session()->terminal_no == 0u) {
        mon_request_halt(ctx, "OffEscLocalFunction (303B) from a program with no terminal was not measured "
                              "(NPL: error 33B)");
        return MON_ERROR;
    }
    /* Device 1 is the own terminal (the terminal state is kept per logical device). */
    mon_set_escape_local_off(1u, true);
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_303B_OffEscLocalFunction(MonContext* ctx) {
    mon_request_halt(ctx, "OffEscLocalFunction (303B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
