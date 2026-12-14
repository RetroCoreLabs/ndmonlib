/*
 * MON 167B (119 decimal): AttachSegment (REENT)
 *
 * Attaches a reentrant segment to the program's two current segments (manual ND-860228.2).
 *
 *   [I] SegmentNumber  the reentrant segment; 0 none
 *
 * What SINTRAN III does (REENT 067623B, NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL
 * section 36.8; the L07 carve's MON-CALL-INDEX.md names the same worker, no mon-analysis folder):
 * GET1 reads the one parameter. SegmentNumber 0 skips every check: CLRBMAP of the RT description,
 * then RTREF.RSEGM := 0. Not 0: LEGSEG (above SGMAX or 1: ERROR 15 ILLEGAL SEGMENT NUMBER; segment
 * status 0 or the inhibit flag: ERROR 16 SEGMENT NOT LOADED), not a demand segment: ERROR 45 NOT
 * DEMAND SEGMENTS, one of the program's own two segments: back at once, RLEGSEG (a background
 * program: only page tables 1 and 2, ring 0), WIPCHECK, the overlap checks (ERROR 42), then
 * RSEGM := the segment.
 *
 * Measured on lane 2 (nd-lang probes M33A, M33B, M33C, SYSTEM, a background program;
 * docs/measurements/mon33-lane2-2026-12-14.md section 1):
 *   0      P+1, A D T X as loaded, nothing printed;
 *   377B   CR LF, "  ERROR 16 AT     11; SEGMENT NOT LOADED", CR LF, "SEGMENT NO.:     377",
 *          CR LF, CR LF, the program ended;
 *   130B   (BACKUP-SYSTEM-I, reentrant) attached over the program's own pages: the program ended
 *          with " - STACK OVERFLOW AT 000624B".
 *
 * Built: SegmentNumber 0 with no reentrant segment attached (RSEGM 0). Everything else stops by
 * name (BUGS.md M151): 0 with a segment attached (its pages would go back to the program's own,
 * as 323B's undo does), and every number not 0 - the shells keep no table of which SINTRAN
 * segments are loaded, so the ERROR 16 of M33B cannot be told from an attach.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

#include <stdio.h>

/* No ND-500 form: the manual's assembly_500 example is "Not available." */
MonResult mon_167B_AttachSegment(MonContext* ctx) {
    mon_request_halt(ctx, "167B AttachSegment: no ND-500 form (the manual: not available on the ND-500)");
    return MON_ERROR;
}

MonResult mon_work_167B_AttachSegment(MonContext* ctx, MonArgs_167B* a) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    const unsigned seg = (unsigned)(uint16_t)a->SegmentNumber;
    MonRtDescription* rt = mon_session_rt(mon_session());
    const unsigned attached = rt ? (unsigned)rt->w[MON_RT_RSEGM] : 0u;
    if (seg == 0u && attached == 0u) {
        /* REENT: D0 = 0 skips the checks; RSEGM is already 0 (M33A: P+1, nothing changed) */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (seg == 0u) {
        snprintf(reason, sizeof reason, "167B AttachSegment: SegmentNumber 0 with reentrant segment %oB attached "
                 "(RSEGM := 0 and the pages back): not measured", attached);
    } else {
        /* SINTRAN III gave ERROR 16 for 377B and attached 130B (nd-lang probes M33B, M33C) */
        snprintf(reason, sizeof reason, "167B AttachSegment: segment %oB: not built (SINTRAN III gives ERROR 16 "
                 "SEGMENT NOT LOADED or attaches it, and which segments it has loaded is not kept)", seg);
    }
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}
