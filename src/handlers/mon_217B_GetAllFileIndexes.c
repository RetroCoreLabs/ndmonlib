/*
 * MON 217B (143 decimal): GetAllFileIndexes (GUIOI)
 *
 * Gets the directory index, the user index, and the object index of an open file:
 * the indexes of the file in the SINTRAN III File System (ND-860228.2 EN page 221).
 *
 * ND-500 form (the manual's assembly_500 example):
 *   CALLG GetAllFileIndexes, 4, FileNo, DirIndex, UserIndex, ObjectIndex
 *   [I] FileNo      (W) the number from 50B OpenFile
 *   [O] DirIndex    (W) directory index
 *   [O] UserIndex   (W) user index
 *   [O] ObjectIndex (W) object index
 *   [O] RemoteFlag  (W) 5th, 0 for a local file
 *   [O] RemoteSystem    6th, the remote system name; not written (only local files here)
 *
 * Measured on lane 2 (SINTRAN III VSX/500 L on nd100x with its ND-5000; PLANC-500 probe
 * G217, user LANE2 in user-file slot 11B; nd-lang
 * docs/measurements/moncall-217b-2026-11-30.md), with all six arguments:
 *   - a new file of LANE2: 0, 11B, 14B, RemoteFlag 0; a second new file 0, 11B, 15B;
 *     a file put on the pack before 0, 11B, 7; (SYSTEM)PLANC-LIB:NRF 0, 0, 114B.
 *     Each number is a separate 32-bit word (the directory index is not packed with the
 *     user index as in the ND-100 form, where T holds both).
 *   - the same file asked twice, and closed and opened again: the same object index.
 *   - not an open file: -1 127B; 0 and a closed number 132B; 1, 77B, 200B 133B, the
 *     outputs not written (mon_file_indexes).
 * With four arguments, as the manual's ND-500 example, the probe's program started again
 * from the top after each good call; what SINTRAN wrote is not known (inference: more than
 * four words). This handler writes only the arguments that are there.
 *
 * The object index: the host tree has no object file, so ndmonlib hands out the number
 * the first time a file is asked for and keeps it in USERS.JSON (mon_file_indexes,
 * mon_config_get_object_index). The numbers do not match a real disk (emulator choice,
 * owner 2026-11-30). The file is found through the file layer; this handler does no
 * host I/O.
 *
 * The ND-100 form (A the file number; T directory and user index, X object index, D the
 * remote name when T bit 15 is set) is not here: it needs the generated ND-100 front end
 * (tools/gen_mon_calling.py), which has no form yet for results in T and X.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_file_table.h"
#include "mon_errors.h"

MonResult mon_217B_GetAllFileIndexes(MonContext* ctx) {
    char why[200];
    unsigned dir_idx = 0, usr_idx = 0, obj_idx = 0;
    int32_t file_number;
    int r;

    if (ctx->arg_count < 1) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }
    file_number = (int32_t)mon_read_param_word(ctx, 0);
    mon_log(MON_LOG_DEBUG, MON_ID_217B ": IN: FileNo=%o", (unsigned)file_number);

    r = mon_file_indexes(file_number, &dir_idx, &usr_idx, &obj_idx, why, sizeof why);
    if (r == MON_FILE_INDEXES_STOP) {
        char reason[260];
        snprintf(reason, sizeof reason, "GetAllFileIndexes (217B): %s", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_log(MON_LOG_DEBUG, MON_ID_217B ": file %o: error %o", (unsigned)file_number,
                (unsigned)r);
        mon_set_error(ctx, r);
        return MON_ERROR;
    }

    if (ctx->arg_count >= 2) mon_write_param_word(ctx, 1, dir_idx);
    if (ctx->arg_count >= 3) mon_write_param_word(ctx, 2, usr_idx);
    if (ctx->arg_count >= 4) mon_write_param_word(ctx, 3, obj_idx);
    if (ctx->arg_count >= 5) mon_write_param_word(ctx, 4, 0);   /* local file */

    mon_log(MON_LOG_INFO, MON_ID_217B ": OUT: file %o: dir %o, user %o, object %o",
            (unsigned)file_number, dir_idx, usr_idx, obj_idx);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
