/*
 * MON 222B (146 decimal): GetAddressArea (GBSIZ)
 *
 * Gets the size of your address area. Your address area may consist of one or two 128 Kbyte areas. This depends on the size of the background segments.
 *
 * Parameters:
 *   [O] SegmentSize (INTEGER): output
 *
 * The ND-100 form (calling.nd100 in the YAML), measured on lane 2 with probe M222A (boot 8a, 2026-12-25, as
 * SYSTEM): back at P+1 with A 200B and D T X as loaded, both with all registers 0 before the call (as SIMULA
 * N10-SIMULA-O calls it) and with 1111B 2222B 3333B 4444B. The L07 worker GBGSZ 051453B (003-S3CP) gives word 3
 * (SEGLE) of the background segment's segment-table entry (silent lane, NDInsight ae4f7179), so 200B is that
 * system's background segment size, set when SINTRAN was generated, not the program's own size. ndmonlib has no
 * CHANGE-BACKGROUND-SEGMENT-SIZE, so the size never changes here. The ND-500 form was not measured.
 */

#include "mon.h"
#include "mon_calling_gen.h"

#define GBSIZ_BACKGROUND_PAGES 0200u   /* lane 2, M222A cases 01 and 02 */

MonResult mon_work_222B_GetAddressArea(MonContext* ctx, MonArgs_222B* a) {
    (void)ctx;
    a->SegmentSize = GBSIZ_BACKGROUND_PAGES;
    return MON_SUCCESS;
}

/* ND-500: not measured, stopped by name. */
MonResult mon_222B_GetAddressArea(MonContext* ctx) {
    mon_request_halt(ctx, "GetAddressArea (222B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
