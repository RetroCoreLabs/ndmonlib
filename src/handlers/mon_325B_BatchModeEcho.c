/*
 * MON 325B (213 decimal): BatchModeEcho (MBECH)
 *
 * Controls echo of input and output if the program is executed in a batch or mode job. The purpose is to allow the program to communicate with the terminal in mode jobs.
 *
 * Parameters:
 *   [I/O] ControlBitmask (INTEGER): I/O
 *
 * The ND-500 entry below stops by name: no ND-500 form was measured.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_mode.h"
#include "mon_session.h"

/* The ND-500 form: not measured, stops by name (BUGS.md M115). */
MonResult mon_325B_BatchModeEcho(MonContext* ctx) {
    mon_request_halt(ctx, "BatchModeEcho (325B) from an ND-500 program is not built");
    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML; the manual's MAC example: LDA CTRL, MON 325), measured on
 * lane 2 with nd-lang probe MONHA (SYSTEM on terminal 1, at no time in a MODE or batch job, nd-lang
 * docs/measurements/moncall-217b-67b-325b-nd100-2026-12-10.md): back at P+1 always, D T X as loaded.
 *   A -1 (read the mask of the previous batch or MODE job)   A 0
 *   A 5 (set)                                                 A 5, as loaded
 *   A -1 straight after the 5                                 A 0 (not the 5 just set)
 *   A 0, then A -1                                            A 0, A 0
 * What a mask does is in a batch or MODE job, and that was not measured. So: the call made inside a
 * MODE or batch job stops by name; -1 after a MODE job ran in this session stops by name (what it
 * gives then was not measured); a mask other than 0 is kept in MonSession.batch_echo_mask, and a MODE
 * job started while one is kept stops by name (mon_mode_begin). BUGS.md M115. */
MonResult mon_work_325B_BatchModeEcho(MonContext* ctx, MonArgs_325B* a) {
    MonSession* s = mon_session();
    const uint16_t mask = (uint16_t)a->ControlBitmask;
    if (mon_mode_running()) {
        mon_request_halt(ctx, "BatchModeEcho (325B) inside a MODE or batch job is not built"); /* BUGS.md M115 */
        return MON_ERROR;
    }
    if (mask == 0177777u) {
        if (s->mode_job_started) {
            mon_request_halt(ctx, "BatchModeEcho (325B) asking for the mask after a MODE or batch job ran is "
                                  "not built"); /* BUGS.md M115 */
            return MON_ERROR;
        }
        a->OldMask = 0u;   /* MONHA l, n, p */
    } else {
        s->batch_echo_mask = mask;
        a->OldMask = mask;  /* MONHA m, o: A as loaded */
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
