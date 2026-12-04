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
 * Stopped by name: the call before the host has started XMSG (what SINTRAN III answers then is
 * not measured), XFDUM with an option bit, and every other function (the kernel core,
 * mon_xmsg.h, is not joined to the registers yet: the port numbers, MESAD and RPORT a program
 * sees are measured for one case only, BUGS.md M59). The ND-500 reaches XMSG through 512B and
 * 513B; a 200B from an ND-500 program stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_xmsg.h"

#include <stdio.h>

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
    snprintf(text, sizeof text, "function %s (T %06oB, A %06oB, D %06oB, X %06oB) is not built (BUGS.md M59)",
             fn < 48u ? xf_names[fn] : "beyond XFGSM", (unsigned)a->Function, (unsigned)a->InA,
             (unsigned)a->InD, (unsigned)a->InX);
    return stop(ctx, text);
}
