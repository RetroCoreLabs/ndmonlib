/*
 * MON 320B (208 decimal) - UELOG (User Environment login), ND-100/ND-500.
 *
 * Logs a user into a User Environment (sibling of UECOM 317B / UEADM 321B).
 * Source: ND-860228-2-EN SINTRAN III Monitor Calls line 2614 (name-only);
 * carve tools/.../re/mon-analysis/320B-UELogin/. See
 * Developer/MON/calls/320B_UELogin.yaml.
 *
 * What SINTRAN III does, measured (probe MC36, lane 2: SINTRAN III VSX/500 L on nd100x
 * with its emulated ND-5000, the work user LANE2; nd-lang
 * docs/measurements/moncalls-m9-2026-11-30.md): an ND-500 program that makes the call
 * directly, CALLG 37000000320B,1,v with the word v = 36 (the form and the value of the
 * ND Linker B01 and CONVERT-DOM-A03 callers), gets the error return with W1 = 107,
 * 153B Illegal address reference in monitor call. v is left as it was.
 *
 * Only that form was measured. Another number of parameters or another word value stops
 * the call by name.
 *
 * Both ND callers (convert-dom-a03 @0802CB59, linker-b01 @B004F42E) execute `clrk`
 * right after the call and return, so they go on after the error return as SINTRAN III
 * gives it.
 */

#include "ndmon/mon.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_log.h"

MonResult mon_320B_UELogin(MonContext* ctx) {
    if (ctx->arg_count != 1u || mon_read_param_word(ctx, 0) != 36u) {
        mon_request_halt(ctx, "UELogin (320B): only one parameter holding 36 was measured "
                              "under SINTRAN III (153B)");
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, "MON 320B UELOG: one parameter, 36: 153B as SINTRAN III (MC36)");
    mon_set_error(ctx, MON_ERR_ILLEGAL_ADDRESS);  /* 153B */
    return MON_ERROR;
}
