/*
 * MON 201B (129 decimal): HDLCfunction (MHDLC)
 *
 * Performs various HDLC functions. A HDLC is a high-level data link to another computer. You may send data, receive data, and control HDLC. Data is sent as Driver Control Blocks (DCB). This monitor call is also used by X.21 to transfer DCBs between the user programs and the X.21 driver. The system uses the Logical Device Number to distinguish between HDLC and X.21.
 *
 * Parameters:
 *   [I] Func (INTEGER): input
 *   [I] DevNo (INTEGER): input
 *   [IO] Buffer (ARRAY): in/out
 *   [IO] USize (INTEGER): in/out
 *   [I] MSize (INTEGER): input
 *   [O] Status (INTEGER): output
 *
 * AUTO-GENERATED STUB - Implementation required
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"   /* rt_program */

#include <stdio.h>

MonResult mon_201B_HDLCfunction(MonContext* ctx) {
    /* TODO: Implement HDLCfunction (MHDLC) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "Func");
    MON_LOG_IN_WORD(ctx, 1, "DevNo");
    MON_LOG_IN_WORD(ctx, 2, "Buffer");
    MON_LOG_IN_WORD(ctx, 3, "USize");
    MON_LOG_IN_WORD(ctx, 4, "MSize");

    /* Implementation goes here */

    /* Set error - not yet implemented */
    mon_set_error(ctx, -1);

    return MON_ERROR;
}

/* The ND-100 work part (the generated entry mon_nd100_201B: A the address of the list Func, DevNo, Buffer, USize,
 * MSize). Measured on SINTRAN III VSX/500 L on nd100x (lane 2), SYSTEM on terminal 1, nd-lang probe MPEL, 2026-12-18
 * (nd-lang docs/measurements/mon37-lane2-2026-12-14.md section 6): send (0) and receive (1) on devices 1363B, 1365B
 * and 1371B - the devices PICDISP-07/08/09 ask for, which 122B does not reserve (A 177777B, probes MPEA, MPEK) - came
 * back at once at P+1 with A 177776B and USize as it was; function 7 on 1363B with A 177770B. The manual's codes are
 * 2 "illegal LDN" and 10B "illegal function"; that A holds them negated is read from these answers only. Any other
 * device or function, and an RT program, were not measured and stop by name. */
MonResult mon_work_201B_HDLCfunction(MonContext* ctx, MonArgs_201B* a) {
    const uint32_t dev = a->DevNo;
    const int measured_dev = dev == 01363u || dev == 01365u || dev == 01371u;
    if (measured_dev && mon_session()->rt_program == NULL) {
        if (a->Func <= 1u) {
            a->Status = 0177776u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (a->Func == 7u && dev == 01363u) {
            a->Status = 0177770u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    char why[160];
    snprintf(why, sizeof why, "HDLCfunction (201B) from an ND-100 program: function %oB on device %oB (USize %oB, "
             "MSize %oB) not measured", (unsigned)a->Func, (unsigned)dev, (unsigned)a->USize, (unsigned)a->MSize);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
