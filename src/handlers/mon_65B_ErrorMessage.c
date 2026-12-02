/*
 * MON 65B (53 decimal): ErrorMessage (QERMS)
 *
 * Displays a file system error message. Appendix A shows the messages connected to each error number. The error number is input. The program terminates.
 *
 * - The error message is displayed on the terminal. RT programs write it to the error device. The error device is normally the console.
 * - Do not input error number 0.
 *
 * Parameters:
 *   [I] ErrNumber (INTEGER): input
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls), page 171
 */

#include "mon.h"
#include "mon_file_table.h"   /* mon_end_program */
#include "mon_log.h"
#include "mon_terminal_state.h"   /* mon_last_error_program_abort */
#include "mon_calling_gen.h"
#include "ndmon/mon_error_text.h"

#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch (no argument is 157B), then the work
 * below. Measured on SINTRAN III VSX/500 L with nd-lang probes G65A (56B), G65B (0), G65C
 * (177777B), G65D (1), G65E (7644B) and G65F (-1), lane 2, 2026-12-02: the same as from an ND-100
 * program, except that -1 came back with 174B and printed nothing. */
MonResult mon_65B_ErrorMessage(MonContext* ctx) {
    return mon_nd500_65B(ctx);
}

/* The work part of both CPUs. The ND-100 measurements (the generated entry mon_nd100_65B: A the error number; the call does
 * not come back). Measured on SINTRAN III VSX/500 L with nd-lang probes MONQR (A 56B), MONQS
 * (A 0) and MONQT (A 177777B), lane 2: CR LF, the text, CR LF, exactly as 64B WarningMessage
 * prints it (an empty text for 0 and 177777B), and then the program ended. The carved L07 ERMSG
 * worker has the dual entry ERMSG/QERMS (see mon_64B_WarningMessage.c), so the text is printed
 * by the same routine here. After the program ended SINTRAN printed a report on the console
 * ("ERROR * 15B:35B * <date> ... SINTRAN III Runtime System / File-system error / <text>");
 * on lane 2 the console was also the login terminal. That report is not written here. */
MonResult mon_work_65B_ErrorMessage(MonContext* ctx, MonArgs_65B* a) {
    mon_log(MON_LOG_INFO, "MON 65B: IN: ErrNumber=%oB", (unsigned int)a->ErrNumber);
    if (a->ErrNumber == 0xFFFFFFFFu) {   /* -1 from an ND-500 program (G65F) */
        mon_set_error(ctx, 0174);
        return MON_ERROR;
    }
    if (a->ErrNumber == 07644u) {        /* 7600B + trap 44B: G65E */
        mon_print_error_line("ND-500(0) trap:       Protect violation");
    } else if (a->ErrNumber > 0377u && a->ErrNumber != 0177777u) {
        char reason[96];
        snprintf(reason, sizeof reason, "ErrorMessage (65B) for error number %oB: not measured on SINTRAN III",
                 (unsigned)a->ErrNumber);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    } else {
        mon_print_error_text(a->ErrNumber);
    }
    mon_last_error_program_abort();
    mon_end_program(ctx, "ErrorMessage (65B): the program terminates");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
