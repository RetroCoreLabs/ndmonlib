/*
 * MON 347B (231 decimal): NucleusFunction (NUCL) - the call into the NUCLEUS server.
 *
 * The ND-100 worker, from the carve (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/,
 * all addresses octal):
 *   - MCTAB[347B] (044-S3IDPIT, 006167B) = 047072B, symbol SERVE (SYMBOL-1-LIST line 7082;
 *     domino-nucleus-io/NUCLEUS-PRIMITIVES-CARVE.md section 6). The name MGDAE that MON-CALL-INDEX.md and
 *     mon-analysis/347B-GetEscLocalChars give this slot is a symbol value collision: on lane 2 347B does
 *     not give what 230B gives (below).
 *   - SERVE (listing domino-nucleus-io/a-snucl-enkic.txt):
 *       047073B  LDX 125153B, the NUCLEUS server's datafield
 *       047074B  LDA ,X 1: word 1, set while the server runs
 *       047075B  JAZ -> 047116B: 0 -> LDA (101025B NNOTI); STA ,B 12 (the saved A); out through
 *                047120B-047123B (the normal return, P+1)
 *       047076B-047112B  the server runs: the function is the saved T (047076B LDA ,B 11), 0 to 13B (else
 *                101033B NILLF into the saved A, 047113B), X := word 21B of the datafield, MST PIE, into
 *                the server. Lane 2 with the NUCLEUS running (nd-lang probe MXRN,
 *                docs/measurements/xmsg-round5-lane2-2026-12-14.md section 4): T 14B, 177777B and 20B each
 *                gave A 101033B, D T X unchanged, also T 20B with A 1.
 * ndmonlib has no NUCLEUS server, so word 1 of its datafield is 0 and the call takes the first path.
 * Measured on lane 2 (SINTRAN III VSX/500 L on nd100x, ND-100 background program of SYSTEM on terminal 1;
 * nd-lang probe R21B, docs/measurements/moncall-321b-other-terminal-lane2-2026-12-13.md section 3):
 * A 0 with T 1, 44B, 2 and 100B: back at P+1, A 101025B, D T X unchanged; 230B on the same terminals gave
 * the escape character instead. The function (the saved T) is read only on the path where the server runs
 * (047076B), so any T gets the same answer here. The ND-500 door (5SERVER, ENUCL 050123B) is a different path and
 * stops by name. Programs that call it: ECHOUD, ECHOPL, ECHOMA, FINGER, TCCOM (ndmonlib BUGS.md M104).
 */

#include "mon.h"
#include "mon_calling_gen.h"

#define NUCLEUS_NNOTI 0101025u   /* NNOTI, the word at 047130B */

MonResult mon_work_347B_NucleusFunction(MonContext* ctx, MonArgs_347B* a) {
    a->Status = NUCLEUS_NNOTI;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_347B_NucleusFunction(MonContext* ctx) {
    mon_request_halt(ctx, "NucleusFunction (347B) from an ND-500 program (5SERVER, ENUCL 050123B) was not "
                          "measured");
    return MON_ERROR;
}
