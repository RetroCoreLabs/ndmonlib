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
 * The ND-500 entry stops by name (no ND-500 form measured). The ND-100 form is in the YAML (measured on lane 2);
 * its work part below gives the entry of a closed file from the file layer (BUGS M108).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include <stdio.h>

MonResult mon_215B_GetObjectEntry(MonContext* ctx) {
    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M108). It gave -1 before. */
    MON_LOG_IN_WORD(ctx, 1, "DirIndex");
    MON_LOG_IN_WORD(ctx, 2, "UserIndex");
    MON_LOG_IN_WORD(ctx, 3, "ObjectIndex");
    mon_request_halt(ctx, "GetObjectEntry (215B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M108 */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): A the buffer, T the directory index in the left byte
 * and the user index in the right, X the object index; skip on success with the 64-byte entry in
 * the buffer, the code in A at P+1 with the buffer not written. Measured on lane 2 as SYSTEM with
 * nd-lang probe MOTHU (OTH1-OTH5) also as LANE2 and of a file another terminal has open; earlier
 * nd-lang probes MONWE rows a to d and MONWH (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md).
 * The entry and the codes are the file layer's (mon_file_object_entry_at: the entry the COSMOS file
 * server's directory walk sends, 305B for an index above 377B, 247B where no file is); what was not
 * measured stops by name there (BUGS M108). */
MonResult mon_work_215B_GetObjectEntry(MonContext* ctx, MonArgs_215B* a) {
    static char why[400];   /* mon_request_halt keeps the pointer */
    char reason[300];
    const int r = mon_file_object_entry_at((a->DirUserIndex >> 8) & 0377u, a->DirUserIndex & 0377u,
                                           a->ObjectIndex, a->Buffer, reason, sizeof reason);
    if (r == 0) {
        a->Buffer_len = 64;
        return MON_SUCCESS;
    }
    if (r == MON_ERR_OBJECT_INDEX_TOO_LARGE || r == MON_ERR_OBJECT_ENTRY_NOT_USED || r == MON_ERR_NOT_READ_ACCESS) {
        mon_set_error(ctx, r);
        return MON_ERROR;
    }
    snprintf(why, sizeof why, "GetObjectEntry (215B) from the ND-100, directory/user %06oB object %oB: %s", (unsigned)a->DirUserIndex, (unsigned)a->ObjectIndex, /* BUGS.md M108 */
             r == MON_FILE_DELETE_STOP ? reason : "the file layer gave an answer 215B does not know");
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
