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
 * D T X as loaded, nothing printed: TRMDEF was 0. Here TRMDEF is MonSystem.term_count (DEFINE-
 * TERMINATION-HANDLING B sets it). The entry is mon_nd100_206B, generated from 206B_TerminationHandling.yaml.
 * From an RT program (lane 2, probe MB8B started with RT by SYSTEM, nd-lang commands MB9A,
 * docs/measurements/monb9-2026-12-14.md section 1), as the NPL says: Flag above 0 gives 174B; Flag 0 with
 * EnDisFlag 0 clears FLRTTERM and gives A 0; Flag 0 with EnDisFlag 1 gives 174B, as RTTERM was 0 (where RTTERM
 * is set is not in the NPL sources; ndmonlib has nothing that sets it). Always P+1, D T X as loaded, nothing
 * printed. FLRTTERM is MonRtProgram.term_handling; nothing in ndmonlib reads it yet.
 *
 * ND-500 (lane 2, nd-lang probes G206A and G206C, user LANE2, a direct call linked with DEFINE-ENTRY TM
 * 37000000206B P, docs/measurements/monb9-2026-12-14.md section 2): every case (the seven of MB8B) took the
 * normal return, ERRCODE 0, both parameters unchanged, and the routine value (W1) was 1013B, also when W1
 * held another value straight before the call (G206C). The L07 carve of 030-S3SM5 (NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/030-S3SM5.dis, symbols N500-SYMBOLS) says what it is:
 * MCALL (064451B) loads the call number (064516B LDA ,X 13), checks it against 376B (064520B), and reads the
 * ND-500 monitor's call table, whose word for 206B (040266B) is 0; a 0 goes to ILNMO (064535B), which
 * prints "Illegal monitor call number" only when its flag (,B -44) is set, then loads the word at 064615B,
 * 001013B (E1013, "Illegal monitor call number" in the manual's ND-500 error table), and goes to MONER
 * (065373B). So 206B is not an ND-500 monitor call at all. The same table holds 0 for 175B to 205B too;
 * those were not measured and are not touched here.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_rt.h"
#include "mon_session.h"

#include <stdio.h>

MonResult mon_206B_TerminationHandling(MonContext* ctx) {
    /* As measured (G206A, G206C): the normal return with 1013B in W1, the parameters not written; the
     * error-return flag is left alone, as the probes saw no error exit and ERRCODE 0 (as 321B, G321N) */
    if (ctx->set_i1) ctx->set_i1(ctx->cpu, 01013u); /* E1013 Illegal monitor call number, 064615B */
    mon_set_success(ctx);
    return MON_SUCCESS;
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
     * case 174B). With a termination defined (DEFINE-TERMINATION-HANDLING,B,LIST-FILES HELLO first: nd-lang command
     * file TRM2, docs/measurements/termination-handling-lane2-2026-12-20.md) the seven cases of MB8B gave A 0 but
     * for Flag 0 (174B): EnDisFlag 1 with Flag 1, 2 and 3, EnDisFlag 0 with Flag 1 and 2. That FLBGTERM held the
     * bits is read from what followed: after the last case (EnDisFlag 1, Flag 3) ESCAPE in a program ran the
     * termination commands. EnDisFlag 0 with Flag 3, and a Flag above 3, were not measured. */
    if (mon_system()->term_count == 0u || a->Flag == 0u)
    {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B */
        return MON_ERROR;
    }
    if (a->Flag > 3u || (a->EnDisFlag == 0u && a->Flag == 3u))
    {
        static char why[96];
        snprintf(why, sizeof why,
                 "206B TerminationHandling with EnDisFlag %u and Flag %u: not measured",
                 (unsigned)a->EnDisFlag, (unsigned)a->Flag);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    MonSession *const s = mon_session();
    if (a->EnDisFlag != 0u)
    {
        s->bg_term = (uint16_t)(s->bg_term | a->Flag);
    }
    else
    {
        s->bg_term = (uint16_t)(s->bg_term & ~a->Flag);
    }
    return MON_SUCCESS;
}
