/*
 * MON 134B (92 decimal): ExitRTProgram (RTEXT)
 *
 * Terminates the calling RT or background program. Releases all reserved resources. The monitor call has the same effect as exit for interactive background programs.
 *
 * - Batch jobs are aborted.
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2); the ND-500 entry stops by name (BUGS M105).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_file_table.h"       /* mon_end_program */
#include "mon_calling_gen.h"
#include "mon_terminal_state.h"   /* mon_last_error_program_end_kept */
#include "ndmon/mon_error_text.h" /* mon_print_error_line */
#include <stdio.h>

MonResult mon_134B_ExitRTProgram(MonContext* ctx) {
    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M105). It gave -1 before. */
    mon_request_halt(ctx, "ExitRTProgram (134B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M105 */
    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML), measured on lane 2 with nd-lang probe MONWF
 * (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md): from a background program of SYSTEM
 * on terminal 1, A 20B D 2425B T 343B X 3614B (the registers ZSB0001 had in sintranx), the call did
 * not come back: the terminal got CR LF, "USER BREAK AT      12B" (AT, then the address in 8
 * characters), CR LF, with 12B the address
 * AFTER the MON (it was at 11B; for ESCAPE in 1B SINTRAN prints the MON's own address, nd100x
 * nd100_run.h ND100_RUN_USER_BREAK), and the @ prompt came back. The reserved resources go as at
 * any end of a program (mon_end_program). The next program's 321B function 7 sees the last error
 * as it was before this program (nd-lang probes MOZQ and MOZT, command file UE7, lane 2;
 * docs/measurements/round19-lane2-2026-12-13.md section 7). */
MonResult mon_work_134B_ExitRTProgram(MonContext* ctx, MonArgs_134B* a) {
    char line[40];
    (void)a;
    snprintf(line, sizeof line, "USER BREAK AT%8oB", (unsigned)(uint16_t)ctx->return_address);
    mon_log(MON_LOG_INFO, "MON 134B: from an ND-100 program: %s, the program ends", line);
    mon_print_error_line(line);
    mon_last_error_program_end_kept();   /* the next program's 321B function 7 (mon_terminal_state.c) */
    mon_end_program(ctx, "ExitRTProgram (134B) from an ND-100 program: USER BREAK AT, the program ends");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
