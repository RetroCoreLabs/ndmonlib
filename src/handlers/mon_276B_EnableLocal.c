/*
 * MON 276B (190 decimal): EnableLocal (ELOFU)
 *
 * Enables the user's own handling of the LOCAL key: A holds the handler's address (manual MAC example
 * "LDA (LOC; MON 276"). NPL RP-P2-MONCALLS.NPL ELOFU: ZAREG=:X.LUSADD, FLAGB BONE 5LCHAR, skip, A 0.
 *
 * From an ND-100 background program on terminal 1: the skip return with A 0, also twice in a row
 * (nd-lang docs/measurements/local-function-2026-12-07.md, probe LOCFA, lane 2). The handler is kept
 * (mon_set_local_handler). The LOCAL character typed then sends the program to the handler in a 267B, 1B or
 * 310B wait and while it computes (probes LOCFB, LOCFC, LOCFD, LOCFF), and does nothing in an XFRCV wait
 * (LOCFE); mon_console_local_to_handler.
 * On terminal 39 the same: 276B the skip return with A 0, and the NUL (its local character, 230B) typed in
 * a 267B wait sent the program to the handler with the same registers
 * (nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md, LOCFA and LOCFB there).
 * Not measured, stopped by name: a program with no terminal (NPL: 33B), an RT program, the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_276B_EnableLocal(MonContext* ctx, MonArgs_276B* a) {
    const MonSession* s = mon_session();
    if (s->terminal_no == 0u || s->rt_program != NULL) {
        mon_request_halt(ctx, "EnableLocal (276B) from an RT program or a program with no terminal was not measured");
        return MON_ERROR;
    }
    mon_set_local_handler(1u, true, (uint16_t)(a->ProgramAddress & 0xFFFFu));
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_276B_EnableLocal(MonContext* ctx) {
    mon_request_halt(ctx, "EnableLocal (276B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
