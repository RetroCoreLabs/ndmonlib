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
 * (177B, 1, 0, 0), (0, 101B, 0, 0): P+1, A T X as loaded; (201B, 0, 0, 0): "ERROR 15
 * AT 57; ILLEGAL SEGMENT NUMBER", the program stopped. PLANC-100-A-I01 and -B-I01 give
 * (0, 0, 100B, 104B, 23B, 1).
 *
 * In the shells, through the host's ND-100 page tables (MonContext hooks): SegmentNo 0 and RSEGM
 * 0 writes the program's swap copy and sets RSEGM 0; a SegmentNo with RSEGM 0 points the area
 * pages at the segment's own pages (SEGMENTS/<n>.SEG, mon_segments.h; overlay() below has every
 * source); SegmentNo 0 with RSEGM not 0 gives those pages the swap copy back (undo(), measured
 * with probe MONSO2); a SegmentNo with RSEGM not 0 (a segment over another one) gives the old area
 * pages that are not in the new areas the swap copy back and points the new area pages at the new
 * segment's own pages (measured with probes MONSO5 and MONSO7, see the handler); in both cases a page the
 * program has its own copy of (a write made it, WREENT) keeps that copy (probe MONSO8). The page-owner
 * table and the bitmap are SINTRAN's bookkeeping for its swapper and are not kept. Everything else
 * stops by name (ndmonlib BUGS.md M45): an area page without a segment page, the same segment over other
 * areas with a page in both the program has its own copy of, and the ERROR 15 of an area whose first page
 * or end is above page 200B (CCHLIMS, carved in spl_area; the shells cannot print SINTRAN's error text and
 * stop the program the same way).
 * The parameter list is read through MonNd100.read_list_word, the alternative page table as SINTRAN's GET6
 * reads it (mon_calling.h): after MON 33B a 1-bank program's list comes from page table 2 (nd-lang probes
 * ESPLG, ESPLH, ESPLI on lane 2, docs/measurements/core-round30-2026-12-14.md section 1).
 * D is left as it was: lane 2 boot 516 logged D 001111B back as loaded, and SPLRE never writes the saved D. The
 * 116B probe MONSO printed was its own letter "N" (STD RD stores A, then D; BUGS.md M45).
 */

#include "mon.h"
#include "mon_illegal_call.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_segments.h"
#include "mon_terminal_state.h"

#include <stdlib.h>
#include <string.h>

MonResult mon_323B_SegmentOverlay(MonContext* ctx) {
    mon_request_halt(ctx, "323B SegmentOverlay: no ND-500 form (the manual: ND-100 only)");
    return MON_ERROR;
}

/* CCHLIMS for one area: 0 inside pages 0..200B, 1 ERROR 15. The L07 carve (NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/025-S3IRPIT/025-S3IRPIT.asm):
 *   071027B RADD SA DD        D := first + count
 *   071030B BSKP ZRO SSC      a carry: ERROR 15
 *   071032B LDT 25            T := word 071057B = 000200B (the limit the NPL source leaves to the caller)
 *   071033B SKP IF DT MGRE SA first above 200B: ERROR 15
 *   071035B SKP IF DT MGRE SD first + count above 200B: ERROR 15
 * Measured on lane 2 with probe MONSO: (0, 101B) P+1, (201B, 0) ERROR 15. */
static int spl_area(uint16_t first, uint16_t count) {
    const uint32_t end = (uint32_t)first + count;
    if (end > 0177777u || first > 0200u || end > 0200u) {
        return 1;
    }
    return 0;
}

/* Page p of the call (0-177B) is in one of the two areas. */
static int in_areas(unsigned p, const MonArgs_323B* a) {
    const unsigned f1 = (uint16_t)a->Page1A1, n1 = (uint16_t)a->NoPageA1;
    const unsigned f2 = (uint16_t)a->Page1A2, n2 = (uint16_t)a->NoPageA2;
    return (p >= f1 && p < f1 + n1) || (p >= f2 && p < f2 + n2);
}

/* The page table and entry of the call's page p (0-177B): LOGPA = p + 100B = page table << 6 | page.
 * SPLRE compares the background pages' LOGPA with FP+100B..LP+100B (071276B, 071337B); the PIT
 * entry of a LOGPA is at 174000B + 2*LOGPA (STPAGE 035505B: A SH 1 \/ 174000). */
static unsigned pit_of(unsigned p) { return (p + 0100u) >> 6; }
static unsigned entry_of(unsigned p) { return (p + 0100u) & 077u; }

/* Page p goes back to the program and its swap copy was never written. On lane 2 such a page read words no one in
 * the run wrote (nd-lang five-page probes MONSV, MONSW, MONSX,
 * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 7: 011546B in page 1, 044602B in page 2,
 * 172761B in page 3, 050055B in page 4, the same word in each page across programs, run as a subsystem and as a
 * file). The page is usable: 222 written into it read back 222 (MONSV case 3), and SINTRAN III L drew NOTIS-BG's
 * menu after its program read a file into such a page (117B into 002000B, call page 101B; nd-lang
 * docs/measurements/notis-bg-start-lane2-2026-12-14.md). Those words are the terminal's background segment on the
 * disc, the swap copy the last program on the terminal wrote (nd-lang probes MONFW and MONSW,
 * docs/measurements/reentrant-unwritten-page-2026-12-22.md: 000000B on a fresh pack, MONFW's 062002B and 062004B
 * after MONFW wrote its swap copy). The page faults that fill the page tables after SPLRE are not carved. Here the
 * entry goes back to the program's own page with those words (the host's nd100_page_unwritten; BUGS M139). */
static int swap_never_written(MonContext* ctx, unsigned p, char* why, size_t why_max) {
    char reason[160];
    if (!ctx->nd100_page_unwritten) {
        snprintf(why, why_max, "323B SegmentOverlay: page %o goes back to the program with no swap copy written; "
                               "this host cannot give it such a page", p); /* BUGS.md M45 */
        return -1;
    }
    if (ctx->nd100_page_unwritten(ctx->cpu, pit_of(p), entry_of(p), reason, sizeof reason) != 0) {
        snprintf(why, why_max, "323B SegmentOverlay: page %o not given back: %s", p, reason);
        return -1;
    }
    return 0;
}

/* A reentrant segment over the program (every step with its source):
 *  - SPLRE (RP-P2-SEGADM.NPL 071066B) takes the background segment's pages inside the two areas
 *    off that segment (2REMP, 071376B) and stores the segment in RSEGM; nothing is copied.
 *  - STRSEG (IP-P2-SEGADM.NPL 035352B) enters the reentrant segment with REPT (140507B, ND-110):
 *    each page table entry gets the core-map protect word AND 073777B (bit 15 write permit and
 *    bit 11 page used cleared) and the physical page (RASK REPK2, listing 10644-10704, as nd100x
 *    cpu_instr.c nd110_enter_page_table has it). The protect word of a segment's page is its SGSTA
 *    (IP-P2-SEGADM.NPL 036466B: LDASG SGSTA, STATX PROTE), 160000B for a segment the commands made.
 *  - Measured on lane 2 (nd-lang probe MONSO2, DS1D over pages 60B-67B): a word in the area reads
 *    DS1D's word at that address; DS1D pages outside the areas are not seen there - the program's
 *    own words stay (page 54B and its code page 0). So only the area pages are entered here.
 * So the program sees the segment's own pages, read and run, not written; a write is a protect
 * violation, which SINTRAN takes in IIC02 and WREENT: the program gets its own copy of that page
 * (mon_nd100_protect_violation below). keep_own: the same segment again over the same areas (see the loop).
 * drop_own: the same segment again over other areas: every area page gets the segment's page, a copy the program
 * has of it too (nd-lang probe MONSQ case 4, docs/measurements/reentrant-subsystem-other-segment-2026-12-11.md section 2:
 * page 2, written under the segment and in both the old and the new areas, read the segment's word 051002B). */
static int overlay(MonContext* ctx, unsigned segno, const MonArgs_323B* a, bool keep_own, bool drop_own, char* why,
                   size_t why_max) {
    uint16_t* words = NULL;
    const MonSegment* s = NULL;
    char reason[160];
    /* nd100_pit_read too: the loop below reads each area page's entry for the program's own copy (WPM); without it
     * that test was left out and the call still gave P+1 (BUGS M214) */
    if (!ctx->nd100_segment_in_memory || !ctx->nd100_pit_write || !ctx->nd100_pit_read) {
        snprintf(why, why_max, "323B SegmentOverlay: reentrant segment %o; this host has no ND-100 page "
                               "tables for monitor calls", segno); /* BUGS.md M45 */
        return -1;
    }
    if (mon_segment_pages(segno, &words, &s, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "323B SegmentOverlay: reentrant segment %o: %s", segno, reason); /* BUGS.md M45 */
        return -1;
    }
    if (s->logad < 0100u) {
        snprintf(why, why_max, "323B SegmentOverlay: segment %o has LOGAD %o (not measured)", /* BUGS.md M45 */
                 segno, s->logad);
        free(words);
        return -1;
    }
    const unsigned first = s->logad - 0100u;  /* the call's page of segment page 0 */
    uint32_t phys = 0;
    if (ctx->nd100_segment_in_memory(ctx->cpu, segno, words, s->pages, &phys, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "323B SegmentOverlay: segment %o not put in memory: %s", segno, reason);
        free(words);
        return -1;
    }
    free(words);
    for (unsigned p = 0; p < 0200u; p++) {
        /* An area page past the segment's pages stays the program's own page: on lane 2 (nd-lang probe MONST run
         * as the file PMONST, docs/measurements/reentrant-subsystem-start-2026-12-09.md section 6) the one-page
         * segment STG over pages 0-77B left 140000B and 100000B reading what they read before the call; no swap
         * copy had been written. With a swap copy written it comes back from it: nd-lang probe M2SP (BUGS M45),
         * 111 written into page 72B, 323B 0 (the swap copy), 222 written, DS1D (pages 0-67B) over pages 60B-77B:
         * page 72B read 111, not 222, and the program did not stop. */
        if (!in_areas(p, a))
            continue;
        if (p < first || p >= first + s->pages)
        {
            /* over no segment only: over another one, undo() has given these pages back (MONSO9) */
            const bool over_none = mon_session_rt(mon_session())->w[MON_RT_RSEGM] == 0u;
            if (over_none && mon_program()->swap_written && !keep_own)
            {
                if (!ctx->nd100_page_back)
                {
                    /* the page comes back from the swap copy (M2SP); a host that cannot do it stops (BUGS M214) */
                    snprintf(why, why_max, "323B SegmentOverlay: page %o goes back from the swap copy; this host "
                                           "cannot give a page back", p);
                    return -1;
                }
                if (ctx->nd100_page_back(ctx->cpu, pit_of(p), entry_of(p), reason, sizeof reason) !=
                    0)
                {
                    snprintf(why, why_max, "323B SegmentOverlay: page %o not given back: %s", p,
                             reason);
                    return -1;
                }
            }
            continue;
        }
        /* The same segment again over the same areas: a page the program has its own copy of (WREENT; WPM in its
         * entry, which a segment page never has) keeps it (probe MONST case 5, as subsystem and as file: 333
         * written after the first 323B still read 333 after the second). */
        /* A page the program has its own copy of, made from this segment, keeps it also when the segment comes
         * back after another one (probe MONSY case 5, as subsystem and as file: 111 written into page 1 under SYG,
         * PGBATC2 over pages 2-3, SYG again over pages 1 and 4 with clear flag 0: page 1 still read 111). A copy
         * of another segment's page is not kept (MONSO5 and MONSO7), nor one from before a SegmentNo 0 (MONSW
         * case 6; own_copy_of is cleared there). */
        if (!drop_own && ctx->nd100_pit_read &&
            ((ctx->nd100_pit_read(ctx->cpu, pit_of(p), entry_of(p)) >> 16) & 0100000u) != 0u &&
            (keep_own || mon_program()->own_copy_of[p] == segno))
            continue;
        ctx->nd100_pit_write(ctx->cpu, pit_of(p), entry_of(p), (uint16_t)(s->sgsta & 073777u), phys + (p - first));
    }
    return 0;
}

/* Back to SegmentNo 0 from a reentrant segment, or a new segment over another one: the pages of the
 * areas the old segment was over get the program's swap copy, except the pages of keep's areas (the
 * new segment's; NULL for SegmentNo 0) and the pages the program has its own copy of. Measured on lane 2
 * (probe MONSO2): a word written 111 before the first 323B (SegmentNo 0, RSEGM 0: SPLRE writes the swap
 * copy, WSEGX 071134B) and 222 after it read 111 after the reentrant segment was taken off again; a word
 * outside the areas kept its 333. Probe MONSO8 (nd-lang docs/measurements/
 * reentrant-segments-over-another-2026-12-09.md section 4): after DS1D over pages 60B-67B and a write of
 * 222 to 140000B (the program's own copy of page 60B, WREENT), DSD over pages 40B-47B left 140000B at 222
 * and 140001B at DS1D's 050077B, and back to 0 left 222: a page with the program's own copy keeps it.
 * That page's entry is the one mon_nd100_protect_violation gave WPM (a segment's entry never has it:
 * SGSTA AND 073777B, REPT), so WPM in the entry tells the two apart. The page fault that brings a page
 * back is not carved; this is its measured result. */
static int undo(MonContext* ctx, const MonProgram* prog, const MonArgs_323B* keep, unsigned keep_seg, char* why,
                size_t why_max) {
    char reason[160];
    /* The call pages the new segment has (overlay(): segment page 0 at LOGAD - 100B). An area page past them is
     * not the new segment's: it goes back as a page leaving the areas does. Lane 2, nd-lang probe MONSO9
     * (docs/measurements/core-round38-2026-12-17.md section 1): DSD over pages 60B-77B, then DS1D (pages 0-67B)
     * over the same area: pages 70B and 74B read the program's swap copy (111 written before the first 323B,
     * 133002B as before any segment), not DSD's words, and a write of 222 into page 70B was kept. */
    unsigned keep_first = 0u, keep_end = 0200u;
    const MonSegment* ks = keep != NULL ? mon_segment_by_number(keep_seg) : NULL;
    if (ks != NULL && ks->logad >= 0100u) {
        keep_first = ks->logad - 0100u;
        keep_end = keep_first + ks->pages;
    }
    if (!ctx->nd100_page_back || !ctx->nd100_pit_read || !ctx->nd100_pit_write) {
        snprintf(why, why_max, "323B SegmentOverlay: back from a reentrant segment; this host has no ND-100 "
                               "page tables for monitor calls"); /* BUGS.md M45 */
        return -1;
    }
    for (unsigned p = 0; p < 0200u; p++) {
        const int in = (p >= prog->overlay_area[0] && p < prog->overlay_area[0] + prog->overlay_area[1]) ||
                       (p >= prog->overlay_area[2] && p < prog->overlay_area[2] + prog->overlay_area[3]);
        if (!in || (keep != NULL && in_areas(p, keep) && p >= keep_first && p < keep_end)) {
            continue;
        }
        /* the program's own copy of the page (WREENT, MONSO8): kept */
        if (((ctx->nd100_pit_read(ctx->cpu, pit_of(p), entry_of(p)) >> 16) & 0100000u) != 0u) {
            continue;
        }
        /* no swap copy written (probes MONSV case 4, MONSW case 4, MONSX cases 4 and 5): swap_never_written */
        if (!prog->swap_written) {
            if (swap_never_written(ctx, p, why, why_max) != 0)
                return -1;
            continue;
        }
        if (ctx->nd100_page_back(ctx->cpu, pit_of(p), entry_of(p), reason, sizeof reason) != 0) {
            snprintf(why, why_max, "323B SegmentOverlay: page %o not given back: %s", p, reason);
            return -1;
        }
    }
    return 0;
}

/* The first 323B of a program started as a reentrant subsystem, its segment then over every page of it
 * (mon_nd100_reentrant_enter). Measured on lane 2 (nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md
 * section 6; a one-page probe made a subsystem with DUMP-PROGRAM-REENTRANT, and the same :PROG run as a file):
 *  - MONST: its own segment over (0, 100B) and (101B, 55B), clear flag 1, the products' call: P+1; the words of
 *    page 0 the program had written before (its own copy, WREENT) read the segment's words again (111 -> 0);
 *  - MONSU: its own segment over (1, 1): page 0, outside the areas, kept the program's own copy (111 and the
 *    segment number written before the call still read so) and the program ran on in it;
 *  - MONST: area pages past the segment's pages read 0 before the call and 167224B, 054161B after it, words no
 *    one in the run wrote (the file run read them before any 323B): that content is not modelled here.
 * So: area pages get the segment's own pages (overlay()); a page outside the areas that the program has its own
 * copy of keeps it; a segment page outside the areas the program has not written, and an area page past the
 * segment's pages, go back to the program with no swap copy written (swap_never_written; probes MONSV case 2 and
 * MONST). Another segment than its own in this first call: probe MONSZ (in the function). */
static int subsystem_first(MonContext* ctx, const MonProgram* prog, unsigned seg, const MonArgs_323B* a, char* why,
                           size_t why_max) {
    /* Another segment than its own (nd-lang probe MONSZ case 2, as a subsystem and as a file, reentrant-subsystem-other-segment-2026-12-11.md section 1: DS1D over
     * (2, 2), (100B, 0)): the area pages read DS1D's words, and the pages of its own segment outside the areas went
     * as with its own segment: page 1, written, kept its copy; page 4, not written, read a word no one wrote. So the
     * pages outside the areas follow the subsystem's segment, the area pages the segment of the call. */
    const MonSegment* s = mon_segment_by_number(prog->subsystem_segment);
    const MonSegment* n = mon_segment_by_number(seg);
    if (s == NULL || n == NULL || s->logad < 0100u || n->logad < 0100u || !ctx->nd100_pit_read ||
        !ctx->nd100_pit_write) {
        snprintf(why, why_max, "323B SegmentOverlay %o from reentrant subsystem segment %o: a segment or this host's "
                               "ND-100 page tables are missing", seg, (unsigned)prog->subsystem_segment);
        return -1;
    }
    const unsigned first = s->logad - 0100u;
    const unsigned nfirst = n->logad - 0100u;
    for (unsigned p = first; p < first + s->pages && p < 0200u; p++) {
        if (in_areas(p, a))
            continue;
        /* a segment page outside the areas the program has not written goes back to the program, no swap copy
         * written (probe MONSV case 2: page 2 read 044602B) */
        if (((ctx->nd100_pit_read(ctx->cpu, pit_of(p), entry_of(p)) >> 16) & 0100000u) == 0u &&
            swap_never_written(ctx, p, why, why_max) != 0)
            return -1;
    }
    /* an area page past the segment's pages: 0 before the call, words no one wrote after it (probe MONST as a
     * subsystem, section 6) */
    for (unsigned p = 0; p < 0200u; p++) {
        if (in_areas(p, a) && (p < nfirst || p >= nfirst + n->pages) && swap_never_written(ctx, p, why, why_max) != 0)
            return -1;
    }
    if (overlay(ctx, seg, a, false, false, why, why_max) != 0)
        return -1;
    MonProgram* w = mon_program();
    w->overlay_area[0] = (uint16_t)a->Page1A1;
    w->overlay_area[1] = (uint16_t)a->NoPageA1;
    w->overlay_area[2] = (uint16_t)a->Page1A2;
    w->overlay_area[3] = (uint16_t)a->NoPageA2;
    return 0;
}

static MonResult spl_work(MonContext* ctx, MonArgs_323B* a);

/* ESCAPE while SPLRE runs (sintranx BUGS S79; NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL):
 *   071072B  X.TTIFIELD.DFLAG=:SVDFLAG BONE 5IESC =:X.DFLAG  - disable escape, remember the old DFLAG;
 *   071515B  GO FAR ESPLRE, the normal end only;
 *   071043B  ESPLRE: IF SVDFLAG NBIT 5IESC THEN ... A BZERO 5IESC ... - enabled again only when it was
 *            enabled before.
 * The error exits (CR15ERRD 071040B to R15ERRD/9ERRA, RETSTUPR at 071111B) do not pass ESPLRE, so the
 * bit stays set there. 5IESC is the bit 71B sets: an ESCAPE typed while it is set is an ordinary
 * character (mon_is_escape_break). The caller's terminal is device 1. */
MonResult mon_work_323B_SegmentOverlay(MonContext* ctx, MonArgs_323B* a) {
    const bool was_enabled = mon_get_escape_enabled(1u);
    mon_set_escape_enabled(1u, false);
    const MonResult r = spl_work(ctx, a);
    if (r == MON_SUCCESS && was_enabled) mon_set_escape_enabled(1u, true);
    return r;
}

static MonResult spl_work(MonContext* ctx, MonArgs_323B* a) {
    /* Room for the longest message: a prefix of under 60 characters, an octal number and a
     * whole reason[160] from mon_segment_pages / nd100_segment_in_memory / nd100_page_back. */
    char why[256];
    const uint16_t seg = (uint16_t)a->SegmentNo;
    MonRtDescription* rt = mon_session_rt(mon_session());
    MonProgram* prog = mon_program();
    /* The order of SPLRE's steps in the L07 carve (NDInsight versions/L-VSX-500/segments/025-S3IRPIT.bin, base
     * 032000B; nd-lang docs/measurements/323b-carve-2026-12-18.md): the swap copy (071130B-071136B), then the
     * segment number (071137B-071161B), then the two areas (CCHLIMS, 071162B-071167B). */
    if (seg == 0u && rt->w[MON_RT_RSEGM] == 0u && !prog->subsystem_whole) {
        /* SegmentNo 0 and RSEGM 0: SPLRE writes the program's swap copy back (WSEGX, 071134B), before any check */
        if (!ctx->nd100_swap_write) {
            /* a host with no swap-write hook got P+1 here with nothing written (BUGS M214) */
            mon_request_halt(ctx, "323B SegmentOverlay: SegmentNo 0 writes the program's swap copy; this host "
                                  "cannot write it");
            return MON_ERROR;
        }
        if (ctx->nd100_swap_write(ctx->cpu, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        prog->swap_written = true;
    }
    if (seg == 1u) {
        /* LEGSEG 066715B-066722B: IF A>>X:=SGMAX OR A=X:=1 GO ERRIL, ERRIL = R15ERRD 066753B (9ERRA #15). SGMAX is
         * a cell set at run time (resident 004015B), so a number above it is not told apart here; other checks of
         * LEGSEG and SPLRE (SGSTA 0 or 5INHB: ERROR 16; FLAG without 5SREEP, ring not 0, page table not 1 or 2:
         * ERROR 15) are on segment-table words the shells' segments do not differ in (LOGAD 100B-105B, SGSTA
         * 160000B; mon_segments.c), see the page in nd-lang. */
        /* Measured on lane 2 (MON lane low boots 68 and 69, nd-lang probe M2E15, BUGS M184): the run-time error
         * end, and ESCAPE stays off (mon_work_323B_SegmentOverlay does not turn it on again for an error) until the
         * log-out. */
        snprintf(why, sizeof why, "323B SegmentOverlay: ERROR 15 ILLEGAL SEGMENT NUMBER, SEGMENT NO. %o, the program "
                                  "ends",
                 (unsigned)seg);
        mon_nd100_illegal_segment_number(ctx, seg, why);
        return MON_ERROR;
    }
    if (seg != 0u && mon_segment_by_number(seg) == NULL)
    {
        /* A segment no segment table holds. Lane 2 (nd-lang probe M2E16, ndmonlib docs/BUGS.md M184): segment 300B
         * gave "ERROR 16 AT 4; SEGMENT NOT LOADED", "SEGMENT NO.: 300", the program ended and ESCAPE stayed off.
         * LEGSEG gives ERROR 15 instead for a number above SGMAX, a cell set at run time that is not kept here, so
         * the call stops by name with the text it would have. */
        snprintf(
            why, sizeof why,
            "323B SegmentOverlay: SINTRAN III stops the program with ERROR 16 SEGMENT NOT LOADED, "
            "SEGMENT NO. %o (or ERROR 15 if the number is above SGMAX, not known here)",
            (unsigned)seg);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    const int r1 = spl_area((uint16_t)a->Page1A1, (uint16_t)a->NoPageA1);
    const int r2 = r1 != 0 ? 0 : spl_area((uint16_t)a->Page1A2, (uint16_t)a->NoPageA2);
    if (r1 == 1 || r2 == 1) {
        snprintf(why, sizeof why, "323B SegmentOverlay: an area with its first page or its end above page "
                                  "200B; SINTRAN III stops the program with ERROR 15 ILLEGAL SEGMENT NUMBER, "
                                  "SEGMENT NO. %o",
                 (unsigned)seg);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (prog->subsystem_whole) {
        /* The first 323B of a program started as a reentrant subsystem (mon_nd100_reentrant_enter). The products
         * started so (NOTIS-DS, FILE-RESTORE-A, BATCH-PG) give their own segment over areas (0, 100B) and
         * (101B, 55B), clear flag 1. Measured on lane 2 (nd-lang probes MONST and MONSU, docs/measurements/
         * reentrant-subsystem-start-2026-12-09.md section 6): */
        if (subsystem_first(ctx, prog, seg, a, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        prog->subsystem_whole = false;
        rt->w[MON_RT_RSEGM] = seg;  /* SPLRE 071512B: D0=:RTREF.RSEGM, the whole word */
        rt->kept |= MON_RT_KEPT(MON_RT_RSEGM);
        return MON_SUCCESS;
    }
    const unsigned before = rt->w[MON_RT_RSEGM];
    const bool same = seg != 0u && seg == before;
    const bool other_areas =
        same && ((uint16_t)a->Page1A1 != prog->overlay_area[0] || (uint16_t)a->NoPageA1 != prog->overlay_area[1] ||
                 (uint16_t)a->Page1A2 != prog->overlay_area[2] || (uint16_t)a->NoPageA2 != prog->overlay_area[3]);
    /* The same segment over other areas: measured on lane 2 (nd-lang probe MONSV cases 4 and 5, as a subsystem and as
     * a file, docs/measurements/reentrant-subsystem-start-2026-12-09.md section 7) as a segment over another one: the
     * page leaving the areas went back to the program (no swap copy written: words no one wrote), the page coming in
     * read the segment's word (222 the program wrote there gone), the page in both areas the segment's. A page in both
     * areas that the program has its own copy of read the segment's word too (probe MONSQ case 4, section 9). */
    if (seg != 0u && before != 0u && (!same || other_areas)) {
        /* A segment over another one. SPLRE (071066B) runs the same steps as over no segment: XCSEGS
         * first, the page-owner table and bitmap of the old areas (STPOTTABLE, 071231B), the
         * background pages of the new areas taken off (COVERLAP, 071361B), RSEGM := the new segment;
         * the page faults after it are not carved. Measured on lane 2 (nd-lang probes MONSO5 and
         * MONSO7, docs/measurements/reentrant-segments-over-another-2026-12-09.md): after DS1D over
         * pages 60B-67B and a write of 222 to 140000B (the program's own copy of that page, WREENT),
         * DSD over the same pages reads DSD's own words there (135007B, 114536B, 142065B), the copy
         * is not seen; DS1D over them again reads DS1D's own words (144151B), so neither copy is kept;
         * DSD over pages 40B-47B then reads DSD's 044762B at 100000B and the program's swap copy at
         * 140000B (111 written before the first 323B; 0 when nothing was written): the old area
         * pages outside the new areas come back from the swap copy, as with SegmentNo 0 (MONSO2), except a
         * page the program wrote while the old segment was over it: it keeps its own copy (MONSO8). */
        if (undo(ctx, prog, a, seg, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
    }
    if (seg != 0u) {
        if (overlay(ctx, seg, a, same && !other_areas, other_areas, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        prog->overlay_area[0] = (uint16_t)a->Page1A1;  /* SPLRE L1 071271B keeps the areas */
        prog->overlay_area[1] = (uint16_t)a->NoPageA1;
        prog->overlay_area[2] = (uint16_t)a->Page1A2;
        prog->overlay_area[3] = (uint16_t)a->NoPageA2;
    } else if (before != 0u) {
        if (undo(ctx, prog, NULL, 0u, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        /* back to 0: a copy kept here is the program's own page from now on; its segment coming back over it
         * gives the segment's words (MONSW case 6) */
        memset(prog->own_copy_of, 0, sizeof prog->own_copy_of);
    }
    /* SegmentNo 0 and RSEGM 0: the swap copy was written at the start (WSEGX 071134B, above) */
    rt->w[MON_RT_RSEGM] = seg;  /* SPLRE 071512B: D0=:RTREF.RSEGM */
    rt->kept |= MON_RT_KEPT(MON_RT_RSEGM);
    return MON_SUCCESS;
}

/* A reentrant subsystem started from @ (mon.h). Read in the carve (NDInsight re/command-processor/REENTRANT-START):
 * S3CP RECOVER 070274B calls resident 014164B with the segment number, which sets ACT1S and gives MON 167
 * AttachSegment ("attaches a reentrant segment to your two current segments ... When written to, a page loses its
 * reentrancy", ND-860228.2); where it sets the page tables is not carved. What is entered here:
 *  - every page of the segment, as overlay() enters an area page (STRSEG): the segment holds the program's two banks
 *    (DUMP-PROGRAM-REENTRANT, mon_segments.h), and the subsystem runs from them: on lane 2 NOTIS-DS, BATCH-PG,
 *    FILE-RESTORE-A and NOTIS-WP-NO-M printed the same texts as their :PROG files (nd-lang
 *    docs/measurements/reentrant-subsystem-start-2026-12-09.md section 2);
 *  - RSEGM: its low byte := the segment, its high byte kept. MON 167 REENT does this at its end in the SINTRAN III
 *    VSX J source (NDInsight SINTRAN/NPL-SOURCE-2/NPL-CLEAN/12-EX-MRES-SINA.NPL, 36.8 REENT, label OUT:
 *    "RTREF.RSEGM/\177400+D0=:X.RSEGM", D0 the segment number GET1 took); SEGADM reads it back as
 *    "X.RSEGM/\377" (14-MRES-SEGADM.NPL line 31). The VSX/500 L worker of 167B is not carved; L's 014164B gives
 *    MON 167 with the segment as J's does (REENTRANT-START section 3). IIC02 lets a write into a segment page make
 *    the program's own copy only when the program has a reentrant segment (SEGMC, mon_nd100_protect_violation
 *    below); the subsystems above wrote their data and went on, so on lane 2 they had one.
 * Pages of the program the segment does not cover stay the program's own (zero, as the host loaded them): what
 * SINTRAN gives there was not measured. */
int mon_nd100_reentrant_enter(MonContext* ctx, unsigned segment, char* why, size_t why_max) {
    uint16_t* words = NULL;
    const MonSegment* s = NULL;
    char reason[160];
    MonProgram* prog = mon_program();
    MonRtDescription* rt = mon_session_rt(mon_session());
    if (!ctx->nd100_segment_in_memory || !ctx->nd100_pit_write) {
        snprintf(why, why_max, "reentrant subsystem segment %o: this host has no ND-100 page tables for it", segment);
        return -1;
    }
    if (mon_segment_pages(segment, &words, &s, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "reentrant subsystem segment %o: %s", segment, reason);
        return -1;
    }
    if (s->logad < 0100u || s->logad - 0100u + s->pages > 0200u) {
        snprintf(why, why_max, "reentrant subsystem segment %o has LOGAD %o and %u pages (not measured)", segment,
                 s->logad, s->pages);
        free(words);
        return -1;
    }
    uint32_t phys = 0;
    if (ctx->nd100_segment_in_memory(ctx->cpu, segment, words, s->pages, &phys, reason, sizeof reason) != 0) {
        snprintf(why, why_max, "reentrant subsystem segment %o not put in memory: %s", segment, reason);
        free(words);
        return -1;
    }
    free(words);
    const unsigned first = s->logad - 0100u;
    for (unsigned n = 0; n < s->pages; n++)
        ctx->nd100_pit_write(ctx->cpu, pit_of(first + n), entry_of(first + n), (uint16_t)(s->sgsta & 073777u),
                             phys + n);
    if (rt) {
        rt->w[MON_RT_RSEGM] = (uint16_t)((rt->w[MON_RT_RSEGM] & 0177400u) + segment);
        rt->kept |= MON_RT_KEPT(MON_RT_RSEGM);
    }
    prog->subsystem_segment = (uint16_t)segment;
    prog->subsystem_whole = true;
    return 0;
}

/* A protect violation of the program (mon.h). SINTRAN III's level 14 routine, IIC02 (MP-P2-2.NPL
 * 072140B), step by step:
 *  - *TRA PGS: PVPAGE = PGS AND 1777B (page table << 6 | page), PVPIT = PVPAGE SH -6;
 *  - T BIT 16 (PGS bit 14, permit violation), PVPIT = UPITN or UPITA (the program's page tables; in
 *    the shells tables 1 and 2, as 323B's pit_of has them), SEGMC not 0 (the program has a
 *    reentrant segment: RSEGM here, which SPLRE sets);
 *  - the PIT entry of the page (PVPAGE SH 1 + 174000B, *LDDTX) without 5WPM (bit 15 of its protect
 *    word): a page REPT entered with WPM cleared;
 *  - the segment's SGSTA (*SGSTA@3 LDATX) with 5WPM, and LOGAD <= PVPAGE < LOGAD + SEGLENGTH
 *    (*LOGAD@3 LDDTX);
 *  - then "WREENT" on monitor level (GO FAR ACTMON). Every other case: 9ERR #31 and ABOR.
 * WREENT itself (WREEN 034621B in the L07 symbols) is not in the NPL sources. What it does was
 * measured on lane 2 (nd-lang probes MONSO3 and MONSO4, docs/measurements/
 * reentrant-segments-write-2026-12-09.md): after DS1D was put over pages 60B-67B, a write of 222 to
 * 140000B went through and read back 222, the next word of the page still read DS1D's word
 * (050077B), and the next program to put DS1D over the same pages read DS1D's own 144151B at
 * 140000B. So the program gets its own copy of the whole page, and the segment's pages are not
 * changed. The protect word of the copy is not carved: the entry REPT made, with WPM set again
 * (the copy reads, writes and runs as the program's own page; MONSO3). */
int mon_nd100_protect_violation(MonContext* ctx, uint16_t pgs, char* why, size_t why_max) {
    if ((pgs & 040000u) == 0u) {
        return 0;   /* T NBIT 16: not a permit violation */
    }
    const unsigned pvpage = pgs & 01777u;
    const unsigned pvpit = pvpage >> 6;
    const unsigned page = pvpage & 077u;
    if (pvpit != 1u && pvpit != 2u) {
        return 0;
    }
    if (ctx->nd100_pit_read == NULL || ctx->nd100_page_own_copy == NULL) {
        return 0;   /* a host without ND-100 page tables never put a reentrant segment over a page */
    }
    MonSession* before = mon_session_serve(ctx->session);
    int r = 0;
    const unsigned segmc = mon_session_rt(mon_session())->w[MON_RT_RSEGM];
    const uint32_t entry = ctx->nd100_pit_read(ctx->cpu, pvpit, page);
    const uint16_t protect = (uint16_t)(entry >> 16);
    if (segmc != 0u && (protect & 0100000u) == 0u) {
        const MonSegment* s = mon_segment_by_number(segmc);
        if (s == NULL) {
            snprintf(why, why_max, "protect violation in reentrant segment %o, which the segment table no "
                                   "longer has", segmc);
            r = -1;
        } else if ((s->sgsta & 0100000u) != 0u && pvpage >= s->logad && pvpage < s->logad + s->pages) {
            char reason[160];
            if (ctx->nd100_page_own_copy(ctx->cpu, pvpit, page, (uint16_t)(protect | 0100000u), reason,
                                         sizeof reason) != 0) {
                snprintf(why, why_max, "write into page %o of reentrant segment %o: no copy of its own: %s",
                         pvpage, segmc, reason);
                r = -1;
            } else {
                /* the call page of PVPIT and PAGE, as pit_of and entry_of have it */
                const unsigned cp = ((pvpit << 6) | page) - 0100u;
                if (cp < 0200u)
                    mon_program()->own_copy_of[cp] = (uint16_t)segmc;
                r = 1;
            }
        }
    }
    (void)mon_session_serve(before);
    return r;
}
