/*
 * MON 164B (116 decimal): SaveSegment (WSEG)
 *
 * Saves a segment in the ND-100. All pages in physical memory which have been changed, are written back to the disk.
 *
 * Parameters:
 *   [I] SegmentNumber (INTEGER2): input
 *
 * What SINTRAN III VSX/500 L did (lane 2, nd100x debugger, 2026-12-22; nd-lang
 * docs/measurements/moncall-164b-dmac-lane2-2026-12-22.md; BUGS.md M181): DMAC-1915E's )9TSS makes two
 * 164B calls, both for segment 7, and each comes back at P+1 with the registers as loaded. Segment 7 there
 * is S3DMAC, SINTRAN's own segment for DMAC: )9TSS writes DMAC's segment back to disc. sintranx runs DMAC
 * from a :PROG file and has no S3DMAC, so there is nothing for this call to write: segment 7 answers as
 * lane 2 did and writes nothing (Ronny's question 32 on the nd-lang plan page, answered through the
 * coordinator). Any other segment stops by name: what SINTRAN does for it (WSEG 071537B in
 * RP-P2-SEGADM.NPL: errors 15 and 16, the write of the changed pages) is read in the NPL, not measured.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN) page 423.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"

/* The ND-500 entry: no ND-500 program was measured. */
MonResult mon_164B_SaveSegment(MonContext* ctx) {
    mon_request_halt(ctx, "SaveSegment (164B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): A the address of a list whose word 0 is the address of
 * the segment number. */
MonResult mon_work_164B_SaveSegment(MonContext* ctx, MonArgs_164B* a) {
    if (a->SegmentNumber != 7u) {
        mon_request_halt(ctx, "SaveSegment (164B) from an ND-100 program for a segment other than 7 (S3DMAC) "
                              "was not measured on SINTRAN III");
        return MON_ERROR;
    }
    mon_log(MON_LOG_INFO, "MON 164B: segment 7 (S3DMAC, SINTRAN's DMAC segment): sintranx has no such segment, "
                          "nothing written, back at P+1 as on lane 2");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
