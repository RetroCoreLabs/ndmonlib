/*
 * MON 273B (187 decimal): GetFileName (MGFIL)
 *
 * Gets the name of a file. You specify the directory index, the user index, and the object index. The file name, the file type, and the version are returned.
 * 
 * - The file need not be open.
 * - On the ND-100 you may specify a file on a remote computer system. The computers must be connected through a COSMOS network.
 *
 * Parameters:
 *   [I] DirIndex (INTEGER): input
 *   [I] UserIndex (INTEGER): input
 *   [I] ObjectIndex (INTEGER): input
 *   [O] FileName (STRING): output
 *   [I] RemoteFlag (INTEGER): input
 *   [IO] RemoteSystem (STRING): in/out
 *
 * The ND-500 entry stops by name (no ND-500 form measured). The ND-100 form is in the YAML (measured on
 * lane 2 as SYSTEM); its work part below names the file from the file layer (BUGS M140).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include <stdio.h>
#include <string.h>

MonResult mon_273B_GetFileName(MonContext* ctx) {
    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M140). It gave -1 before. */
    MON_LOG_IN_WORD(ctx, 0, "DirIndex");
    MON_LOG_IN_WORD(ctx, 1, "UserIndex");
    MON_LOG_IN_WORD(ctx, 2, "ObjectIndex");
    mon_request_halt(ctx, "GetFileName (273B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M140 */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): T the directory index in the left byte and the user
 * index in the right, A the object index, X the buffer, D the remote system's text (bit 15 of A set).
 * Skip on success with "NAME:TYPE;VERSION'" written at X byte by byte, the bytes after it kept, A D T X
 * as loaded; the code in A at P+1 with the buffer not written. Measured on lane 2 as SYSTEM with nd-lang
 * probes MPAZ, MONRK and MONRL (docs/measurements/round31-lane2-2026-12-14.md, round32-lane2-2026-12-14.md).
 * The name and the codes are the file layer's (mon_file_name_at); a remote file (bit 15 of A) and what
 * the file layer has not measured stop by name (BUGS M140). */
MonResult mon_work_273B_GetFileName(MonContext* ctx, MonArgs_273B* a) {
    static char why[400];   /* mon_request_halt keeps the pointer */
    char reason[300], name[sizeof a->FileName + 1u];
    size_t len = 0;
    int r;
    if (a->ObjectIndex & 0100000u) {
        snprintf(why, sizeof why, "GetFileName (273B) from the ND-100 of a remote file (bit 15 of A, %06oB): not measured", /* BUGS.md M140 */
                 (unsigned)a->ObjectIndex);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    r = mon_file_name_at((a->DirUserIndex >> 8) & 0377u, a->DirUserIndex & 0377u, a->ObjectIndex, name,
                         sizeof name, &len, reason, sizeof reason);
    if (r == 0) {
        memcpy(a->FileName, name, len);
        a->FileName_len = (uint32_t)len;
        return MON_SUCCESS;
    }
    if (r == MON_ERR_OBJECT_INDEX_TOO_LARGE || r == MON_ERR_OBJECT_ENTRY_NOT_USED || r == MON_ERR_DIRECTORY_NOT_ENTERED) {
        mon_set_error(ctx, r);
        return MON_ERROR;
    }
    snprintf(why, sizeof why, "GetFileName (273B) from the ND-100, directory/user %06oB object %oB: %s", /* BUGS.md M140 */
             (unsigned)a->DirUserIndex, (unsigned)a->ObjectIndex,
             r == MON_FILE_DELETE_STOP ? reason : "the file layer gave an answer 273B does not know");
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
