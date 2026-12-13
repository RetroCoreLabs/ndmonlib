/*
 * MON 254B (172 decimal): GetErrorDevice (GERDV)
 *
 * Gets the logical device number of the error device. The error device may be reserved by an RT program. If this is the case, the monitor call returns the address of the RT description. The error device is the terminal which outputs system errors and RT program messages. The error device is normally the console.
 *
 * Parameters:
 *   [O] ErrorDevice (INTEGER): output
 *   [O] RTProgram (INTEGER): output
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2); the ND-500 entry stops by name (BUGS M104).
 */

#include "mon.h"
#include <stdio.h>
#include "mon_batch.h"
#include "mon_session.h"
#include "mon_calling_gen.h"

MonResult mon_254B_GetErrorDevice(MonContext* ctx) {
    /* TODO: Implement GetErrorDevice (GERDV) */

    /* Log input parameters */

    /* Implementation goes here */

    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M104). */
    mon_request_halt(ctx, "GetErrorDevice (254B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M104 */

    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML), measured on lane 2 with nd-lang probe MONWD
 * (docs/measurements/nd100-calling-forms-batch3-2026-12-09.md): no parameters; back at P+1 with
 * the error device in A (1) and in D the RT description address 023337B, BAK01, the background
 * program of terminal 1, where SYSTEM was logged in; the same from terminal 1 and from terminal 39.
 * T and X as loaded. With nobody on terminal 1, D is 0 (below). Answered here only with the error
 * device never set by SET-ERROR-DEVICE (or set to 1); anything else was not measured and stops by
 * name (BUGS M104). */
MonResult mon_work_254B_GetErrorDevice(MonContext* ctx, MonArgs_254B* a) {
    uint16_t dev = 1u;
    if (mon_error_device_get(&dev) && dev != 1u) {
        static char why[160];
        snprintf(why, sizeof why, "GetErrorDevice (254B) from the ND-100: the error device is %oB; only 1 "
                 "was measured", (unsigned)dev); /* BUGS.md M104 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    /* No user on terminal 1: MONWD on terminal 39 after terminal 1 logged out gave A 1 and D 0, P+1,
     * T X as loaded (nd-lang docs/measurements/moncall-254b-no-user-on-1-lane2-2026-12-13.md). */
    if (!mon_console_user_on()) {
        a->ErrorDevice = 1u;
        a->RTProgram = 0u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    const MonRtDescription* rt = NULL;
    for (MonSession* o = mon_system()->sessions; o && !rt; o = o->next) {
        if (o->terminal_no == 1u) rt = mon_session_rt(o);
    }
    if (!rt) {
        mon_request_halt(ctx, "GetErrorDevice (254B) from the ND-100: a user on terminal 1 whose "
                              "background program is not known (not measured)"); /* BUGS.md M104 */
        return MON_ERROR;
    }
    a->ErrorDevice = 1u;
    a->RTProgram = rt->address;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
