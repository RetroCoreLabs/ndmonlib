/*
 * MON 0B [LEAVE/ExitFromProgram]
 *
 * Terminates the program. Returns to SINTRAN III. Batch jobs continues with the next command.
 *
 * - Background programs close all files not set permanently open. RT programs do not close any files.
 * - RT programs release all reserved devices.
 *
 * Implementation:
 *   Requests CPU halt to stop execution. In emulator context, this ends the program.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"

/* The ND-500 entry the registry calls: the generated fetch and return (no parameters, K as the
 * work part sets it). The ND-100 entry (MON 0, does not come back) is mon_nd100_0B. Both are
 * generated from the calling: block of 0B_ExitFromProgram.yaml. */
MonResult mon_0B_ExitFromProgram(MonContext* ctx) {
    return mon_nd500_0B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_0B_ExitFromProgram(MonContext* ctx, MonArgs_0B* a) {
    (void)a;
    mon_log(MON_LOG_INFO, MON_ID_0B ": IN: (none)");

    /* "Background programs close all files not set permanently open" (see
     * file header) - this was documented but never implemented: without it,
     * any file the program built by writing through a connected segment
     * (mon_412B_FileAsSegment) is silently discarded, since writeback only
     * happens inside MON 43B CLOSE. RT programs are documented to keep their
     * files open across LEAVE; that distinction isn't tracked yet, so this
     * always closes-with-writeback (correct for the background/batch case
     * this emulator actually runs).
     *
     * The scratch file 100B stays open, with its byte pointer and its last byte pointer: under
     * SINTRAN III VSX/500 L an ND-100 program that ended with 73B 0 62B on 100B and a byte
     * pointer of 100B (nd-lang probe MONQB) was followed by one whose 62B on 100B gave 63B and
     * whose 75B gave 100B, with the words the first had written (probe MONQC, lane 2). That an
     * ND-500 program's end does the same is an inference (the scratch file is the terminal's,
     * on the ND-100 side); it was not measured. */
    mon_file_table_close_all_but_scratch(ctx);

    /* Request CPU halt - program is exiting */
    mon_request_halt(ctx, "Program exit (MON 0B LEAVE)");
    ctx->program_ended = 1;

    mon_log(MON_LOG_INFO, MON_ID_0B ": Program terminated");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
