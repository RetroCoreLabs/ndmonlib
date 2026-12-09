/*
 * MON 215B (141 decimal): GetObjectEntry (DROBJ)
 *
 * Gets information about a file. An object entry describes each file. It contains the file name, the access rights, the date last opened for read and write, the size, and more. See the file system description in appendix C. You specify the directory index, the user index, and the object index.
 * 
 * - There is one object entry for each version of a file.
 * - Only user SYSTEM can get the object entry of a file without read or write access to the file.
 * - You may access files on remote computer systems. The computers must be connected through a COSMOS network.
 *
 * Parameters:
 *   [O] Buffer (INTEGER2[32]): output
 *   [I] DirIndex (INTEGER2): input
 *   [I] UserIndex (INTEGER2): input
 *   [I] ObjectIndex (INTEGER2): input
 *
 * AUTO-GENERATED STUB - Implementation required (ND-500). The ND-100 form is in the YAML (measured on lane 2);
 * its work part below stops by name until the entry of a file that is not open is built (BUGS M105).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include <stdio.h>

MonResult mon_215B_GetObjectEntry(MonContext* ctx) {
    /* TODO: Implement GetObjectEntry (DROBJ) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 1, "DirIndex");
    MON_LOG_IN_WORD(ctx, 2, "UserIndex");
    MON_LOG_IN_WORD(ctx, 3, "ObjectIndex");

    /* Implementation goes here */

    /* Set error - not yet implemented */
    mon_set_error(ctx, -1);

    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): A the buffer, T the directory index in the left byte
 * and the user index in the right, X the object index; skip on success with the 64-byte entry in
 * the buffer, the code in A at P+1. Measured on lane 2 with nd-lang probe MONWE rows a to d
 * (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md): SYSTEM objects 0 and 1 and RONNY
 * object 0 gave their entries, object 777B gave 305B with the buffer not written. ndmonlib builds an
 * object entry only for an open file (mon_file_object_entry, 41B); the entry of a file found by its
 * object index (its header bits, dates, pages, bytes and file pointer of a closed file) is not built,
 * and which object indexes give 305B was measured for 777B only: every case stops by name. */
MonResult mon_work_215B_GetObjectEntry(MonContext* ctx, MonArgs_215B* a) {
    static char why[200];   /* mon_request_halt keeps the pointer */
    snprintf(why, sizeof why, "GetObjectEntry (215B) from the ND-100, directory/user %06oB object %oB: the "
             "entry of a file that is not open is not built yet (measured on lane 2, BUGS M105)",
             (unsigned)a->DirUserIndex, (unsigned)a->ObjectIndex);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
