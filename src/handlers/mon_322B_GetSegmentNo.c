/*
 * MON 322B (210 decimal): GetSegmentNo (GSGNO)
 *
 * Gets the number of a segment in the ND-100. You specify the segment name. Segment names are
 * created with the RT LOADER or when a program is dumped reentrant. See @DUMP-PROGRAM-REENTRANT.
 * (ND-860228.2 EN page 279.)
 *
 * Parameters:
 *   [I] SegmentName (STRING): input
 *
 * ND-100 form (manual MAC example, measured on lane 2): A the address of a list whose word 0 is
 * the address of the name; back at P+1, A the segment number, negative when no segment has that
 * name (JAN ERROR). Lane 2 (SINTRAN III VSX/500 L on nd100x, nd-lang probe MONSG, 2026-12-04):
 * P+1 and A 177777B for 'EXSEG', 'SINTRAN', A=0, A=1, and for the registers NOTIS-DS-NO-D04
 * loads (A=3 D=23447 X=2); T and X as loaded. The fetch and return are generated from the YAML
 * calling: block; this file holds the work part.
 *
 * Lane 2 (probes MONSG4, MONSG5, nd-lang docs/measurements/core-round37-2026-12-14.md section 1, with S3CP): a word 0
 * before the name and a byte 0 before it found the segment; three words 0 before it (10 characters), a word 0 inside
 * it, 17B or a blank after the bytes 0 did not.
 *
 * The names are the ones LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT gave (mon_segments.h,
 * SEGMENTS.JSON in the SINTRAN root); the RT LOADER's own commands are not there yet (BUGS.md M63). The worker in SINTRAN is GSGNO 041424B in 003-S3CP (L07
 * carve, NDInsight mon-analysis/322B-GetSegmentNo); its segment table walk is not carved in full.
 *
 * ND-500: not measured; the registry entry stops the program by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_segments.h"

#include <stdio.h>

/* The ND-500 entry the registry calls: not measured, stopped by name. */
MonResult mon_322B_GetSegmentNo(MonContext* ctx) {
    mon_request_halt(ctx, "GetSegmentNo (322B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The work part (ND-100): the name matched exactly against the named segments (mon_segments.h).
 * Lane 2 (probes MONSG2, MONSG3): a name a segment has gave the skip return with the number in A
 * (S3CP 3, S3FS 6, S3SAVE 52B; DS1D 132B, DS2D 133B, DSD 134B after LOAD-REENTRANT-SEGMENT and
 * DUMP-PROGRAM-REENTRANT), D T X as loaded; 'ds1d' and 'S3CP ' (a blank before the apostrophe)
 * gave P+1 and A 177777B. Bytes 0 in front of the name are no characters to SINTRAN III (probes MONSG4,
 * MONSG5, nd-lang core round 37): the name is compared the way the RT loader keeps it (mon_segment_number_sixbit). */
MonResult mon_work_322B_GetSegmentNo(MonContext* ctx, MonArgs_322B* a) {
    char name[65];
    uint32_t n = a->SegmentName_len;
    if (n > 0u && a->SegmentName[n - 1u] == '\'') n--;
    if (n > 64u) n = 64u;
    for (uint32_t i = 0; i < n; i++) name[i] = (char)(a->SegmentName[i] & 0177u);
    name[n] = '\0';
    const int number = mon_segment_number_sixbit(name, n);
    if (number == MON_SEGMENT_TABLE_NOT_READ) {
        mon_request_halt(ctx, mon_segments_problem());   /* never "no such segment" from a table read in part */
        return MON_ERROR;
    }
    if (number >= 0) {
        mon_log(MON_LOG_INFO, "322B: segment '%s' is %oB", name, (unsigned)number);
        a->SegmentNumber = (uint16_t)number;
        return MON_SUCCESS;
    }
    mon_log(MON_LOG_INFO, "322B: no segment named '%s': A 177777B", name);
    a->SegmentNumber = 0177777u;
    mon_set_error(ctx, 0177777);
    return MON_ERROR;
}
