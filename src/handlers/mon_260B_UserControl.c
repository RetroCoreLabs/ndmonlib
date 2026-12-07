/*
 * MON 260B (176 decimal): UserControl (USCNT)
 *
 * "Set user control of a device" (manual ND-860228.2 EN, name only; worker USCNT 047120B in 003-S3CP,
 * L07 carve, not read for its contract). COS-CONN-TO-E02 calls it at 131256B as LDT device, LDA value,
 * MON 260, and goes on the same way at P+1 and P+2.
 *
 * From an ND-100 background program on terminal 1 with T 1: back at P+1 with A 240B (ILLEGAL DEVICE
 * TYPE) for A 156B and A 0; T as it was (nd-lang docs/measurements/user-control-2026-12-07.md, probe
 * USCNA, lane 2). Not measured, stopped by name: any other T, another terminal, an RT program, the
 * ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

MonResult mon_work_260B_UserControl(MonContext* ctx, MonArgs_260B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL || s->terminal_no != 1u || a->DeviceNo != 1u) {
        mon_request_halt(ctx, "UserControl (260B) other than of device 1 from a background program on "
                              "terminal 1 was not measured");
        return MON_ERROR;
    }
    (void)a->Value;
    mon_set_error(ctx, 0240); /* measured: ILLEGAL DEVICE TYPE for A 156B and 0 */
    return MON_ERROR;
}

/* ND-500: not measured. */
MonResult mon_260B_UserControl(MonContext* ctx) {
    mon_request_halt(ctx, "UserControl (260B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
