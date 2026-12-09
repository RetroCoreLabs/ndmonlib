/*
 * MON 212B (138 decimal): ReentrantSegment (SREEN)
 *
 * Connects a reentrant segment to your two current segments. All modified pages of your current segments are written to the segment file before the reentrant segment is fetched. This is almost equivalent to SaveSegment followed by AttachSegment. However, ReentrantSegment is more efficient. Only the modified pages overlapping the reentrant segment are written back.
 *
 * Parameters:
 *   [I] SegmentNumber (INTEGER): input
 *
 * What SINTRAN III VSX/500 L did with it from an ND-100 background program of SYSTEM (lane 2,
 * nd-lang probes MONGD, MONGG and MONGH, segments 5, 0 and 1, A the address of the segment number;
 * nd-lang docs/measurements/moncall-334b-237b-nd100-2026-12-10.md): neither return; the program was
 * ended with "ERROR 00 AT n; ILLEGAL MONITOR CALL" and "212", as for 142B and 342B. The carved
 * MON-CALL-INDEX of L-VSX-500 (NDInsight) has no worker row for 212B. Other segment numbers, a
 * program of another user and an RT program were not measured; they get the same end, since the
 * three numbers measured gave it with no sign of a test on the number.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN) page 407.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_illegal_call.h"

/* The ND-500 entry: no ND-500 program was measured (the manual names the ND-100 only). */
MonResult mon_212B_ReentrantSegment(MonContext* ctx) {
    mon_request_halt(ctx, "ReentrantSegment (212B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): A the address of the segment number; SINTRAN III ends
 * the program as an illegal monitor call. */
MonResult mon_work_212B_ReentrantSegment(MonContext* ctx, MonArgs_212B* a) {
    mon_log(MON_LOG_INFO, "MON 212B: from an ND-100 program, segment %oB: ILLEGAL MONITOR CALL, as on lane 2",
            (unsigned)a->SegmentNumber);
    mon_nd100_illegal_monitor_call(ctx, 0212u, "ReentrantSegment (212B) from an ND-100 program: ILLEGAL MONITOR CALL, the program ends");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
