/*
 * MON 272B [DELPG/DeletePage]
 *
 * Deletes pages from a file: the pages from the first to the last (the last -1: to the end of the file).
 *
 * ND-100 form, measured on lane 2 (nd-lang probe M272D, MON lane low's boot 40, 2026-12-25, SINTRAN III VSX/500 L on
 * nd100x, base8, SYSTEM; carve DELPG 110472B in 006-S3FS): T the file, A and X the addresses of double words with the
 * first and the last page. A number that is no open file gives 132B at P+1 (case 03; DELPG 110501B-110511B), and a
 * last page before the first 174B at P+1 (case 04; DELPG 110570B-110604B). The delete itself (case 02: the last page
 * of a 3-page file; skip, A 0, D 1; its blocks then read 022B; FILE-STATISTICS 2 PAGES and still 6144 BYTES) keeps the
 * byte count while the page is gone. ndmonlib's byte count is the host file's size (at every open and close), so that
 * state cannot be kept: it stops by name (BUGS M219). A page in the middle is Ronny's question Q100.
 */
#include "mon.h"
#include "mon_errors.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"

/* The ND-500 entry: no ND-500 form was measured. Stop by name, never a made-up answer. */
MonResult mon_272B_DeletePage(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "FirstPage");
    MON_LOG_IN_WORD(ctx, 2, "LastPage");
    mon_request_halt(ctx, "DeletePage (272B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

MonResult mon_work_272B_DeletePage(MonContext* ctx, MonArgs_272B* a) {
    const OpenFileEntry* e = mon_file_table_get((int)(int16_t)a->FileNo);
    if (e == NULL || !e->in_use) {
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);   /* 132B, M272D 03 */
        return MON_ERROR;
    }
    const int32_t first = (int32_t)a->FirstPage;
    const int32_t last = (int32_t)a->LastPage;
    if (last != -1 && last < first) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);   /* 174B, M272D 04 */
        return MON_ERROR;
    }
    /* M272D 02; BUGS M219 */
    mon_request_halt(ctx, "DeletePage (272B) of a page that is there: SINTRAN keeps the byte count while the page is "
                          "gone, and the host file cannot: not built");
    return MON_ERROR;
}
