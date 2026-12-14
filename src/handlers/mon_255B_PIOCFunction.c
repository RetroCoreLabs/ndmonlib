/*
 * MON 255B (173 decimal): PIOCFunction (PIOCM)
 *
 * PIOC is a programmable input and output processor primarily used in data communication to handle networks like X.25 and Ethernet. It is controlled via a monitor call from SINTRAN III. More details, functions, and examples are provided in the PIOC Software Guide (ND-860161). PIOC is based on an MC 68000 processor. A PLANC compiler is available for PIOC.
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER): input
 *   [I] SlotNo (INTEGER): input
 *   [I] FuncNo (INTEGER): input
 *   [I] Message (INTEGER): input
 *   [I] SegNo (INTEGER): input
 *   [I] PageNo (INTEGER): input
 *   [O] Status (INTEGER): output
 *
 * ND-100: functions 5 and 7 by user SYSTEM as lane 2 answered them (mon_work_255B below); the rest stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"   /* user, rt_program */
#include <string.h>

MonResult mon_255B_PIOCFunction(MonContext* ctx) {
    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 1, "SlotNo");
    MON_LOG_IN_WORD(ctx, 2, "FuncNo");
    MON_LOG_IN_WORD(ctx, 3, "Message");
    MON_LOG_IN_WORD(ctx, 4, "SegNo");
    MON_LOG_IN_WORD(ctx, 5, "PageNo");

    /* The manual's compatibility box: ND-100 only. From an ND-500 program nothing was measured. */
    mon_request_halt(ctx, "PIOCFunction (255B) from an ND-500 program was not measured");
    return MON_ERROR;
}

/* The ND-100 work part (the generated entry mon_nd100_255B: A the logical device, T the function,
 * back at P+1 with the status in T). Measured from an ND-100 program (nd-lang probe MPIO, lane 2,
 * SYSTEM on terminal 1, a background program, 2026-12-14): device 2240B with function 7 (stop the
 * PIOC) and 5 (unload all segments), and 2241B with function 7, gave T 177746B (-32B, Illegal LDN),
 * A and X as loaded. These are the calls of (TCP-IP)PO-STOP-D02 (its addresses 513B and 500B). The
 * lane-2 machine has no PIOC, and sintranx has none: no logical device is a PIOC here, so the
 * answer for any device is the one measured for a device that is no PIOC. Another user, an RT
 * program and the functions 0-4 and 6 were not measured (the manual's -10B "No privilege" and the
 * order of the checks are not known) and stop by name. */
MonResult mon_work_255B_PIOCFunction(MonContext* ctx, MonArgs_255B* a) {
    const MonSession* s = mon_session();
    if ((a->FuncNo != 5u && a->FuncNo != 7u) || s->rt_program != NULL || strcmp(s->user, "SYSTEM") != 0) {
        mon_request_halt(ctx, "PIOCFunction (255B): only functions 5 and 7 by user SYSTEM from a background "
                              "program were measured");
        return MON_ERROR;
    }
    a->Status = 0177746u;   /* -32B Illegal LDN: measured (MPIO) */
    mon_set_success(ctx);
    return MON_SUCCESS;
}
