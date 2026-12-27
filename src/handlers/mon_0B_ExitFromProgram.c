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
#include "mon_terminal_state.h"   /* mon_last_error_program_exit */
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_illegal_call.h" /* mon_runtime_error_block */

#include <string.h>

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
    mon_last_error_program_exit();
    /* An ND-100 program's registers at its MON 0 are what the next program of the terminal starts
     * with (mon_session.h, MonRtRegisterBlock.left; lane 2, probe REGSA). P X T A D L S B; S is not
     * given by the front ends and is left 0. */
    const MonProgram* prog = mon_program();
    MonRtDescription* rt = mon_session_rt(mon_session());
    if (rt && prog->cpu == MON_CPU_ND100 && prog->call.valid) {
        const MonCallRegisters* c = &prog->call;
        const uint16_t w[MON_RT_REGISTER_WORDS] = {c->p, c->x, c->t, c->a, c->d, c->l, 0u, c->b};
        memcpy(rt->registers.w, w, sizeof w);
        rt->registers.left = true;
    }
    mon_end_program(ctx, "Program exit (MON 0B LEAVE)");

    mon_log(MON_LOG_INFO, MON_ID_0B ": Program terminated");

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* An ESCAPE stop: the stopped program's registers go into the block the next program starts with
 * (mon.h; L07 ESCOP 002170B, SRB 10 into 144330B; lane 2, probe REGSW, BUGS M99). */
void mon_nd100_escape_registers(const uint16_t pxtadlsb[8]) {
    MonRtDescription* rt = mon_session_rt(mon_session());
    if (!rt) return;
    memcpy(rt->registers.w, pxtadlsb, sizeof rt->registers.w);
    rt->registers.left = true;
}

int mon_nd100_error24(MonNd100Error24 kind, uint16_t at, char* text, size_t text_max) {
    const char* what = kind == MON_ND100_ERROR24_PRIVILEGED ? "PRIVILEGED INSTRUCTION"
                       : kind == MON_ND100_ERROR24_ILLEGAL  ? "ILLEGAL INSTRUCTION"
                                                            : NULL;
    if (what == NULL) return -1;
    snprintf(text, text_max, "\n  ERROR 24 AT%7o; %s\n", (unsigned)at, what);
    mon_last_error_error24(at);
    /* The error device's block, for the host to print after its @ (mon_error_report_take): lane 2 boot 11 (MON
     * lane low, INSTALL-FH-C01, user SYSTEM on terminal 1, error device 1) after "ERROR 24 AT  24373; PRIVILEGED
     * INSTRUCTION": "ERROR   * 15B:44B * <date> * BAK01.24373B", "SINTRAN III Runtime System", "Privileged
     * instruction", the address the line prints and no fourth line. ILLEGAL INSTRUCTION's block was not read on
     * lane 2 (BUGS M254); a case not measured (another error device, an RT program) is named in the log, as
     * there is no MonContext here to stop by. */
    if (kind == MON_ND100_ERROR24_PRIVILEGED) {
        char report[320];
        if (mon_runtime_error_block("15B:44B", "Privileged instruction", at, NULL, 0u, "ERROR 24 PRIVILEGED INSTRUCTION",
                                    report, sizeof report))
            mon_error_report_set(report);
        else
            mon_log(MON_LOG_WARN, "%s (BUGS M254)", report);
    } else {
        mon_log(MON_LOG_WARN, "ERROR 24 ILLEGAL INSTRUCTION: the error device's block is not measured (BUGS M254)");
    }
    /* The program has ended: its files are closed, the scratch file not, as at MON 0B and at a user break
     * (lane 2: DMAC-1915E ended with ERROR 24 after it opened APPM2:BRF for write, and BRF-LINKER's LOAD
     * APPM2 then read the file; nd-lang application lane run dm1). Whether SINTRAN III closes them at the
     * error or on the way back to @ cannot be told from the terminal. There is no MonContext here, so a
     * file connected as a segment is not written back (not measured for ERROR 24): each such file is
     * named in the log (BUGS M189). */
    char seg_names[512];
    if (mon_file_table_segment_files_open(seg_names, sizeof seg_names) > 0)
        mon_log(MON_LOG_WARN, "ERROR 24: closed without writing back the segment it is connected as "
                              "(not measured, BUGS M189): %s", seg_names);
    mon_file_table_close_all_but_scratch(NULL);
    return 0;
}

void mon_nd100_program_end(const uint16_t pxtadlsb[8]) {
    if (pxtadlsb != NULL) mon_nd100_escape_registers(pxtadlsb);
    mon_terminal_program_end();
}

int mon_nd100_start_registers(uint16_t xtadlb[6]) {
    const MonRtDescription* rt = mon_session_rt(mon_session());
    if (!rt || !rt->registers.left) return 0;
    xtadlb[0] = rt->registers.w[1];
    xtadlb[1] = rt->registers.w[2];
    xtadlb[2] = rt->registers.w[3];
    xtadlb[3] = rt->registers.w[4];
    xtadlb[4] = rt->registers.w[5];
    xtadlb[5] = rt->registers.w[7];
    return 1;
}
