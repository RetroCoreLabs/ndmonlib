/*
 * MON 133B (91 decimal): ExitFromSegment (MEXIT)
 *
 * Exchanges one or both current segments. Commonly used to return after the monitor call JumpToSegment. ChangeSegment may be used instead of JumpToSegment and ExitFromSegment. The segment numbers are restricted to 8-bits (values 0-255). Use SegmentFunction (MON 341) with version K of SINTRAN III.
 *
 * Parameters:
 *   [I] SegmentNumber (INTEGER): input
 *
 * AUTO-GENERATED STUB - Implementation required
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_illegal_call.h"
#include "mon_session.h"

#include <string.h>

/* The ND-100 form (calling.nd100 in the YAML): T the segments, L the return address. From a background program of
 * SYSTEM on terminal 1, SINTRAN III VSX/500 L ended the program at the call with "ERROR 00 AT n; ILLEGAL MONITOR
 * CALL" / "133" and the Runtime System report on the error device, for T 0, 177777B and 001002B (nd-lang probes
 * M133A, M133B, M133C, lane 2, 2026-12-24, MON lane low boot 3; DMAC-1915E had the same end at 136723B). The
 * refusal comes before MEXIT (RP-P2-SEGADM.NPL 066410B) looks at the segments, since MEXIT's own errors are 9ERRA
 * 15, 16 and 42 and none of them came. Where SINTRAN III makes that refusal was not found in the NPL tree (GOTAB[133]
 * is MFELL in MP-P2-2.NPL). Another user and an RT program were not measured and stop by name. */
MonResult mon_work_133B_ExitFromSegment(MonContext* ctx, MonArgs_133B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL || strcmp(s->user, "SYSTEM") != 0) {
        mon_request_halt(ctx, "ExitFromSegment (133B) from an ND-100 program: only a background program of SYSTEM "
                              "was measured");
        return MON_ERROR;
    }
    mon_log(MON_LOG_INFO, "MON 133B: from an ND-100 program, T %06oB: ILLEGAL MONITOR CALL, as on lane 2",
            (unsigned)(uint16_t)a->SegmentNumber);
    mon_nd100_illegal_monitor_call(ctx, 0133u,
                                   "ExitFromSegment (133B) from an ND-100 program: ILLEGAL MONITOR CALL, the program ends");
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_133B_ExitFromSegment(MonContext* ctx) {
    /* TODO: Implement ExitFromSegment (MEXIT) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "SegmentNumber");

    /* Implementation goes here */

    /* Set error - not yet implemented */
    mon_set_error(ctx, -1);

    return MON_ERROR;
}
