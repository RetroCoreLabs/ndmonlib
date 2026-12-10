/*
 * MON 331B (217 decimal): DiskMirroring (MSYSU)
 *
 * Disk-mirroring control, an internal call of the ND-100 (manual section 2.14). NPL: MSYSU in
 * RP-P2-MSYSU.NPL (NDInsight SINTRAN/NPL-SOURCE/NPL), in this order:
 *   CALL GETIM                     the parameter list, D0..D2
 *   X:=D2; CALL R1USR; A=:D3       read the amount word
 *   X:=D2; "0"; CALL W1USR         zero the returned amount
 *   IF BACKGROUND><0 THEN IF "BFIELD".PASSTYPE=0 THEN NAUT=:ZAREG; GO MXRET
 *   IF D0<<=17 THEN GOSW ...       the 16 DIMIR functions (UKFNC above 17)
 *
 * What SINTRAN III VSX/500 L did from an ND-100 background program of SYSTEM (lane 2, nd-lang probes
 * MONHA rows a to e and MONGC; nd-lang docs/measurements/moncall-331b-205b-nd100-2026-12-10.md):
 * A is the list address (with T and X 0 the amount word named in the list was still zeroed); for
 * functions 0, 1 and 20B the amount word was set to 0 and the call came back at P+1 with A 106160B,
 * D T X as loaded. The function made no difference, as the NPL order says: the background test comes
 * before it. That 106160B is NAUT is read from the NPL order, not from a symbol value.
 *
 * Not measured, stops by name (ndmonlib docs/BUGS.md M113): an RT program (not background), and a
 * background program of any user but SYSTEM (PASSTYPE is not kept here; SYSTEM's was 0 on lane 2).
 * No ND-500 entry: the manual marks the call ND-100 only, and it is not registered.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_session.h"
#include "mon_calling_gen.h"

#include <string.h>

/* The code lane 2 gave a background program of SYSTEM (MONHA): NAUT by the NPL order */
#define MON_331B_NOT_AUTHORIZED 0106160

MonResult mon_work_331B_DiskMirroring(MonContext* ctx, MonArgs_331B* a) {
    MonSession* s = mon_session();
    if (s == NULL || s->rt_program != NULL) {
        mon_request_halt(ctx, "DiskMirroring (331B) from an RT program: not measured"); /* BUGS.md M113 */
        return MON_ERROR;
    }
    if (strcmp(s->user, "SYSTEM") != 0) {
        mon_request_halt(ctx, "DiskMirroring (331B) from a background program of a user other than SYSTEM: "
                              "not measured"); /* BUGS.md M113 */
        return MON_ERROR;
    }
    /* X:=D2; CALL R1USR (read, value unused before the test), then X:=D2; "0"; CALL W1USR */
    uint8_t amount[2];
    mon_area_get(&a->Amount, amount, sizeof amount);
    static const uint8_t zero[2] = { 0, 0 };
    mon_area_put(&a->Amount, zero, sizeof zero);
    mon_log(MON_LOG_INFO, "MON 331B: function %oB, amount word zeroed (was %o), background of SYSTEM: "
            "A 106160B at P+1, as on lane 2",
            (unsigned)a->SubFunction, (unsigned)((amount[0] << 8) | amount[1]));
    (void)a->ParamArray;
    mon_set_error(ctx, MON_331B_NOT_AUTHORIZED);
    return MON_ERROR;
}
