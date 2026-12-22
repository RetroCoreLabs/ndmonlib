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
 * A is the list address (with T and X 0 the amount word named in the list was still zeroed), the
 * amount word was set to 0 and the call came back at P+1 with A 106160B, D T X as loaded.
 * Where the 106160B comes from, nd100x debugger stops in MSYSU on lane 2 (L entry 132567B, 2026-12-22;
 * ndmonlib docs/BUGS.md M113): the rights test at 132602B-132611B (BACKGROUND, BFIELD.PASSTYPE) was
 * passed by MONHA's rows and by ER-S3WD-MANA-D01 alike (BACKGROUND 1, PASSTYPE 2), so it is not NAUT;
 * MONHA's rows then reached ILFNC (132645B LDA 101, A 106160B after it): UKFNC, the illegal function.
 * The code at 132620B-132623B takes the function word (LDA ,B 20), SAT 17, and a function above 17B
 * jumps to ILFNC; the jump table's entry for function 0 (132625B JMP 20) goes there too. MONHA's lists
 * held the function as a value, read by SINTRAN as an address, so their functions were other words.
 * Functions 1 to 17B (the DIMIR functions; ER-S3WD-MANA-D01's 17B goes on on lane 2) are not measured.
 *
 * Not measured, stops by name (ndmonlib docs/BUGS.md M113): an RT program (not background), and a
 * background program of any user but SYSTEM (PASSTYPE is not kept here; SYSTEM's was 0 on lane 2).
 * No ND-500 entry: the manual marks the call ND-100 only, and it is not registered.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_session.h"
#include "mon_calling_gen.h"

#include <stdio.h>
#include <string.h>

/* UKFNC, the illegal function: ILFNC at 132645B (debugger stops, BUGS.md M113) */
#define MON_331B_ILLEGAL_FUNCTION 0106160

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
    const uint16_t fn = (uint16_t)a->SubFunction;
    const unsigned count = (unsigned)((amount[0] << 8) | amount[1]);
    if (fn == 017u && count == 2u)
    {
        /* D9FLE (RP-P2-MSYSU.NPL: CALL DFLEA; GO OUT1; GO FIN): DFLEA reads D3 (the amount word read above) words of
         * the parameter array and calls 9FLEA, the interface to ERS (the Error Reporting System); FIN gives A 0 and
         * the skip return. Lane 2 (nd100x debugger, ER-S3WD-MANA-D01's call: A 66B, T 117000B, amount word 2;
         * ndmonlib docs/BUGS.md M113): stops at D9FLE 132720B, FIN 132723B, OUT2 132724B and OUT1 132726B with A 0,
         * the program went on, and the ERS watchdog then printed WARNING 1170B:1B "SEC number has been reported for
         * which no SSI is defined, SEC 117000B". The words go to ERS, and this SINTRAN has no ERS: they are not
         * passed on (BUGS.md M113). D9FLE refuses a count above SYUWL (UKPAR); SYUWL is not known, so only the
         * measured count, 2, is built. */
        mon_log(
            MON_LOG_INFO,
            "MON 331B: function 17B (9FLEA), 2 words: amount word zeroed, A 0, the skip return; "
            "no ERS here, the words are not passed on");
        a->Status = 0u; /* FIN: "0" */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (fn != 0u && fn <= 017u)
    {
        char why[160];
        snprintf(why, sizeof why,
                 "DiskMirroring (331B) function %oB, a DIMIR function: what SINTRAN III does "
                 "is not measured",
                 (unsigned)fn); /* BUGS.md M113 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    mon_log(MON_LOG_INFO,
            "MON 331B: function %oB, amount word zeroed (was %o): ILFNC, A 106160B at P+1, as on "
            "lane 2",
            (unsigned)fn, (unsigned)((amount[0] << 8) | amount[1]));
    (void)a->ParamArray;
    mon_set_error(ctx, MON_331B_ILLEGAL_FUNCTION);
    return MON_ERROR;
}
