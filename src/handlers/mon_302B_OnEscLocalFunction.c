/*
 * MON 302B (194 decimal): OnEscLocalFunction (ELON)
 *
 * Normal escape and local functions for your terminal again: clears FLAGB 5ESCLOFF (NPL
 * RP-P2-MONCALLS.NPL, ELON). An ESCAPE or LOCAL kept while they were off is carried out here in
 * SINTRAN, and here: an ESCAPE typed while it was off ends the program at this call (nd-lang probe M2EL,
 * lane 2; BUGS.md M83). A kept LOCAL is not built.
 *
 * From an ND-100 background program on its terminal: the skip return with A 0, also when it is
 * already on (nd-lang docs/measurements/escape-local-off-2026-12-07.md, probe ELOFA, lane 2).
 * Not measured, stopped by name: a program with no terminal (NPL gives 33B) and an ND-500 program.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"
#include "mon_file_table.h" /* mon_end_program */

MonResult mon_work_302B_OnEscLocalFunction(MonContext* ctx, MonArgs_302B* a) {
    if (mon_session()->terminal_no == 0u) {
        mon_request_halt(ctx, "OnEscLocalFunction (302B) from a program with no terminal was not measured "
                              "(NPL: error 33B)");
        return MON_ERROR;
    }
    mon_set_escape_local_off(1u, false);
    if (mon_session()->escape_kept)
    {
        /* An ESCAPE was typed while 303B had it off (FLAGB 5WESC): carried out here. Lane 2 (nd-lang
         * probe M2EL): the call did not come back, no USER BREAK line was written, and the @ prompt
         * came; NPL ELON goes to XBRTWT, the system's escape handling, when no user escape handler is
         * on. With 300B's handler on, NPL goes on at the handler; that was not measured. */
        mon_session()->escape_kept = false;
        if (mon_get_user_escape_enabled(1u))
        {
            mon_request_halt(
                ctx, "OnEscLocalFunction (302B) after an ESCAPE kept while it was off, with a user "
                     "escape handler on (300B), was not measured");
            return MON_ERROR;
        }
        mon_end_program(
            ctx, "OnEscLocalFunction (302B): the ESCAPE kept while escape and local were off "
                 "ends the program");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_302B_OnEscLocalFunction(MonContext* ctx) {
    mon_request_halt(ctx, "OnEscLocalFunction (302B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
