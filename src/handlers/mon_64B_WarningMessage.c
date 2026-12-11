/*
 * MON 64B [ERMSG/WarningMessage]
 *
 * Outputs a file system error message. The error message is output to the
 * terminal. In batch jobs, mode jobs, and RT programs it is output to the
 * error device (normally the console).
 *
 * - Error code 0 is illegal.
 * - The program continues after the message is output.
 *
 * Parameters (all are 32-bit WORD on ND-500):
 *   [I] ErrCode (W INTEGER): Error code number. See SINTRAN III appendix A.
 *
 * Note: On ND-500, INTEGER = 32-bit Word (W type).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "ndmon/mon_error_text.h"

#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch (one CALLG argument; none is 157B),
 * the work below, the generated return. The ND-100 entry (A the code; back at P+1, D holding the
 * code, A, T and X as they were: nd-lang probe MONPC) is mon_nd100_64B. Both come from the
 * calling: block of 64B_WarningMessage.yaml. */
MonResult mon_64B_WarningMessage(MonContext* ctx) {
    return mon_nd500_64B(ctx);
}

/* The work part, the same for both CPUs: CR LF, the text of the code, CR LF, measured on the
 * ND-100 for every code 1 to 377B (nd-lang probe MONPB), for 0, 400B and 177777B (MONPC,
 * an empty text) and for the codes above 377B in metadata/sintran_error_texts_high.txt (MONRF, MONRG). Per the carved L07 ERMSG worker (dual entry ERMSG/QERMS @16714B, closing at
 * 17020B EXIT) the call has no error return; "Error code 0 is illegal" is a note to the caller,
 * and SINTRAN III printed an empty line for it. The ND-500 print was not measured: the same
 * text is printed (inference: one SINTRAN routine for both CPUs). */
MonResult mon_work_64B_WarningMessage(MonContext* ctx, MonArgs_64B* a) {
    mon_log(MON_LOG_INFO, MON_ID_64B ": IN: ErrCode=%oB", (unsigned int)a->ErrCode);
    /* Codes above 377B: the texts measured with nd-lang probes MONRF and MONRG
     * (metadata/sintran_error_texts_high.txt); SINTRAN's lookup reads past its tables for some
     * codes (1101B stopped MONRG with OUTSIDE SEGMENT BOUNDS), so a code not measured stops. */
    if (!mon_error_text_measured(a->ErrCode)) {
        char reason[96];
        snprintf(reason, sizeof reason, "WarningMessage (64B) for error code %oB: not measured on SINTRAN III",
                 (unsigned)a->ErrCode);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    mon_print_error_text(a->ErrCode);
    a->CodeInD = a->ErrCode;   /* the ND-100 return puts it in D, as SINTRAN III did (MONPC) */
    mon_set_success(ctx);
    return MON_SUCCESS;
}
