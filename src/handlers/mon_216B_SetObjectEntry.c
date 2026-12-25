/*
 * MON 216B [DWOBJ/SetObjectEntry]
 *
 * Changes the description (object entry) of a file: the entry as 215B gives it, with some words changed.
 *
 * ND-100 form, measured on lane 2 (nd-lang probe M2SOE, MON lane low's boot 41, 2026-12-25, as SYSTEM) and carved
 * (DWOBJ 104410B in L07 006-S3FS): A the buffer of 40B words, T the directory index (left byte) and user index (right
 * byte), X the object index. The skip return when it is taken, 056B at P+1 for a name or type other than the file's,
 * 105B for a file that is open (carved, then measured: nd-lang probe M2SOF case 101, MON lane low's boot 128,
 * 2026-12-25, a file open for read). Which words SINTRAN takes, and which ndmonlib can keep, is in
 * mon_file_set_object_entry_at (mon_file_table.c). X bit 15 (a remote file, D its id) is not measured: stopped by name.
 */
#include "mon.h"
#include "mon_errors.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include <stdio.h>

/* The ND-500 entry: no ND-500 form was measured. Stop by name, never a made-up answer. */
MonResult mon_216B_SetObjectEntry(MonContext* ctx) {
    mon_request_halt(ctx, "SetObjectEntry (216B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

MonResult mon_work_216B_SetObjectEntry(MonContext* ctx, MonArgs_216B* a) {
    static char why[400];   /* mon_request_halt keeps the pointer */
    char reason[300];
    if (a->ObjectIndex & 0100000u) {
        mon_request_halt(ctx, "SetObjectEntry (216B) of a file on another computer: not measured");
        return MON_ERROR;
    }
    const int r = mon_file_set_object_entry_at((a->DirUserIndex >> 8) & 0377u, a->DirUserIndex & 0377u,
                                               a->ObjectIndex & 077777u, a->Buffer, reason, sizeof reason);
    if (r == 0) return MON_SUCCESS;
    if (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_FILE_ALREADY_OPEN) {
        mon_set_error(ctx, r);
        return MON_ERROR;
    }
    snprintf(why, sizeof why, "SetObjectEntry (216B) from the ND-100, directory/user %06oB object %oB: %s",
             (unsigned)a->DirUserIndex, (unsigned)a->ObjectIndex,
             r == MON_FILE_DELETE_STOP ? reason : "the file layer gave an answer 216B does not know");
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
