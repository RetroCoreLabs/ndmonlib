/*
 * MON 422B [GSWSP/GetScratchSegment]
 *
 * Connects an empty data segment to the user's domain and reserves space
 * for it on the swap file. The segment is assigned the default name
 * "SCRATCH-SEGMENT:DSEG".
 *
 * Parameters (all are pointers to 32-bit WORD on ND-500):
 *   [I] SegmentSize (W INTEGER ptr): Segment size in bytes.
 *   [I] LogSegmentNo (W INTEGER ptr): Logical segment number to use.
 *       Use 0 for system to select first available free segment.
 *   [O] RetLogSegmentNo (W INTEGER ptr): Returns the logical segment number
 *       actually selected (only written if LogSegmentNo was 0).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_session.h"

MonResult mon_422B_GetScratchSegment(MonContext* ctx) {
    uint32_t segment_size;
    uint32_t requested_segment;
    uint32_t assigned_segment;

    /* Check if callback is available */
    if (!ctx->allocate_segment) {
        /* No made-up error number: a host without a segment allocator stops by name */
        mon_request_halt(ctx, "GetScratchSegment (422B): this host gives no allocate_segment");
        return MON_ERROR;
    }

    /* Read input parameters */
    segment_size = mon_read_param_word(ctx, 0);        /* arg0: segment size in bytes */
    requested_segment = mon_read_param_word(ctx, 1);   /* arg1: requested segment number */

    mon_log(MON_LOG_DEBUG, MON_ID_422B ": IN: SegmentSize=%o, RequestedSegment=%o",
            segment_size, requested_segment);

    /* A logical segment above 37B: SINTRAN III VSX/500 L gave the error return with 174B ILLEGAL PARAMETER, the answer
     * cell not written (nd-lang probe M2G42 on lane 2, 2026-12-22: 400B through one cell for all three arguments, as
     * LINKAGE-LOAD-H02 calls it, and 40B; 37B was made). */
    if (requested_segment > 037u)
    {
        mon_log(MON_LOG_DEBUG, MON_ID_422B ": segment %oB above 37B: 174B", requested_segment);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B, M2G42 */
        return MON_ERROR;
    }

    /* Call allocation callback - pass 0xFF as sentinel to indicate "use current domain" */
    /* The callback will get the domain from cpu->CED internally */
    int rc = ctx->allocate_segment(ctx->cpu, ctx->machine, 0xFF,
                                    requested_segment, segment_size,
                                    &assigned_segment);

    if (rc != 0) {
        /* Allocation failed - set error code */
        mon_log(MON_LOG_ERROR, MON_ID_422B ": allocation failed with error %d", rc);
        mon_set_error(ctx, rc);
        return MON_ERROR;
    }

    /* 421B GetActiveSegment names the segment while the program runs (mon_program_load
     * clears the record for the next program). */
    if (assigned_segment < 32u) {
        mon_program()->scratch_segments |= 1u << assigned_segment;
    }

    /* Write output parameter: arg2 = assigned segment number */
    if (ctx->arg_count >= 3) {
        mon_write_param_word(ctx, 2, assigned_segment);
    }

    /* Log the call */
    mon_log(MON_LOG_INFO, MON_ID_422B ": OUT: SegmentSize=%o bytes, RequestedSeg=%o, AssignedSeg=%o",
            segment_size, requested_segment, assigned_segment);

    /* Set success (K=0) */
    mon_set_success(ctx);

    return MON_SUCCESS;
}
