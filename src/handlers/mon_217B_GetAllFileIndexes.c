/*
 * MON 217B (143 decimal): GetAllFileIndexes (GUIOI)
 *
 * Gets the directory index, the user index, and the object index of an open file:
 * the indexes of the file in the SINTRAN III File System (ND-860228.2 EN page 221).
 *
 * ND-500 form (the manual's assembly_500 example, page 221):
 *   CALLG GetAllFileIndexes, 4, FileNo, DirIndex, UserIndex, ObjectIndex
 *   CALLG GetAllFileIndexes, 5, FileNo, DirIndex, UserIndex, ObjectIndex, SysId
 *   [I] FileNo      (W) the number from 50B OpenFile
 *   [O] DirIndex    (W) directory index; bit 7 set when the file is on a remote system
 *   [O] UserIndex   (W) user index
 *   [O] ObjectIndex (W) object index
 *   [O] SysId       (STRING 16) 5th, the remote system name, "if bit 7 is set" (the manual's
 *                   words); not written here: this library has local files only
 * There is no RemoteFlag word in the monitor call. The RemoteFlag of the manual's high-level
 * forms (COBOL, FORTRAN, PLANC: six arguments) is made by the MON-CALL-LIB-A00 library: traced
 * in nd500x on nd-lang probe G2K (2026-11-30), its 217B path calls the monitor with five
 * arguments, its own arguments 2 to 5 and 7 (FileNo, the three indexes, RemoteSystem), then
 * clears its 6th argument (RemoteFlag), copies bit 7 of DirIndex into bit 0 of it and clears
 * bit 7 of DirIndex. It does that whatever number of arguments it was given, so a PLANC
 * MONITOR_CALL(217B, ...) with four arguments writes through a stale word of the library's
 * frame: a protect violation at logical 3B on lane 2 and in nd500x alike (BUGS.md M29).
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
 * The probe's six arguments reached the monitor as five, through the library (above).
 *
 * The object index: the host tree has no object file, so ndmonlib hands out the number
 * when the file is made (the lowest free one of the user, as lane 2 does), or the first
 * time a file the host put there is asked for, and keeps it in USERS.JSON (mon_file_indexes,
 * mon_config_get_object_index). The numbers do not match a real disk (emulator choice,
 * owner 2026-11-30). The file is found through the file layer; this handler does no
 * host I/O.
 *
 * The ND-100 form is mon_work_217B_GetAllFileIndexes below.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_file_table.h"
#include "mon_errors.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* ND-100 form (calling.nd100 in the YAML; the manual's MAC example), measured on lane 2 with nd-lang
 * probe MONLA (SYSTEM on terminal 1, nd-lang docs/measurements/moncall-217b-67b-325b-nd100-2026-12-10.md):
 * A the file number, D the address of a buffer for the remote system name (not read or written for a
 * local file). On success the skip return with T the directory index in the left byte and the user
 * index in the right byte, X the object index, A and D as loaded: the probe's own source, opened as
 * file 101B, gave T 0 (directory 0, SYSTEM user 0) and X 134B. On an error P+1 with the code in A,
 * T and X as loaded: A 0 and a closed file number 177B gave 132B, A 1 gave 133B, the same codes as
 * the ND-500 form (mon_file_indexes). An index above 377B does not fit its byte and was not
 * measured: it stops by name. Every file here is local, so T bit 15 (a remote file) is never set. */
MonResult mon_work_217B_GetAllFileIndexes(MonContext* ctx, MonArgs_217B* a) {
    char why[200];
    unsigned dir_idx = 0, usr_idx = 0, obj_idx = 0;
    const int file_number = (int)(int16_t)(uint16_t)a->FileNo;
    const int r = mon_file_indexes(file_number, &dir_idx, &usr_idx, &obj_idx, why, sizeof why);
    if (r == MON_FILE_INDEXES_STOP) {
        static char reason[260];
        snprintf(reason, sizeof reason, "GetAllFileIndexes (217B): %s", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_set_error(ctx, r);
        return MON_ERROR;
    }
    if (dir_idx > 0377u || usr_idx > 0377u || obj_idx > 0177777u) {
        mon_request_halt(ctx, "GetAllFileIndexes (217B) from an ND-100 program: a directory or user index "
                              "above 377B is not built"); /* BUGS.md M115 */
        return MON_ERROR;
    }
    a->DirUserIndex = (dir_idx << 8) | usr_idx;
    a->ObjectIndex = obj_idx;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_217B_GetAllFileIndexes(MonContext* ctx) {
    char why[200];
    unsigned dir_idx = 0, usr_idx = 0, obj_idx = 0;
    int32_t file_number;
    int r;

    if (ctx->arg_count < 1) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }
    file_number = (int32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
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
    /* The 5th, SysId, only for a remote file (manual page 221); every file here is local,
     * so DirIndex has bit 7 clear and SysId is left as it is. */

    mon_log(MON_LOG_INFO, MON_ID_217B ": OUT: file %o: dir %o, user %o, object %o",
            (unsigned)file_number, dir_idx, usr_idx, obj_idx);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
