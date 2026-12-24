/*
 * MON 43B [CLOSE/CloseFile]
 *
 * Closes a file that was opened with OpenFile (MON 50B).
 *
 * - CloseFile also resets peripheral files (similar to DeviceControl with -1).
 * - For non-RT programs, files are closed when your program terminates.
 * - Releases any reservation on the file.
 *
 * Parameters:
 *   [I] FileNumber (WORD): File number to close (64-127 for mass storage)
 *
 * Returns:
 *   K flag set on error, error code in W1:
 *     52 = Invalid parameter
 *     53 = File not open
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated fetch (one CALLG argument; none is 157B),
 * the work below, the generated return. The ND-100 entry (T the file number, signed; the skip
 * return on success, 127B in A at P+1 for -3 and below: nd-lang tests/moncall M43) is
 * mon_nd100_43B. Both come from the calling: block of 43B_CloseFile.yaml. */
MonResult mon_43B_CloseFile(MonContext* ctx) {
    return mon_nd500_43B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_43B_CloseFile(MonContext* ctx, MonArgs_43B* a) {
    /* SIGNED - negative values have special meaning */
    int32_t file_number = (int32_t)a->FileNumber;

    mon_log(MON_LOG_DEBUG, MON_ID_43B ": IN: FileNumber=%d", file_number);

    /* Handle special case: -1 means close all files not permanently open.
     * Must write back any still connected as a segment first - same reason
     * as the single-file path below, just applied to every open file. */
    if (file_number == -1) {
        mon_log(MON_LOG_INFO, MON_ID_43B ": Closing all files but the scratch file (FileNumber=-1)");
        mon_file_table_close_all_but_scratch(ctx);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    /* Handle special case: -2 means close all including scratch and permanently open */
    if (file_number == -2) {
        mon_log(MON_LOG_INFO, MON_ID_43B ": Closing all files including scratch (FileNumber=-2)");
        mon_file_table_close_all_for_exit(ctx);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    /* A number an ND-500 program gave a file it opened (50B, OpenFileEntry.nd500_number). */
    file_number = mon_file_number_resolve(file_number);

    /* A number that is no open file: normal return, nothing done. SINTRAN III gave the
     * normal return from a PLANC-500 program on the ND-5000 for 101B (not open), 777B, 0, 1
     * and -3 (37777777775B), twice on two boots (nd-lang tests/moncall M43 cases 01 to 05,
     * BUGS.md M15). From an ND-100 program it skipped (success) for the same numbers except
     * -3 (T = 177775B), which gave 127B; that check is in the generated ND-100 fetch (YAML
     * range), before this work part. */
    if (!mon_file_table_is_valid_file_number(file_number)) {
        /* 1 is also TERMINAL when a program opened it by name (50B, mon_file_table.c). */
        if (file_number == 1) mon_file_table_close_terminal();
        mon_log(MON_LOG_DEBUG, MON_ID_43B ": %d is no file number, nothing to close", file_number);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    /* If the file is still connected as a segment, flush it back to disk first.
     * Closing a connected file implicitly disconnects it (SINTRAN: "The file is
     * disconnected when it is closed"), and a connected file is MAPPED rather
     * than copied - the program writes the FILE through memory accesses to the
     * segment. Without this, everything built in the mapping is lost at CLOSE.
     * See the 413B handler for the same flush on an explicit disconnect. */
    {
        OpenFileEntry* seg_entry = mon_file_table_get(file_number);
        if (seg_entry && seg_entry->in_use && seg_entry->mapped_as_segment
            && ctx->writeback_file_segment && seg_entry->host_path[0]) {
            uint32_t seg = seg_entry->mapped_segment_no;
            int wrc = ctx->writeback_file_segment(ctx->cpu, 0xFF /* CED */, seg,
                                                 seg_entry->host_path);
            if (wrc < 0) {
                mon_log(MON_LOG_WARN, MON_ID_43B
                        ": write-back of segment %o to '%s' FAILED", seg, seg_entry->host_path);
            } else if (wrc > 0) {
                mon_log(MON_LOG_INFO, MON_ID_43B
                        ": segment %o written back to '%s'", seg, seg_entry->host_path);
            }   /* wrc == 0: read-only mapping, nothing to write - say nothing */
            if (ctx->release_file_segment) {
                ctx->release_file_segment(ctx->cpu, 0xFF /* CED */, seg);
            }
        }
    }

    /* The terminal's scratch file closed by the program itself stays closed for the rest of the log-in:
     * on lane 2 (MON lane low's boot 1, probe MSCL) 43B on 100B gave the skip return, 62B on 100B then 132B,
     * the next program of the log-in 132B too, and RT-LOADER "NO SCRATCH FILE OPENED WITH FILE NO. 100";
     * the next log-in had it open again (mon_ensure_scratch_file, BUGS.md M44). */
    {
        const OpenFileEntry* scr = mon_file_table_get(file_number);
        if (scr && scr->in_use && scr->is_terminal_scratch) mon_session()->scratch_closed_by_program = true;
    }

    /* Close file via file table API */
    int result = mon_file_close(file_number);

    if (result < 0) {
        /* Not open: the normal return, as SINTRAN III gave for 101B (M43 case 01, BUGS.md M15). */
        mon_log(MON_LOG_DEBUG, MON_ID_43B ": file %o not open, nothing to close", file_number);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    mon_log(MON_LOG_INFO, MON_ID_43B ": OUT: Closed file %o", file_number);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
