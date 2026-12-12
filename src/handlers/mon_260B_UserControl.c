/*
 * MON 260B (176 decimal): UserControl (USCNT)
 *
 * "Set user control of a device" (manual ND-860228.2 EN, name only; worker USCNT 047120B in 003-S3CP,
 * L07 carve, not read for its contract). COS-CONN-TO-E02 calls it at 131256B as LDT device, LDA value,
 * MON 260, and goes on the same way at P+1 and P+2.
 *
 * From an ND-100 background program on terminal 1 with T 1: back at P+1 with A 240B (ILLEGAL DEVICE
 * TYPE) for A 156B and A 0; T as it was (nd-lang docs/measurements/user-control-2026-12-07.md, probe
 * USCNA, lane 2). The same for T 0, 2, 5, 6, 7, 11B, 37B-44B, 77B, 100B, 400B and 177776B with A 0
 * (probe USCNB) and T 0, 2, 5, 40B, 177776B with A 156B (USCNC; nd-lang
 * docs/measurements/moncall-244b-260b-221b-nd100-2026-12-11.md). Not measured, stopped by name: another
 * terminal, an RT program, the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

MonResult mon_work_260B_UserControl(MonContext* ctx, MonArgs_260B* a) {
    const MonSession* s = mon_session();
    /* From the telnet terminal 39 the same answers as on terminal 1 (nd-lang
     * docs/measurements/user-control-other-terminal-2026-12-12.md, probe USCNA, commands USC2, lane 2). */
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "UserControl (260B) from an RT program was not measured");
        return MON_ERROR;
    }
    (void)a->DeviceNo;
    (void)a->Value;
    mon_set_error(ctx, 0240); /* measured: ILLEGAL DEVICE TYPE for every T and for A 156B and 0 */
    return MON_ERROR;
}

/* ND-500: not measured. */
MonResult mon_260B_UserControl(MonContext* ctx) {
    mon_request_halt(ctx, "UserControl (260B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
