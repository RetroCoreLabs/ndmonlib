/*
 * MON 251B [COPAG/CopyPage]
 *
 * Copies the pages of an open file to another, from the page in the double word at X to the source's end.
 *
 * ND-100 form, measured on lane 2 (nd-lang probe CPDLB, MON lane low's boot 23, 2026-12-25, as SYSTEM; carve COPAG,
 * NDInsight re/mon-analysis/251B-CopyPage, 391aa710): T the source, A the destination, D a buffer, X the address of
 * the first page. From page 0 of a 3-page source: back at P+2 with A 3 (the source ran out of pages), T 0 and X 3
 * (the page after the last one copied), D as loaded; the destination then held the 3 pages. Every page is copied to
 * the same page of the destination. Not built, so stopped by name: the P+1 and P+3 returns (a missing page, a
 * destination error), a first page past the end, and file numbers that are no open file. The buffer at D is not
 * written: what SINTRAN leaves in it is not measured (BUGS M219, a boot row asked for).
 */
#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include <stdio.h>

/* The ND-500 entry: no ND-500 form was measured. Stop by name, never a made-up answer. */
MonResult mon_251B_CopyPage(MonContext* ctx) {
    mon_request_halt(ctx, "CopyPage (251B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

MonResult mon_work_251B_CopyPage(MonContext* ctx, MonArgs_251B* a) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    OpenFileEntry* src = mon_file_table_get(a->SourceFile);
    OpenFileEntry* dst = mon_file_table_get(a->DestFile);
    if (src == NULL || !src->in_use || dst == NULL || !dst->in_use) {
        mon_request_halt(ctx, "CopyPage (251B) with a file number that is no open file: not measured");
        return MON_ERROR;
    }
    static uint8_t page[2048]; /* one ND page: 1024 words */
    uint32_t p = a->FirstPage;
    for (;; p++) {
        const int rr = mon_file_read_block(src, p, page, sizeof page);
        if (rr == 022) break;  /* past the source's last page: the source ran out (COPAG, A 3 at P+2) */
        if (rr != 0) {
            snprintf(reason, sizeof reason, "CopyPage (251B): reading page %u of the source gave %03o: not measured",
                     (unsigned)p, (unsigned)rr);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        const int wr = mon_file_write_block(dst, p, page, sizeof page);
        if (wr != 0) {
            snprintf(reason, sizeof reason, "CopyPage (251B): writing page %u of the destination gave %03o: not measured",
                     (unsigned)p, (unsigned)wr);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
    }
    if (p == a->FirstPage) {
        mon_request_halt(ctx, "CopyPage (251B) with the first page past the source's end: the answer is not measured");
        return MON_ERROR;
    }
    a->Status = 3u;                 /* the source ran out of pages (CPDLB 05: A 3) */
    a->PageHigh = (p >> 16) & 0177777u;
    a->PageLow = p & 0177777u;      /* the page after the last one copied (CPDLB 05: T 0, X 3) */
    a->Skip = 1u;                   /* P+2, the manual's source return (CPDLB 05) */
    return MON_SUCCESS;
}
