/*
 * MON 6B (6 decimal): WriteScratchFile (WDISK)
 *
 * Writes randomly to the scratch file. One block is transferred. There is one scratch file connected to each terminal. It is opened for random read and write access when you log in. Its file number is 100B.
 *
 * Parameters:
 *   [I] BlockNumber (INTEGER): input
 *   [I] Buffer (ARRAY): input
 *
 * The ND-500 entry stops by name (the call is ND-100 only by the manual; no ND-500 form measured). The ND-100
 * form is in the YAML, measured on lane 2 (nd-lang probe MB7B, docs/measurements/monb7-2026-12-14.md section 2).
 */

#include "mon.h"
#include "mon_calling_gen.h"

MonResult mon_6B_WriteScratchFile(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "BlockNumber");
    mon_request_halt(ctx, "WriteScratchFile (6B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M150 */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): T the block, X the area; skip on success. Lane 2 (MB7B, as SYSTEM,
 * A 11B D 22B loaded): blocks 0, 3 and 7777B skipped with A D T X as loaded, and 7B T 100B (or 5B) then read the
 * 400B words written, the word after them kept; after 76B set the scratch file's block size to 100B words, block 1
 * wrote 100B words; block 10000B the same (MB7D). So 6B is 10B WriteBlock of the scratch file, file 100B (one routine
 * for one operation), as 5B is 7B's. Block 177777B skipped too, and then block 0 held the words written while 5B of
 * block 177777B read zeros (MB7D): not an ordinary block, so block 177777B stops by name. Blocks 10001B, 20000B and
 * 177776B were written and read back as the others, each read giving its own words, block 0 untouched (MB8E, nd-lang
 * docs/measurements/monb8-2026-12-14.md section 3). */
MonResult mon_work_6B_WriteScratchFile(MonContext* ctx, MonArgs_6B* a) {
    if (a->BlockNumber > 0177776u) {
        static char reason[120]; /* halt_reason is kept as a pointer */
        /* BUGS.md M150 */
        snprintf(reason, sizeof reason, "WriteScratchFile (6B) block %oB: block 177777B is not an ordinary block (SINTRAN III wrote block 0)",
                 (unsigned)a->BlockNumber);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    MonArgs_10B b;
    b.FileNumber = 0100u;
    b.BlockNumber = a->BlockNumber;
    b.Buffer = a->Buffer;
    return mon_work_10B_WriteBlock(ctx, &b);
}
