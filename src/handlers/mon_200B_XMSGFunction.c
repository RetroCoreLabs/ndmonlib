/*
 * MON 200B (128 decimal): XMSGFunction (XMSG) - the one entry of SINTRAN III's message system for
 * ND-100 programs (docs/plan-xmsg.md section 3).
 *
 * The register contract (COSMOS Programmer Guide ND-60.164.3 appendix A section 2): T holds the
 * function (XF*, NDInsight SINTRAN/XMSG/XMSG-VALUES-L.SYMB) with option bits in its high byte,
 * A, D and X the parameters; the status comes back in T (>0 done, 0 not finished, <0 an XE
 * error). The call comes back at P+1 for every function, errors too (nd-lang probe MONXA on
 * lane 2, 2026-12-04).
 *
 * Done here, as measured on lane 2 (SINTRAN III VSX/500 L with XMSG M00 running on nd100x,
 * nd-lang tools/image/nd100-probes/MONXA.MAC, docs/measurements/xmsg-first-functions-2026-12-04.md):
 *   XFDUM (T 0): T 1, A 010214B (the password, guide 4.1), D 006707B (the configuration mask),
 *   X the number of XMSG starts since the system start (1 on lane 2 after its boot), whatever
 *   A, D and X held (cases A, B; the same after XFDCT, case N).
 *   XFGET (T 2, A the size in bytes): T 1, A the message id (MESAD), D and X as loaded. The ids
 *   are addresses of 3-word message elements (XMSG-POFTABS-L03.SYMB: XMCHN, XMHAB, XMHAW): a
 *   program's first XFGET after a boot got 161610B on lane 2, in two boots, the next ones
 *   161613B, 161616B, 161621B, and a released id was given again (probe MONXB A, B, F to I; the
 *   kernel core takes the lowest free element, which both measured orders agree with). A size
 *   over 4704B (2500, X4MMX): T 177753B (XEILM), A as loaded (MONXB J).
 *   XFREL (T 3, A the message id): T 1, A as loaded (MONXB G); A 0: T 177772B (XEIBP; MONXB C,
 *   D, E, and MONXA L).
 *   XFOPN (T 10): T 1, A the port number, D and X as loaded (MONXC A). Which port: the free one
 *   closed last, at the start the lowest (MONXC; the kernel core's free stack). On lane 2 a fresh
 *   program got 7 first: the ports below belong to lane 2's own XMSG programs, which sintranx
 *   does not run, so here the first is 1.
 * Stopped by name: the call before the host has started XMSG (what SINTRAN III answers then is
 * not measured), XFDUM with an option bit, and every other function (the kernel core,
 * mon_xmsg.h, is not joined to the registers yet: the port numbers, MESAD and RPORT a program
 * sees are measured for one case only, BUGS.md M59). The ND-500 reaches XMSG through 512B and
 * 513B; a 200B from an ND-500 program stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_xmsg.h"

#include <stdio.h>

/* The first message id a program got on lane 2 (MONXB A, MONXA I), and the element size. */
#define XMSG_LANE2_FIRST_MESAD 0161610u
#define XMSG_MESAD_STEP        3u

/* XFDUM's answer on lane 2 (MONXA cases A, B, N). */
#define XMSG_LANE2_PASSWORD 010214u
#define XMSG_LANE2_CONFIG   006707u

/* Function names, version L/M constants (XMSG-VALUES-L.SYMB), for the stop texts. */
static const char *const xf_names[48] = {
    "XFDUM", "XFDCT", "XFGET", "XFREL", "XFRHD", "XFWHD", "XFREA", "XFWRI", "XFSCM", "XFMST",
    "XFOPN", "XFCLS", "XFSND", "XFRCV", "XFPST", "XFGST", "XFSIN", "XFSRL", "XFABR", "XFABW",
    "XFMLK", "XFMUL", "XFM2P", "XFP2M", "XFRIN", "XFCRD", "XFSTD", "XFDIB", "XFRIB", "XFWIB",
    "XFPRV", "XFRTN", "XFRRH", "XFDUB", "XFWDF", "XFDBK", "XFSMC", "XFDMM", "XFALM", "XFFRM",
    "XFLMP", "XFRRE", "XFCPV", "XFWRT", "XFMRT", "XFSFM", "XFCRR", "XFGSM"
};

static MonResult stop(MonContext *ctx, const char *text)
{
    static char why[200];
    snprintf(why, sizeof why, "200B XMSGFunction: %s", text);
    mon_log(MON_LOG_WARN, "%s", why);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}

/* The ND-500 entry the registry calls: ND-500 programs use 512B and 513B. */
MonResult mon_200B_XMSGFunction(MonContext* ctx) {
    return stop(ctx, "called from an ND-500 program (its doors are 512B and 513B; not measured)");
}

/* The work part (the ND-100 register door). */
MonResult mon_work_200B_XMSGFunction(MonContext* ctx, MonArgs_200B* a) {
    static char text[160];
    const uint32_t fn = a->Function & 0377u;
    const uint32_t options = a->Function & 0177400u;
    a->RegT = a->Function;
    a->RegA = a->InA;
    a->RegD = a->InD;
    a->RegX = a->InX;
    if (mon_xmsg_system_starts() == 0u)
        return stop(ctx, "XMSG is not started in this host (the answer of SINTRAN III without XMSG is not measured)");
    if (fn == 0u && options == 0u) {
        a->RegT = 1u;
        a->RegA = XMSG_LANE2_PASSWORD;
        a->RegD = XMSG_LANE2_CONFIG;
        a->RegX = mon_xmsg_system_starts();
        mon_log(MON_LOG_DEBUG, "200B XFDUM: T 1, A %06o, D %06o, X %u", (unsigned)a->RegA,
                (unsigned)a->RegD, (unsigned)a->RegX);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (options == 0u && (fn == 2u || fn == 3u || fn == 10u)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "the session has no background program, so no XMSG task (not measured)");
        if (fn == 10u) {  /* XFOPN */
            uint16_t port = 0;
            const int st = mon_xmsg_open(k, task, &port);
            if (st != 1) {
                snprintf(text, sizeof text, "XFOPN gave XMSG error %d, whose answer is not measured", st);
                return stop(ctx, text);
            }
            a->RegT = 1u;
            a->RegA = port;
        } else if (fn == 2u) {   /* XFGET */
            uint16_t msg = 0;
            const int st = mon_xmsg_get(k, task, a->InA, &msg);
            if (st == 1) {
                a->RegT = 1u;
                a->RegA = (uint16_t)(XMSG_LANE2_FIRST_MESAD + XMSG_MESAD_STEP * (msg - 1u));
            } else if (st == MON_XE_ILM) {
                a->RegT = (uint16_t)st;   /* XEILM, A as loaded (MONXB J) */
            } else {
                snprintf(text, sizeof text, "XFGET of %u bytes gave XMSG error %d, whose answer is not measured",
                         (unsigned)a->InA, st);
                return stop(ctx, text);
            }
        } else {          /* XFREL */
            if (a->InA == 0u) {
                a->RegT = (uint16_t)MON_XE_IBP;   /* MONXB C, D, E */
            } else {
                const uint32_t off = (uint32_t)a->InA - XMSG_LANE2_FIRST_MESAD;
                const int on_grid = a->InA >= XMSG_LANE2_FIRST_MESAD && off % XMSG_MESAD_STEP == 0u;
                const int st = on_grid ? mon_xmsg_release_msg(k, task, (uint16_t)(off / XMSG_MESAD_STEP + 1u)) : 0;
                if (st != 1) {
                    snprintf(text, sizeof text, "XFREL of %06oB, not a message of this program: the answer is not measured",
                             (unsigned)a->InA);
                    return stop(ctx, text);
                }
                a->RegT = 1u;
            }
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    snprintf(text, sizeof text, "function %s (T %06oB, A %06oB, D %06oB, X %06oB) is not built (BUGS.md M59)",
             fn < 48u ? xf_names[fn] : "beyond XFGSM", (unsigned)a->Function, (unsigned)a->InA,
             (unsigned)a->InD, (unsigned)a->InX);
    return stop(ctx, text);
}
