/*
 * MON 315B (205 decimal): LAMUFunction (MLAMU)
 *
 * Performs various functions on the LAMU system. A LAMU is a logically addressed memory unit. The LAMU system is an extension to the ND-100 segment structure. Programs may address more space than provided by the 3 available segments.
 *
 * Parameters:
 *   [I] Func (INTEGER): input
 *   [IO] Para2 (INTEGER): in/out
 *   [IO] Para3 (INTEGER): in/out
 *   [IO] Para4 (INTEGER): in/out
 *
 * The ND-500 entry stops by name: no ND-500 form was measured. The ND-100 form is
 * mon_work_315B_LAMUFunction below.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_errors.h"
#include "mon_session.h"   /* user, rt_program */
#include <stdio.h>
#include <string.h>

/* The ND-500 form: not measured, stops by name (BUGS.md M116). */
MonResult mon_315B_LAMUFunction(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "Func");
    mon_request_halt(ctx, "LAMUFunction (315B) from an ND-500 program is not built");
    return MON_ERROR;
}

/* SINTRAN III's error numbers for the LAMU system (mon_error_text.c), as lane 2 gave them */
#define LAMU_NOT_AUTHORIZED    0025u   /* YOU ARE NOT AUTHORIZED TO DO THIS (TELNET-SERV-B05's text, MT51) */
#define LAMU_ILLEGAL_PARAMETER 0174u  /* ILLEGAL PARAMETER                 */
#define LAMU_ILLEGAL_RANGE     0271u   /* ILLEGAL RANGE OF LAMU IDENTIFIER  */
#define LAMU_ILLEGAL_RT        0274u   /* ILLEGAL RT-PROGRAM                */
#define LAMU_NOT_CONNECTED     0276u   /* LAMU NOT CONNECTED                */
#define LAMU_NO_AREA           0277u   /* NO LAMU AREA BIG ENOUGH           */
#define LAMU_NOT_DEFINED       0300u   /* LAMU NOT DEFINED                  */

/* ND-100 form (calling.nd100 in the YAML; the manual's MAC example and the library routine that
 * TELNET-SERV-B05 and XBU0001R call): A the address of a list of four addresses, of Func, Para2,
 * Para3 and Para4. On success the skip return with A 0; on an error P+1 with the code in A; D T X as
 * loaded and the four cells not written, every case measured. Measured on lane 2 with nd-lang probes
 * MONLB and MONLC (SYSTEM on terminal 1, a background program, a pack on which no LAMU is defined;
 * nd-lang docs/measurements/moncall-315b-nd100-2026-12-11.md), all numbers octal:
 *   Func 0, 13, 177, 177777 (any Para2)                         174B
 *   Func 2, 3, 7, 10 with Para2 1 or 2                           300B LAMU NOT DEFINED
 *   Func 3, 7, 10 with Para2 0                                   271B
 *   Func 4 (disconnect), Para3 Para4 0: Para2 0, 77, 377, 400    271B
 *                                       Para2 1, 2               276B LAMU NOT CONNECTED
 *                                       Para2 177777             skip, A 0
 *   Func 4, Para2 1, Para3 1, Para4 1                            274B ILLEGAL RT-PROGRAM
 * Probe M2LA (SYSTEM, 2026-12-23; the form OR-MAIN-EN-C00 uses in round 52):
 *   Func 4, Para2 133B, Para3 0, Para4 36153B or 0               271B
 *   Func 4, Para2 133B, Para3 1, Para4 36153B                    274B
 *   Func 4, Para2 3, Para3 Para4 0                               276B
 *   Func 11 and 12 with Para2 0                                  277B
 * No LAMU can be defined here: function 1 (create) stops by name, so no LAMU exists and none is
 * connected, as on the measured pack. Every other case (Para2 3 to 76 and above 400, function 1, other
 * Para3/Para4, a Para2 not measured for its function) stops by name. BUGS.md M116. */
MonResult mon_work_315B_LAMUFunction(MonContext* ctx, MonArgs_315B* a) {
    static char why[200];
    const uint16_t fn = (uint16_t)a->Func;
    const uint16_t id = (uint16_t)a->Para2;
    const uint16_t p3 = (uint16_t)a->Para3;
    const uint16_t p4 = (uint16_t)a->Para4;
    uint16_t code = 0u;
    bool known = false;

    /* The user check (NDInsight L-VSX-500 mon-analysis/315B-LAMUFunction README "What it does" 2-3,
     * MLAMU 064224B in 025-S3IRPIT): after the 174B check and before every function but 10B (3 and 4
     * only with Para3 nonzero), a program whose frame word B+17B bits 0-1 are set gets 25B unless it is
     * a background program and PASST (144037B, the background's password type: 2 = user SYSTEM, NPL
     * 5P-P2-MON60.NPL 032362) is 1 or more. Measured as TCP-IP, an ordinary user, a background program:
     * function 12B with 0 0 0, 0 6 272B and 0 1 100B gave 25B at P+1, D T X and the cells as loaded
     * (nd-lang lane2-commands/MT51.cmds, docs/measurements/monb5-2026-12-14.md). What B+17B is and which
     * users other than SYSTEM have PASST 1 or more are not read, so an RT program, user RT and every other
     * function for a user other than SYSTEM stop by name. BUGS.md M116. */
    const MonSession* s = mon_session();
    const bool checked = fn != 010u && !((fn == 3u || fn == 4u) && p3 == 0u);
    const bool system_user = strcmp(s->user, "SYSTEM") == 0;
    if (fn != 0u && fn < 013u && checked && (s->rt_program != NULL || !system_user)) {
        if (s->rt_program == NULL && fn == 012u && strcmp(s->user, "RT") != 0) {
            mon_set_error(ctx, LAMU_NOT_AUTHORIZED);   /* MT51: MONLF a, b; MONLE b */
            return MON_ERROR;
        }
        snprintf(why, sizeof why, "LAMUFunction (315B) from an ND-100 %s of user %s, function %oB: the user check "
                 "is not measured for it", s->rt_program != NULL ? "RT program" : "background program",
                 s->user, (unsigned)fn); /* BUGS.md M116 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    if (fn == 0u || fn >= 013u) {
        code = LAMU_ILLEGAL_PARAMETER;                /* MONLB a, b, f, h; MONLC m */
        known = true;
    }
    else if (fn == 4u && id == 0133u && p3 == 0u && (p4 == 0u || p4 == 036153u))
    {
        code = LAMU_ILLEGAL_RANGE; /* M2LA a, b */
        known = true;
    }
    else if (fn == 4u && id == 0133u && p3 == 1u && p4 == 036153u)
    {
        code = LAMU_ILLEGAL_RT; /* M2LA c */
        known = true;
    }
    else if (fn == 4u && p3 == 0u && p4 == 0u)
    {
        if (id == 0177777u) {
            known = true;                              /* MONLC h: skip, A 0 */
        } else if (id == 0u || id == 077u || id == 0377u || id == 0400u) {
            code = LAMU_ILLEGAL_RANGE;                 /* MONLB c, MONLC e, f, g */
            known = true;
        }
        else if (id == 1u || id == 2u || id == 3u)
        {
            code = LAMU_NOT_CONNECTED; /* MONLB d, MONLC d, n; M2LA d */
            known = true;
        }
    }
    else if (fn == 4u && id == 1u && p3 == 1u && p4 == 1u)
    {
        code = LAMU_ILLEGAL_RT;                        /* MONLC p */
        known = true;
    }
    else if ((fn == 2u || fn == 3u || fn == 7u || fn == 010u) && p3 == 0u && p4 == 0u)
    {
        if (id == 1u || id == 2u) {
            code = LAMU_NOT_DEFINED;                   /* MONLC b, c, i, j, o */
            known = !(fn == 2u && id == 2u) && !((fn == 3u || fn == 7u) && id == 2u);
        } else if (id == 0u && fn != 2u) {
            code = LAMU_ILLEGAL_RANGE;                 /* MONLB e, g; MONLC a */
            known = true;
        }
    }
    else if ((fn == 011u || fn == 012u) && id == 0u && p3 == 0u && p4 == 0u)
    {
        code = LAMU_NO_AREA;                           /* MONLC k, l */
        known = true;
    }

    if (!known) {
        snprintf(why, sizeof why, "LAMUFunction (315B) from an ND-100 program, function %oB with %oB %oB %oB, "
                 "is not built", (unsigned)fn, (unsigned)id, (unsigned)p3, (unsigned)p4); /* BUGS.md M116 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (code != 0u) {
        mon_set_error(ctx, code);
        return MON_ERROR;
    }
    a->Status = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
