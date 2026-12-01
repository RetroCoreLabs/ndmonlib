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
#include "mon_calling_gen.h"
#include "ndmon/mon_error_text.h"

/* The ND-500 entry the registry calls. Not measured from an ND-500 program, so it stops by name
 * (calling.nd500 available false in 65B_ErrorMessage.yaml). */
MonResult mon_65B_ErrorMessage(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "ErrNumber");
    mon_request_halt(ctx, "ErrorMessage (65B) from an ND-500 program: not measured");
    return MON_ERROR;
}

/* The ND-100 work part (the generated entry mon_nd100_65B: A the error number; the call does
 * not come back). Measured on SINTRAN III VSX/500 L with nd-lang probes MONQR (A 56B), MONQS
 * (A 0) and MONQT (A 177777B), lane 2: CR LF, the text, CR LF, exactly as 64B WarningMessage
 * prints it (an empty text for 0 and 177777B), and then the program ended. The carved L07 ERMSG
 * worker has the dual entry ERMSG/QERMS (see mon_64B_WarningMessage.c), so the text is printed
 * by the same routine here. After the program ended SINTRAN printed a report on the console
 * ("ERROR * 15B:35B * <date> ... SINTRAN III Runtime System / File-system error / <text>");
 * on lane 2 the console was also the login terminal. That report is not written here. */
MonResult mon_work_65B_ErrorMessage(MonContext* ctx, MonArgs_65B* a) {
    mon_log(MON_LOG_INFO, "MON 65B: IN: ErrNumber=%oB", (unsigned int)a->ErrNumber);
    mon_print_error_text(a->ErrNumber);
    mon_end_program(ctx, "ErrorMessage (65B): the program terminates");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
