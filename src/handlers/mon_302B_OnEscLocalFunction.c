/*
 * MON 302B (194 decimal): OnEscLocalFunction (ELON)
 *
 * Normal escape and local functions for your terminal again: clears FLAGB 5ESCLOFF (NPL
 * RP-P2-MONCALLS.NPL, ELON). An ESCAPE or LOCAL kept while they were off is carried out here in
 * SINTRAN, and here: an ESCAPE typed while it was off ends the program at this call (nd-lang probe M2EL,
 * lane 2; BUGS.md M83). A LOCAL kept while they were off, with a 276B handler on, goes on at the handler
 * here: nd-lang probe M2LO on lane 2 (boot 532) printed its letter before the 302B, then the handler's line,
 * and the 302B's own N or S never came. At the handler A was 0 and D T X L as at the 302B call (A 0, D 3777B,
 * T 1, X 27514B, L 33B; the probe loaded D T X and L was the address of the MON).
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
    if (mon_session()->escape_kept && mon_session()->local_kept)
    {
        mon_request_halt(ctx, "OnEscLocalFunction (302B) with both an ESCAPE and a LOCAL kept while they "
                              "were off was not measured");
        return MON_ERROR;
    }
    if (mon_session()->local_kept)
    {
        mon_session()->local_kept = false;
        if (!mon_get_local_handler_enabled(1u))
        {
            mon_request_halt(ctx, "OnEscLocalFunction (302B) after a LOCAL kept while it was off, with the "
                                  "276B handler turned off since, was not measured");
            return MON_ERROR;
        }
        /* M2LO: on at the handler, the call does not come back; A 0, T X L as at the call (D and B stay). */
        const MonCallRegisters* r = &mon_program()->call;
        if (!r->valid)
        {
            mon_request_halt(ctx, "OnEscLocalFunction (302B) after a kept LOCAL: the call's registers are "
                                  "not known");
            return MON_ERROR;
        }
        const uint16_t at = mon_get_local_handler_address(1u);
        ctx->escape_to_handler = 1;
        ctx->escape_p = at;
        ctx->escape_a = 0u;
        ctx->escape_t = r->t;
        ctx->escape_x = r->x;
        ctx->escape_l = r->l;
        return MON_SUCCESS;
    }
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
