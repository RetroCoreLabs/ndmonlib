/*
 * MON 5B (5 decimal): ReadScratchFile (RDISK)
 *
 * Reads randomly from the scratch file. One block is transferred. There is one scratch file connected to each terminal. It is opened for random read and write access when you log in. Its file number is 100B.
 *
 * Parameters:
 *   [I] BlockNumber (INTEGER): input
 *   [O] DataDestination (ARRAY): output
 *
 * The ND-500 entry stops by name (the call is ND-100 only by the manual; no ND-500 form measured). The ND-100
 * form is in the YAML, measured on lane 2 (nd-lang probe MONRS, docs/measurements/round32-lane2-2026-12-14.md).
 */

#include "mon.h"
#include "mon_calling_gen.h"

MonResult mon_5B_ReadScratchFile(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "BlockNumber");
    mon_request_halt(ctx, "ReadScratchFile (5B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M140 */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): T the block, X the area; skip on success. Lane 2 (MONRS, as
 * SYSTEM): 5B is 7B ReadBlock of the scratch file, file 100B - block 0 after 6B wrote it gave the 400B words
 * written, the word after them kept, as 7B T 100B A 0 did; after 76B set the scratch file's block size to
 * 100B words, 5B read 100B words, as 7B; block 1 (never written) gave zeros; blocks 7777B and 177777B gave
 * 022B at P+1 with the area kept. A T X as loaded. So the work is 7B's (one routine for one operation). */
MonResult mon_work_5B_ReadScratchFile(MonContext* ctx, MonArgs_5B* a) {
    MonArgs_7B b;
    b.FileNumber = 0100u;
    b.BlockNo = a->BlockNumber;
    b.DataDestination = a->DataDestination;
    return mon_work_7B_ReadBlock(ctx, &b);
}
