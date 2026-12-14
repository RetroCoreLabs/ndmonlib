/*
 * MON 206B (134 decimal): TerminationHandling (EDTRM)
 *
 * Switches termination handling on and off.
 *
 * Parameters:
 *   [I] EnDisFlag (INTEGER): 1 on, 0 off
 *   [I] Flag (INTEGER): 1 user break, 2 fatal errors, 0 both (always 0 for RT programs)
 *
 * SINTRAN III (NPL RP-P2-MONCALLS.NPL, SUBR EDTRM at 102146B; resident, MON-CALL-INDEX EDTRM=102265B, no
 * carve folder): CALL GET2; a background program with Flag 0, or an RT program with Flag above 0, goes to
 * ILLPA (174B ILLEGAL PARAMETER). An RT program sets or clears FLRTTERM (ILLPA when RTTERM is 0). A
 * background program goes to ILLPA when TRMDEF is 0, else sets or clears bit 0 (user break) and bit 1 (fatal
 * error) of FLBGTERM; A 0 on success. Where TRMDEF is set is not in the NPL sources (only its test is).
 *
 * ND-100 (measured on lane 2, nd-lang probe MB8B, SYSTEM on terminal 1, a background program,
 * docs/measurements/monb8-2026-12-14.md section 2): A the parameter list (entry 0 EnDisFlag, entry 1 Flag);
 * every case (EnDisFlag 1 with Flag 1, 2, 0, 3; EnDisFlag 0 with Flag 0, 1, 2) came back at P+1 with A 174B,
 * D T X as loaded, nothing printed: TRMDEF was 0. ndmonlib has nothing that sets TRMDEF, so a background
 * program always gets 174B. The entry is mon_nd100_206B, generated from 206B_TerminationHandling.yaml.
 * From an RT program (lane 2, probe MB8B started with RT by SYSTEM, nd-lang commands MB9A,
 * docs/measurements/monb9-2026-12-14.md section 1), as the NPL says: Flag above 0 gives 174B; Flag 0 with
 * EnDisFlag 0 clears FLRTTERM and gives A 0; Flag 0 with EnDisFlag 1 gives 174B, as RTTERM was 0 (where RTTERM
 * is set is not in the NPL sources; ndmonlib has nothing that sets it). Always P+1, D T X as loaded, nothing
 * printed. FLRTTERM is MonRtProgram.term_handling; nothing in ndmonlib reads it yet.
 *
 * ND-500: not measured; stopped by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_rt.h"
#include "mon_session.h"

MonResult mon_206B_TerminationHandling(MonContext* ctx) {
    mon_request_halt(ctx, "TerminationHandling (206B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The ND-100 work part: A the list of the two parameters' addresses, back at P+1 with the status in A. */
MonResult mon_work_206B_TerminationHandling(MonContext* ctx, MonArgs_206B* a) {
    MonRtProgram* const rt = mon_session()->rt_program;
    if (rt != NULL) {
        /* NPL EDTRM 102154B: an RT program with Flag above 0 is ILLPA */
        if (a->Flag != 0u) {
            mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B */
            return MON_ERROR;
        }
        if (a->EnDisFlag == 0u) {
            rt->term_handling = 0; /* 102163B 0=:FLRTTERM */
            return MON_SUCCESS;
        }
        /* 102165B IF RTTERM=0 GO ILLPA: RTTERM was 0 on lane 2 (MB9A case 03) and ndmonlib never sets it */
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B */
        return MON_ERROR;
    }
    /* A background program: Flag 0 is ILLPA (NPL), and any other Flag is ILLPA while TRMDEF is 0 (MB8B, every
     * case 174B) */
    mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B */
    return MON_ERROR;
}
