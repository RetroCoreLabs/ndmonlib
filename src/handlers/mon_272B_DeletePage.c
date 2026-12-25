/*
 * MON 272B (186 decimal): DeletePage (DELPG)
 *
 * Deletes pages from a file. Pages between two page numbers are removed.
 * 
 * - The file must be opened.
 *
 * Parameters:
 *   [I] FileNo (INTEGER2): input
 *   [I] FirstPage (INTEGER2): input
 *   [I] LastPage (INTEGER2): input
 *   [O] NoOfPages (INTEGER2): output
 *
 * AUTO-GENERATED STUB - Implementation required
 */

#include "mon.h"

/* The ND-500 entry: no ND-500 form was measured (the ND-100 form, lane 2 probe CPDLB, needs pages missing in the
 * middle of a file: Ronny's question Q100). Stop by name, never a made-up answer. */
/* The ND-500 entry: no ND-500 form was measured (the ND-100 form, lane 2 probe CPDLB, needs pages missing in the
 * middle of a file: Ronny's question Q100). Stop by name, never a made-up answer. */
MonResult mon_272B_DeletePage(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "FirstPage");
    MON_LOG_IN_WORD(ctx, 2, "LastPage");
    mon_request_halt(ctx, "DeletePage (272B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}
