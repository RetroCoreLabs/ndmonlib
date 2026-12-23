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
 * lane 2 with nd-lang probe MONLA (SYSTEM on terminal 1, at no time in a MODE or batch job, nd-lang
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
    /* Lane 2, probe Q325 as SYSTEM (new-planc tools/image/nd100-probes/Q325.MAC, lane2-commands/Q325.cmds,
     * 2026-12-23): at @ -1 0, 5 5, -1 0; then a MODE job (with that 5 set just before): -1 0, 5 5, -1 5; at @ after
     * it: -1 5, 5 5, -1 5. So a mask set at @ before any job is not read back, a job starts at 0 and keeps what it
     * sets, and @ after the job reads the job's mask. Batch jobs were not measured. */
    if (s->mode_job_started && s->echo_job_batch)
    {
        mon_request_halt(
            ctx, "BatchModeEcho (325B) in or after a batch job is not measured"); /* BUGS.md M115 */
        return MON_ERROR;
    }
    if (mon_mode_running())
    {
        if (mask != 0177777u)
            s->batch_echo_mask = mask;
        a->OldMask = mask == 0177777u ? s->batch_echo_mask : mask; /* Q325 job: 0, 5, 5 */
    }
    else if (mask == 0177777u)
    {
        a->OldMask =
            s->mode_job_started ? s->batch_echo_mask : 0u; /* MONLA l, n, p; Q325 after: 5 */
    }
    else if (!s->mode_job_started || mask == s->batch_echo_mask)
    {
        a->OldMask = mask; /* MONLA m, o and Q325 after: A as loaded; nothing kept before a job */
    }
    else
    {
        mon_request_halt(
            ctx, "BatchModeEcho (325B) at @ after a job with a mask other than the job's is not "
                 "measured"); /* BUGS.md M115 */
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
