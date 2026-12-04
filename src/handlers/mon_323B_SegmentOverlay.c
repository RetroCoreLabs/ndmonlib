/*
 * MON 323B (211 decimal): SegmentOverlay (SPLRE)
 *
 * Puts a reentrant segment over two page areas of a background program (manual ND-860228.2,
 * page 429). ND-100 only.
 *
 *   [I] SegmentNo  the reentrant segment; 0 none
 *   [I] Page1A1, NoPageA1   first page and page count of area 1
 *   [I] Page1A2, NoPageA2   the same for area 2
 *   [I] ClearFlag  not 0: clear the page-owner table entry of the program first
 *
 * What SINTRAN III does (SPLRE 071066B, NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL):
 * checks each area with CCHLIMS (first page above 200B, or first page + count carrying, or the
 * end above a limit in T: ERROR 15 ILLEGAL SEGMENT NUMBER, the program stopped), writes the
 * program's swap copy back when SegmentNo and RSEGM are both 0, fills or marks its page-owner
 * table entry and bitmap, moves the pages of the new segment off the background segment when
 * SegmentNo is not 0, and at the end stores SegmentNo in the RT description word RSEGM.
 *
 * Measured on lane 2 (nd-lang probe MONSO, docs/measurements/nd100-compilers-shell-2026-11-30.md
 * section 22): SegmentNo 0 with (0, 100B, 104B, 23B, 1), the same with flag 0, all 0,
 * (177B, 1, 0, 0), (0, 101B, 0, 0): P+1, A T X as loaded, D 000116B; (201B, 0, 0, 0): "ERROR 15
 * AT 57; ILLEGAL SEGMENT NUMBER", the program stopped. PLANC-100-A-I01 and -B-I01 give
 * (0, 0, 100B, 104B, 23B, 1).
 *
 * In the shells: the page-owner table, the bitmap and the swap copy do not exist, so with
 * SegmentNo 0 and RSEGM 0 the only state left is RSEGM, set to 0. A SegmentNo other than 0 with
 * RSEGM 0: the segment's own pages (SEGMENTS/<n>.SEG, mon_segments.h) are put into the
 * program's page tables through the host's ND-100 page tables (overlay() below has every source).
 * Everything else stops by name (ndmonlib BUGS.md M45): RSEGM not 0, a segment page outside both
 * areas or an area page without a segment page, an area whose end is above 200B (the limit in T
 * is not carved), and the measured
 * ERROR 15 (the shells cannot print SINTRAN's error text and stop the program the same way).
 * D is left as it was (lane 2 gave 116B to MONSO and left 23B for PLANC-100-A; not carved).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_segments.h"

#include <stdlib.h>

MonResult mon_323B_SegmentOverlay(MonContext* ctx) {
    mon_request_halt(ctx, "323B SegmentOverlay: no ND-500 form (the manual: ND-100 only)");
    return MON_ERROR;
}

/* CCHLIMS for one area: 0 inside pages 0..200B, 1 ERROR 15 (measured), 2 not measured. */
static int spl_area(uint16_t first, uint16_t count) {
    if (first > 0200u) {
        return 1;
    }
    if ((uint32_t)first + count > 0200u) {
        return 2;
    }
    return 0;
}

/* Page p of the call (0-177B) is in one of the two areas. */
static int in_areas(unsigned p, const MonArgs_323B* a) {
    const unsigned f1 = (uint16_t)a->Page1A1, n1 = (uint16_t)a->NoPageA1;
    const unsigned f2 = (uint16_t)a->Page1A2, n2 = (uint16_t)a->NoPageA2;
    return (p >= f1 && p < f1 + n1) || (p >= f2 && p < f2 + n2);
}

/* A reentrant segment over the program, as SINTRAN III does it (every step with its source):
 *  - SPLRE (RP-P2-SEGADM.NPL 071066B) takes the background segment's pages inside the two areas
 *    off that segment (2REMP, 071376B) and stores the segment in RSEGM; nothing is copied.
 *  - The page numbers of the call are logical page numbers less 100B: SPLRE compares the
 *    background pages' LOGPA with FP+100B..LP+100B (071276B, 071337B); LOGPA is page table << 6 |
 *    page, the PIT entry being at 174000B + 2*LOGPA (STPAGE 035505B: A SH 1 \/ 174000; REPT below).
 *  - STRSEG (IP-P2-SEGADM.NPL 035352B) puts the reentrant segment into the page tables with REPT
 *    (140507B, ND-110): for every page of the segment's page list the PIT entry at
 *    (LOGPA | 176000B) << 1 gets the core-map protect word AND 073777B (bit 15 write permit and
 *    bit 11 page used cleared) and the physical page (RASK REPK2, listing 10644-10704, as nd100x
 *    cpu_instr.c nd110_enter_page_table has it). REPT does not look at the areas.
 *  - The core-map protect word of a segment's page is its SGSTA (IP-P2-SEGADM.NPL 036466B:
 *    LDASG SGSTA, STATX PROTE), 160000B for a segment the commands made (lane 2).
 * So the program sees the segment's own pages, read and run, not written; a write is a protect
 * violation. Stopped by name, not carved: a segment page outside both areas (the order in which
 * the background and the reentrant entries are made decides that page), and an area page the
 * segment has no page for (the background page is taken off; what the program then finds there
 * goes through the page fault, not carved). */
static int overlay(MonContext* ctx, unsigned segno, const MonArgs_323B* a, char* why, size_t why_max) {
    uint16_t* words = NULL;
    const MonSegment* s = NULL;
    char reason[160];
    if (!ctx->nd100_segment_in_memory || !ctx->nd100_pit_write) {
        snprintf(why, why_max, "323B SegmentOverlay: reentrant segment %o; this host has no ND-100 page "
                               "tables for monitor calls (BUGS.md M45)", segno);
        return -1;
    }
    if (mon_segment_pages(segno, &words, &s, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "323B SegmentOverlay: reentrant segment %o: %s (BUGS.md M45)", segno, reason);
        return -1;
    }
    const unsigned first = s->logad >= 0100u ? s->logad - 0100u : 0u;  /* the call's page of segment page 0 */
    for (unsigned k = 0; k < s->pages; k++) {
        if (s->logad < 0100u || !in_areas(first + k, a)) {
            snprintf(why, why_max, "323B SegmentOverlay: page %o of segment %o lies outside both areas "
                                   "(the order of the page-table entries is not carved; BUGS.md M45)", k, segno);
            free(words);
            return -1;
        }
    }
    for (unsigned p = 0; p < 0200u; p++) {
        if (in_areas(p, a) && (p < first || p >= first + s->pages)) {
            snprintf(why, why_max, "323B SegmentOverlay: area page %o has no page of segment %o (what "
                                   "the program finds there is not carved; BUGS.md M45)", p, segno);
            free(words);
            return -1;
        }
    }
    uint32_t phys = 0;
    if (ctx->nd100_segment_in_memory(ctx->cpu, segno, words, s->pages, &phys, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "323B SegmentOverlay: segment %o not put in memory: %s", segno, reason);
        free(words);
        return -1;
    }
    free(words);
    for (unsigned k = 0; k < s->pages; k++) {
        const unsigned logpa = s->logad + k;
        ctx->nd100_pit_write(ctx->cpu, logpa >> 6, logpa & 077u, (uint16_t)(s->sgsta & 073777u), phys + k);
    }
    return 0;
}

MonResult mon_work_323B_SegmentOverlay(MonContext* ctx, MonArgs_323B* a) {
    char why[200];
    const uint16_t seg = (uint16_t)a->SegmentNo;
    MonRtDescription* rt = mon_session_rt(mon_session());
    const int r1 = spl_area((uint16_t)a->Page1A1, (uint16_t)a->NoPageA1);
    const int r2 = r1 != 0 ? 0 : spl_area((uint16_t)a->Page1A2, (uint16_t)a->NoPageA2);
    if (r1 == 1 || r2 == 1) {
        snprintf(why, sizeof why, "323B SegmentOverlay: first page above 200B; SINTRAN III stops the "
                                  "program with ERROR 15 ILLEGAL SEGMENT NUMBER, SEGMENT NO. %o (probe MONSO)",
                 (unsigned)seg);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (r1 == 2 || r2 == 2) {
        mon_request_halt(ctx, "323B SegmentOverlay: an area ending above page 200B is not measured "
                              "(BUGS.md M45)");
        return MON_ERROR;
    }
    if (rt->w[MON_RT_RSEGM] != 0u) {
        mon_request_halt(ctx, "323B SegmentOverlay: RSEGM not 0 (an overlay to undo) is not measured "
                              "(BUGS.md M45)");
        return MON_ERROR;
    }
    if (seg != 0u) {
        if (overlay(ctx, seg, a, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        rt->w[MON_RT_RSEGM] = seg;  /* SPLRE 071512B: D0=:RTREF.RSEGM */
        rt->kept |= MON_RT_KEPT(MON_RT_RSEGM);
        return MON_SUCCESS;
    }
    rt->w[MON_RT_RSEGM] = 0u;  /* SPLRE 071512B: D0=:RTREF.RSEGM */
    rt->kept |= MON_RT_KEPT(MON_RT_RSEGM);
    return MON_SUCCESS;
}
