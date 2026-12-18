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
 *   program got 7 first: ports 1 to 6 were taken there (which programs hold them is not listed;
 *   on D100 LIST-NAMES showed XMSG's own servers on ports 3, 4, 8, 9, NDInsight
 *   SINTRAN/XMSG/DOC/XMSG-COMMAND-REFERENCE.md). sintranx runs no such server, so its first is 1.
 *   XFWRI (T 7, A the user buffer, D bytes, X displacement, -1 the current one): T 1, A and X as
 *   loaded, D the bytes written, into the current message (the last XFGET's); an odd
 *   displacement is rounded up and the byte passed over is 0; with XFRES (bit 12) the length is
 *   0 first (MONXD B, C, D, F, H, I). With no current message: T 177765B (XENDM), A and D as
 *   loaded (MONXD K).
 *   XFREA (T 6, A the user buffer, D bytes, X displacement): T 1, A and X as loaded, D the bytes
 *   read (MONXD F). With X -1 at the end of the message the read starts again at byte 0 (MONXW I,
 *   MONXX I to K). With bit 15 (T 100006B, as XMP-100-1-B02 XMPOPNM calls it): the same answers;
 *   with no current message T 177765B (XENDM), A D X as loaded (MONXW K, MONXX M). XFREL 100003B:
 *   as XFREL 3 (MONXW J). XFREL of -1 (T 3 or 100003B): the current message released, T 1, A D X
 *   as loaded; with none XENDM (MONXY). XFREA T 6 with none current: XENDM (MONXY S).
 *   XFRHD (T 4, A the message id): T 1, A D X bytes 0-5; the displacement becomes 6 (MONXD G, I).
 *   XFRHD with A 177777B (-1): the current message; with none T 177765B (XENDM), A D X as loaded (MONXH).
 *   XFCLS (T 11, A the port, -1 or -2 every port): T 1, A D X as loaded; a closed port T 177752B
 *   (XEIPN); queued messages go with the port, a received one stays current (MONXJ).
 *   XFMST (T 9, A the message id) of a buffer of the program's own XFGET: T 1, A 0, D 0, X its
 *   length (MONXD E, I); of a received message (also by -1, and after XFREA): T the type (2 XMROU
 *   for a letter XROUT delivered by name, 1 XMTNO for one sent straight to the port), A D the
 *   magic number of the port it was sent from (for a routed letter its sender's, not XROUT's), X
 *   the length; of a released element T 177763B (XEBFC), A D X as loaded (nd-lang probe MONXZ O,
 *   P, R, T, Y, Z; Communication Guide ND-60.134.2 4.3.2.12).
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
#include "mon_wait.h"

#include <stdio.h>
#include <string.h>

/* The first message id a program got on lane 2 (MONXB A, MONXA I), and the element size. */
#define XMSG_LANE2_FIRST_MESAD 0161610u
/* RT index 0: DUMMY, the first RT description of SINTRAN III L07 (SYMBOL-2-LIST DUMMY=012071).
 * XFM2P's X for a local port is (the owner's RT description - this) / 26B (MFM2P 127017B, BUGS M110). */
#define XMSG_RT_INDEX_0 012071u
#define XMSG_MESAD_STEP        3u
/* XFSMC: the most calls in one list. Lane 2 ran 10B and gave XETMU from 12B (nd-lang probe MONZZ;
 * X4MCB, a generation value: the D100 dump of segments 33/34 holds 5 at 120506B). */
#define XMSG_MULTICALL_MAX     010u
#define XMSG_XE_TMU            0177726u   /* XETMU -42, too many multi-call functions (XMSG-VALUES-L.SYMB) */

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
    static char why[220];
    /* the door the program came through: 200B (ND-100), 512B or 513B (ND-500) */
    const char *door = ctx->mon_number == 0512u ? "512B XMSGCallA" :
                       ctx->mon_number == 0513u ? "513B XMSGCallB" : "200B XMSGFunction";
    snprintf(why, sizeof why, "%s: %s", door, text);
    mon_log(MON_LOG_WARN, "%s", why);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}

/* The ND-500 entry the registry calls: ND-500 programs use 512B and 513B. */
MonResult mon_200B_XMSGFunction(MonContext* ctx) {
    /* V:200B.nd500_door */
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
        /* V:200B.nd100_not_started */
        return stop(ctx, "XMSG is not started in this host (the answer of SINTRAN III without XMSG is not measured)");
    /* V:200B.nd100_xfdum */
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
    /* XFDCT (Communication Guide ND-60.134.2 4.3.1.5): the task's ports closed and its messages
     * freed, as at the return to the command processor. nd-lang probe MONXO on lane 2: T 1, A D X
     * as loaded (C, H: 1111B 2222B 3333B); after it XFCLS of the port gives XEIPN, XFREL of its
     * message XEBFC, XFRHD of -1 XENDM, and XFOPN works (MONXA M, MONXK J: the same with 0). */
    /* V:200B.nd100_xfdct */
    if (fn == 1u && options == 0u) {
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFDCT: the session has no background program, so no XMSG task (not measured)");
        mon_xmsg_task_end(mon_xmsg_system(), task);
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFREA and XFREL with bit 15 (XFWTF; T 100006B, 100003B), as the real XMP-100-1-B02 XMPOPNM
     * makes them after its XFRCV: answered as with no option. nd-lang probes MONXW and MONXX on
     * lane 2 (docs/measurements/xmsg-xfrea-bit15-2026-12-05.md there): a read of a received message,
     * one at its end, one with none current (XENDM) and one of a length-0 message gave the same
     * registers and bytes with T 100006B as with T 6; XFREL 100003B T 1, A as loaded as XFREL 3. */
    /* V:200B.nd100_xfrel */
    if ((options == 0u && (fn == 2u || fn == 3u || fn == 4u || fn == 6u || fn == 8u || fn == 9u || fn == 10u))
        || (options == MON_XF_OPT_WTF && (fn == 2u || fn == 3u || fn == 6u))
        || (fn == 7u && (options & ~(uint32_t)MON_XF_OPT_RES) == 0u)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "the session has no background program, so no XMSG task (not measured)");
        uint16_t msg = 0;
        /* V:200B.nd100_xfscm */
        if (fn == 8u) {
            /* XFSCM (Communication Guide ND-60.134.2 4.3.2.13): A the message, D the port (>= 0:
             * the port's current message too; 0 the default port). XMSG kernel L03 MFSCM 124530B
             * (carved). nd-lang probes MONXP and MONXR on lane 2: T 1 and A D X as loaded (MONXP
             * D, G, K, P; MONXR G, I; the message is then current, MONXR H); A 0 or off the id
             * grid XEIBP (MONXP I, L), a released message XEBFC (N), a port not held XEIPN (J),
             * each with A D X as loaded. */
            const uint32_t off = (uint32_t)a->InA - XMSG_LANE2_FIRST_MESAD;
            const int on_grid = a->InA >= XMSG_LANE2_FIRST_MESAD && off % XMSG_MESAD_STEP == 0u;
            int st;
            if ((a->InA & 0xFFFFu) == 0xFFFFu) {
                /* A -1, the current message (TCPP-D02's XFSMC list ends with XFSCM A -1 D 2): nd-lang
                 * probe MONZU on lane 2 - none current T 177765B (XENDM), before the port is looked at
                 * (A, C, E); with one, port 2 not the program's XEIPN (G), D 0 T 1 (H); A D X as loaded */
                st = mon_xmsg_current(k, task, &msg);
                if (st == 1) st = mon_xmsg_set_current(k, task, msg, (int16_t)a->InD);
            } else {
                st = on_grid ? mon_xmsg_set_current(k, task, (uint16_t)(off / XMSG_MESAD_STEP + 1u), (int16_t)a->InD)
                             : MON_XE_IBP;
            }
            if (st == 1 || st == MON_XE_IBP || st == MON_XE_BFC || st == MON_XE_IPN || st == MON_XE_NDM) {
                a->RegT = (uint16_t)st;
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            snprintf(text, sizeof text, "XFSCM of %06oB, port %d: %s", (unsigned)a->InA, (int)(int16_t)a->InD,
                     "another program's message, or the default port with none open: not measured");
            return stop(ctx, text);
        }
        /* V:200B.nd100_xfmst */
        if (fn == 9u && (a->InA & 0xFFFFu) == 0xFFFFu) {
            /* XFMST of -1, the current message: nd-lang probes MONXP E, H, O and MONXR D, F, H, J,
             * L on lane 2 - none gives XENDM with A as loaded; an own XFGET buffer is answered as
             * by its id below. */
            if (mon_xmsg_current(k, task, &msg) != 1) {
                a->RegT = (uint16_t)MON_XE_NDM;
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
        /* V:200B.nd100_xfrhd */
        } else if (fn == 4u && (a->InA & 0xFFFFu) == 0xFFFFu) {
            /* XFRHD of -1: the current message (Communication Guide ND-60.134.2 4.3.2.7, appendix B);
             * none gives XENDM, A D X as loaded, at P+1 (nd-lang probe MONXH B, H, M on lane 2) */
            if (mon_xmsg_current(k, task, &msg) != 1) {
                a->RegT = (uint16_t)MON_XE_NDM;
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
        } else if (fn == 4u || fn == 9u) {   /* XFRHD, XFMST: A the message id */
            const uint32_t off = (uint32_t)a->InA - XMSG_LANE2_FIRST_MESAD;
            if (a->InA < XMSG_LANE2_FIRST_MESAD || off % XMSG_MESAD_STEP != 0u) {
                snprintf(text, sizeof text, "%s of %06oB, not a message id: the answer is not measured",
                         xf_names[fn], (unsigned)a->InA);
                return stop(ctx, text);
            }
            msg = (uint16_t)(off / XMSG_MESAD_STEP + 1u);
        }
        /* V:200B.nd100_xfwri */ /* V:200B.nd100_xfrea */
        if (fn == 7u || fn == 6u) {   /* XFWRI, XFREA */
            uint8_t buf[MON_XMSG_MAX_MSG + 2u];
            const uint32_t n = a->InD;
            uint32_t done = 0;
            const int32_t disp = (int16_t)a->InX;
            int st;
            if (n > MON_XMSG_MAX_MSG) {
                snprintf(text, sizeof text, "%s of %u bytes, more than a message holds: not measured",
                         xf_names[fn], (unsigned)n);
                return stop(ctx, text);
            }
            if (fn == 7u) {
                mon_area_get(&a->UserArea, buf, n);
                st = mon_xmsg_user_write(k, task, options, buf, n, disp, &done);
            } else {
                /* whole words go back into the program: an odd count keeps the program's last byte */
                mon_area_get(&a->UserArea, buf, (n + 1u) & ~1u);
                st = mon_xmsg_user_read(k, task, buf, n, disp, &done);
                if (st == 1) mon_area_put(&a->UserArea, buf, (done + 1u) & ~1u);
            }
            if (st == 1) {
                a->RegT = 1u;
                a->RegD = (uint16_t)done;
            } else if (st == MON_XE_NDM && (fn == 7u || (fn == 6u && a->UserArea.ctx == NULL))) {
                /* MONXD K (XFWRI): XENDM, A and D as loaded; MONXW K and MONXX M (XFREA 100006B
                 * after XFREL of the received message) and MONXY S (XFREA 6 after XFREL of -1):
                 * XENDM, A D X as loaded. */
                a->RegT = (uint16_t)st;
            } else if ((st == MON_XE_ILM || st == MON_XE_IDP) && fn == 7u && a->UserArea.ctx != NULL) {
                /* From the ND-500 door: T < 0 is the function value and nothing is written back
                 * (G513C 10, 12). What the ND-100 registers hold after it is not measured. */
                a->RegT = (uint16_t)st;
            } else {
                snprintf(text, sizeof text, "%s gave XMSG error %d, whose answer is not measured", xf_names[fn], st);
                return stop(ctx, text);
            }
        } else if (fn == 4u) {   /* XFRHD */
            uint8_t b[6];
            const int st = mon_xmsg_read_header(k, task, msg, b);
            if (st != 1) {
                snprintf(text, sizeof text, "XFRHD of %06oB gave XMSG error %d, whose answer is not measured",
                         (unsigned)a->InA, st);
                return stop(ctx, text);
            }
            a->RegT = 1u;
            a->RegA = (uint16_t)((b[0] << 8) | b[1]);
            a->RegD = (uint16_t)((b[2] << 8) | b[3]);
            a->RegX = (uint16_t)((b[4] << 8) | b[5]);
        } else if (fn == 9u) {   /* XFMST */
            uint32_t length = 0, magic = 0;
            int type = 0;
            const int st = mon_xmsg_status(k, task, msg, &length, &type, &magic);
            if (st == MON_XE_BFC) {
                a->RegT = (uint16_t)st;   /* a released element: XEBFC, A D X as loaded (MONXZ T) */
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            if (st != 1) {
                snprintf(text, sizeof text, "XFMST of %06oB (not a message of this program): the answer is not measured",
                         (unsigned)a->InA);
                return stop(ctx, text);
            }
            /* own XFGET buffer: T 1, A 0, D 0 (MONXD E, I); received: T the type, A D the sender's
             * magic number (MONXZ O, Y) */
            a->RegT = type != 0 ? (uint16_t)type : 1u;
            a->RegA = (uint16_t)(magic >> 16);
            a->RegD = (uint16_t)(magic & 0xFFFFu);
            a->RegX = (uint16_t)length;
        /* V:200B.nd100_xfopn */
        } else if (fn == 10u) {  /* XFOPN */
            uint16_t port = 0;
            const int st = mon_xmsg_open(k, task, &port);
            if (st != 1) {
                snprintf(text, sizeof text, "XFOPN gave XMSG error %d, whose answer is not measured", st);
                return stop(ctx, text);
            }
            a->RegT = 1u;
            a->RegA = port;
        /* V:200B.nd100_xfget */
        } else if (fn == 2u) {   /* XFGET */
            /* XFGET with bit 15 (XFWTF, T 100002B; IDB-XREF): with message space free answered as
             * XFGET T 2 (nd-lang probe MXRB D, E, F on lane 2, docs/measurements/
             * xmsg-round3-lane2-2026-12-14.md there). With no space left it is not measured. */
            const int st = mon_xmsg_get(k, task, a->InA, &msg);
            if (options == MON_XF_OPT_WTF && st != 1) {
                snprintf(text, sizeof text, "XFGET with bit 15 (T 100002B) of %u bytes gave XMSG error %d: not measured",
                         (unsigned)a->InA, st);
                return stop(ctx, text);
            }
            if (st == 1) {
                a->RegT = 1u;
                a->RegA = (uint16_t)(XMSG_LANE2_FIRST_MESAD + XMSG_MESAD_STEP * (msg - 1u));
            } else if (st == MON_XE_ILM) {
                a->RegT = (uint16_t)st;   /* XEILM, A as loaded (MONXB J) */
            } else if (st == MON_XE_TMM) {
                a->RegT = (uint16_t)st;   /* XETMM past XFDMM's limit, A D X as loaded (MONZT F, I, K) */
            } else if (st == MON_XMSG_NOT_BUILT) {
                return stop(ctx, mon_xmsg_why(k));
            } else {
                snprintf(text, sizeof text, "XFGET of %u bytes gave XMSG error %d, whose answer is not measured",
                         (unsigned)a->InA, st);
                return stop(ctx, text);
            }
        } else {          /* XFREL */
            if (a->InA == 0u) {
                a->RegT = (uint16_t)MON_XE_IBP;   /* MONXB C, D, E */
            } else if (a->InA == 0177777u) {
                /* XFREL of -1, the current message (nd-lang probe MONXY on lane 2, with T 100003B and
                 * T 3): a received message or one of the program's own XFGET is released, T 1, A D X
                 * as loaded (H, O, R); with none current XENDM, A D X as loaded (I, P). */
                a->RegT = (uint16_t)mon_xmsg_release(k, task);
            } else {
                const uint32_t off = (uint32_t)a->InA - XMSG_LANE2_FIRST_MESAD;
                const int on_grid = a->InA >= XMSG_LANE2_FIRST_MESAD && off % XMSG_MESAD_STEP == 0u;
                const int st = on_grid ? mon_xmsg_release_msg(k, task, (uint16_t)(off / XMSG_MESAD_STEP + 1u)) : 0;
                if (st == MON_XE_BFC) {
                    a->RegT = (uint16_t)MON_XE_BFC;   /* a freed id: XEBFC, A as loaded (MONXO E) */
                    mon_set_success(ctx);
                    return MON_SUCCESS;
                }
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
    /* XFSND with XFSEC + XFROU + XFRRO and A 0: a letter to the local XROUT, the form NOTIS-DS-NO-D04
     * uses (T 023014B). nd-lang probe MONXE on lane 2: T 1, A 1, D as loaded; X was 0 in one run and
     * as loaded (the port) in the other, so it is left as loaded. XROUT has answered by the
     * program's next call (MONXE F: a no-wait XFRCV found the answer at once), so it runs here. */
    /* XFSND with XFROU alone and A 0 (T 002014B), CHAT:PROG's form: nd-lang probe MONXS on lane 2
     * (docs/measurements/xmsg-letter-xfrou-2026-12-05.md there): T 1, A 1, D X as loaded, no current
     * message after it; the letter is not secure, so one to a name nobody holds does not come back. */
    /* XFSND with XFROU + XFSEC and A 0 (T 003014B), the form TADADM and CONNECT-TO send their XROUT
     * letters with: nd-lang probe MONYG T on lane 2 (docs/measurements/xmsg-tadadm-functions-2026-12-06.md
     * there), an XSNAM letter: T 1, A 1, D X as loaded; XROUT's answer was then queued (U). */
    /* XFROU alone and XFROU + XFSEC take any A and D: XFROU ignores the magic number (COSMOS
     * Programmer Guide ND-60.164.3, XFROU). nd-lang probe MONZS on lane 2 (docs/measurements/
     * xfsnd-xfrou-magic-lane2-2026-12-14.md there): TELNET-CLIEN-D01's list sends its XSLET to "*TCP"
     * with T 003014B, A 4, D 4 and got T 1, A 1, D X as loaded, as with A 0. With XFHIP the letter
     * goes as if XFRRO were set (the guide, XFHIP), so A names a system and only A 0 is built here. */
    /* V:200B.nd100_xfsnd_xfrou */
    if (fn == 12u
        && ((options == (MON_XF_OPT_SEC | MON_XF_OPT_ROU | MON_XF_OPT_HIP) && a->InA == 0u)
            || options == MON_XF_OPT_ROU || options == (MON_XF_OPT_SEC | MON_XF_OPT_ROU))) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "the session has no background program, so no XMSG task (not measured)");
        const int st = mon_xmsg_send_xrout(k, task, options & MON_XF_OPT_SEC, (uint16_t)a->InX);
        if (st != 1) {
            snprintf(text, sizeof text, "XFSND to XROUT from port %u gave XMSG error %d, whose answer is not measured",
                     (unsigned)a->InX, st);
            return stop(ctx, text);
        }
        const char *why = "";
        if (mon_xrout_serve(k, &why) != 1) return stop(ctx, why);
        a->RegT = 1u;
        a->RegA = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFSND with XFROU + XFRRO and A a system number (nd-lang docs/measurements/
     * xmsg-remote-hdlc-2-2026-12-06.md sections 1 and 6, lane 2 system 100):
     *  - T 022014B, A 1605B (901), D 0 (probe MONYR): T 1, A 1, D X as loaded; the letter went
     *    straight to 901's XROUT (mon_xmsg_send_remote_xrout);
     *  - T 023014B, A 1605B, D 0 (XMSG-COMMAND, probe MONYR): T 1, A 1, D X as loaded, but the frame's
     *    role differed (C4h / 80h) for a reason not measured: the kernel stops by name;
     *  - T 023014B, A 144B (this system), D 0 (XMSG-COMMAND's DEFINE-SYSTEM-ROUTE): the local XROUT
     *    answered the XSDSY letter; the guest MON trace shows no GRET for it, so the registers were
     *    measured with probe MONLA (below): as with A 0. */
    /* V:200B.nd100_xfsnd_xfrro */
    if (fn == 12u
        && (options == (MON_XF_OPT_ROU | MON_XF_OPT_RRO) || options == (MON_XF_OPT_SEC | MON_XF_OPT_ROU | MON_XF_OPT_RRO))
        && a->InA != 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "the session has no background program, so no XMSG task (not measured)");
        /* T 023014B with A this system's number and D 0: nd-lang probe MONLA on lane 2 (system 100,
         * docs/measurements/xmsg-command-lane2-2026-12-09.md section 3) gave the same registers and
         * the same answer as with A 0: T 1, A 1, D X as loaded, the letter served by the local XROUT.
         * XMSG-COMMAND sends DEFINE-REMOTE-NAME 900,... this way. Without XFSEC it is not measured. */
        if (a->InA == mon_system()->xmsg_system_number && a->InD == 0u
            && options == (MON_XF_OPT_SEC | MON_XF_OPT_ROU | MON_XF_OPT_RRO)) {
            const int st = mon_xmsg_send_xrout(k, task, MON_XF_OPT_SEC, (uint16_t)a->InX);
            if (st != 1) {
                snprintf(text, sizeof text, "XFSND to XROUT from port %u gave XMSG error %d, whose answer is not measured",
                         (unsigned)a->InX, st);
                return stop(ctx, text);
            }
            const char *why = "";
            if (mon_xrout_serve(k, &why) != 1) return stop(ctx, why);
            a->RegT = 1u;
            a->RegA = 1u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (a->InA == mon_system()->xmsg_system_number) {
            snprintf(text, sizeof text,
                     "XFSND %06oB to the XROUT of this system named by number (A %06oB): the registers it returns are not "
                     "measured", /* BUGS.md M79 */
                     (unsigned)a->Function, (unsigned)a->InA);
            return stop(ctx, text);
        }
        if (a->InD != 0u) {
            snprintf(text, sizeof text, "XFSND with XFROU + XFRRO and D %06oB, not 0: not measured", (unsigned)a->InD);
            return stop(ctx, text);
        }
        const int st = mon_xmsg_send_remote_xrout(k, task, options & MON_XF_OPT_SEC, (uint16_t)a->InA, (uint16_t)a->InX);
        if (st == MON_XMSG_NOT_BUILT && mon_xmsg_why(k)[0] != '\0') return stop(ctx, mon_xmsg_why(k));
        if (st != 1) {
            snprintf(text, sizeof text, "XFSND with XFROU + XFRRO to system %u gave XMSG error %d, whose answer is not measured",
                     (unsigned)a->InA, st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        a->RegA = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFRCV with no option or with XFWAK, as nd-lang probes MONXA, MONXE, MONXF and MONXG
     * measured on lane 2 (docs/measurements/xmsg-receive-wake-2026-12-05.md there):
     *   - a message queued: received, with or without XFWAK: T its type (1 XMTNO, 2 XMROU), A the
     *     sender's hashed magic number, D its message id, X its length (MONXA K: T 1 A 021666B;
     *     MONXE F with T 040015B D 1777B X 1, NOTIS-DS-NO-D04's call: T 2 A 021666B D 161610B X 132B);
     *   - nothing queued: T 0, A D X as loaded, with or without XFWAK (MONXL C, I, J; MONXK G;
     *     MONXM G; MONXN C, D, F); XFWAK then sets the port's wake-up bit (guide appendix A,
     *     XMPFRCV). MONXE G, MONXF and MONXG gave A 0 because their cell P1 was out of reach and
     *     they loaded A 0 (port 0): MONXM is MONXE with P1 moved and gives A 7;
     *   - a message from another port of the same program is received like any other, with or
     *     without XFWAK (MONXK H, MONXL H; MONXG's case L had received on port 0).
     * A is the hashed magic number of the sender (mon_xmsg_hashed_magic): the XMSG kernel L03,
     * MFRCV 126217B-126221B, carved 2026-12-05: the system number shifted left 11, XOR the low
     * word. On lane 2 (system 100, 100 << 11 = 020000B in 16 bits) it was 020000B | port << 7 |
     * random part each time, the low word of the sender's XFP2M answer with 020000B added
     * (MONXA E/K, MONXE E/F). The random part comes from ZRAND, seeded from ATIM2 (BUGS.md M58).
     * XFWTF alone (T 100015B): with a message queued answered as with no option (nd-lang probe
     * MONXI E on lane 2); with nothing queued the program is "suspended until the next message
     * arrives" (Communication Guide ND-60.134.2 4.3.2.10; MONXI G did not come back in 40 s). The
     * wait is made on the program's thread, never the central one (sintranx plan-xmsg section 7):
     * the call asks for a wait of its own (mon_request_wait, as 104B does) on the XMSG event
     * counter, which moves whenever a message is queued on a port, and is made again from its
     * start after it. XFWTF with XFWAK is not measured and stops by name. */
    /* V:200B.nd100_xfrcv */
    if (fn == 13u && ((options & ~(uint32_t)MON_XF_OPT_WAK) == 0u || options == MON_XF_OPT_WTF)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFRCV: the session has no background program, so no XMSG task (not measured)");
        MonXmsgReceived r;
        const int st = mon_xmsg_receive(k, task, options, (uint16_t)a->InA, &r);
        if ((st == 0 || st == MON_XMSG_WAIT)
            && mon_xmsg_empty_port_wake(k, task, (uint16_t)a->InA, 13u, options) == MON_XMSG_NOT_BUILT) {
            /* the wake-up bit of an empty port: the pairs measured on lane 2 (nd-lang probes MONYM,
             * MONYP, docs/measurements/xmsg-background-wake-2026-12-06.md there) */
            snprintf(text, sizeof text, "XFRCV (T %06o) on port %u, whose wake-up bit an XMSG call with XFWAK set: "
                     "this pair was not measured", (unsigned)a->Function, (unsigned)a->InA);
            return stop(ctx, text);
        }
        if (st == MON_XMSG_WAIT) {
            if (!ctx->waits_made)
                return stop(ctx, "XFRCV with XFWTF: nothing is queued, and no run library makes the program's wait");
            MonSession *s = mon_session();
            s->xmsg_wait.stop = ctx->run_stop;
            s->xmsg_wait.events = &mon_system()->xmsg_events;
            const MonCallWait w = {mon_xmsg_wait, (void *)&s->xmsg_wait, mon_xmsg_events(k),
                                   "200B XFRCV XFWTF", -1};
            mon_request_wait(ctx, &w);
            return MON_SUCCESS;
        }
        if (st == 0) {
            /* An empty port: T 0, A D X as loaded, with no option or with XFWAK (nd-lang probes MONXL
             * C, I, J, MONXK G, MONXM G, MONXN C, D, F on lane 2, docs/measurements/
             * xmsg-second-port-2026-12-05.md there). */
            a->RegT = 0u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st < 0) {
            snprintf(text, sizeof text, "XFRCV on port %u gave XMSG error %d, whose answer is not measured",
                     (unsigned)a->InA, st);
            return stop(ctx, text);
        }
        a->RegT = (uint16_t)st;
        a->RegA = mon_xmsg_hashed_magic(r.sender_magic);
        a->RegD = (uint16_t)(XMSG_LANE2_FIRST_MESAD + XMSG_MESAD_STEP * (r.msg - 1u));
        /* a returned message (XMTRE): X the status, XEIMA for a closed port (nd-lang probe MONYA R) */
        a->RegX = st == MON_XM_TRE ? (uint16_t)r.status : (uint16_t)r.length;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFP2M (T 27B, A the port; COSMOS Programmer Guide ND-60.164.3 appendix A 4.5): T 1, A the
     * system number, D port << 7 | the random part (ZCRMG), X as loaded - nd-lang probes MONXA E
     * and MONXC I, J on lane 2 (system 100: A 144B). A 0: T 177752B (XEIPN), A as loaded (MONXA F,
     * MONXM C). The system number is the host's (MonSystem.xmsg_system_number); with none given
     * no magic number can be made and the call stops by name. A port the program does not hold is
     * not measured and stops by name. */
    /* V:200B.nd100_xfp2m */
    if (fn == 23u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (mon_system()->xmsg_system_number == 0u)
            return stop(ctx, "XFP2M: no XMSG system number is set");
        if (task == 0u)
            return stop(ctx, "XFP2M: the session has no background program, so no XMSG task (not measured)");
        const uint16_t port = (uint16_t)a->InA;
        if (port == 0u) {
            a->RegT = (uint16_t)MON_XE_IPN;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        uint32_t magic = 0;
        if (mon_xmsg_p2m(k, task, port, &magic) != 1) {
            snprintf(text, sizeof text, "XFP2M of port %06oB, which the program does not hold: the answer is not measured",
                     (unsigned)port);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        a->RegA = (uint16_t)(magic >> 16);
        a->RegD = (uint16_t)(magic & 0xFFFFu);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFM2P (T 26B, A D the magic number; Communication Guide ND-60.134.2): nd-lang probe G513K on
     * lane 2 through the ND-500 door 513B, system 100, as nd-lang's OCHATSV makes it after XFP2M:
     * a local open port T 1, A the port, D the system, X 177776B; a magic number of another system
     * (101) T 1, A its low word >> 7, D that system, X 177777B; magic 0 T 3, A 0, D 0, X 177777B;
     * the magic of a closed port T 177755B (XEIMA), nothing written by the door. X is not read
     * (G513K 5). On the ND-100 door, nd-lang probes MONMP and MONMQ on lane 2 (nd-lang
     * docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md): the magic of a port closed with
     * XFCLS back at P+1 with T 177755B and A, D and X as loaded (X 12345B stayed 12345B); a local
     * open port of the program (a background program on terminal 1) T 1, A the port, D 144B, X 000331B
     * both with X 0 and X 12345B loaded (ndmonlib BUGS M110). nd-lang probe MONMR (section 3 of that
     * file): a magic number with port field 0 - A 144B D 1 X 12345B, A 144B D 0, A 145B D 1, A 0 D 1 -
     * gave T 3, A 0, D the system (the high word), X 177777B.
     *
     * The carved kernel routine MFM2P (XMSG-KERNEL-L03 126774B; NDInsight SINTRAN/XMSG/DOC/
     * XMSG-MAGIC-NUMBER-LAYOUT-CARVED-2026-07-26.md) says why: port field 0 stores -1 in the X slot of
     * the caller's registers, A 0, D the system, status 3 (126777B-127006B); a remote system gives
     * X -1, T 1 (127035B); a local port whose block word 2 is 0 gives X -2 (127015B), otherwise X =
     * (word 2 - the word at 004020B) / 26B (127017B-127025B), the RT index of the owner's RT
     * description: (BAK01 023337B - DUMMY 012071B, L07 SYMBOL-2-LIST) / 26B = 331B, what lane 2 gave.
     * T is 2 when bit 6 of the port block's word 1 is set (127027B), 1 otherwise; ndmonlib has no
     * such bit, and every measured local port gave 1. Not measured, so stopped by name: another
     * system with system number 0 but a port field; a local port opened by an ND-100 program that is
     * not a background program (an RT program) or whose BAKnn address is not known. */
    /* V:200B.nd100_xfm2p */
    if (fn == 22u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        if (mon_system()->xmsg_system_number == 0u)
            return stop(ctx, "XFM2P: no XMSG system number is set");
        const uint32_t magic = ((a->InA & 0xFFFFu) << 16) | (a->InD & 0xFFFFu);
        if ((magic & 0xFF80u) == 0u) {                   /* MONMR C-F, G513K 7 (magic 0); MFM2P 126777B */
            a->RegT = 3u;
            a->RegA = 0u;
            a->RegD = (uint16_t)(magic >> 16);
            a->RegX = 0177777u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if ((magic >> 16) == 0u) {
            snprintf(text, sizeof text, "XFM2P of %06o%06oB (system 0, a port field): the answer is not measured",
                     (unsigned)(magic >> 16), (unsigned)(magic & 0xFFFFu));
            return stop(ctx, text);
        }
        uint16_t port = 0, system = 0;
        const int st = mon_xmsg_m2p(k, magic, &port, &system);
        if (st == MON_XE_IMA) {                          /* G513K 9; ND-100 MONMQ: A D X as loaded */
            a->RegT = (uint16_t)MON_XE_IMA;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st != 1 && st != 2) {
            snprintf(text, sizeof text, "XFM2P gave XMSG error %d, whose answer is not measured", st);
            return stop(ctx, text);
        }
        uint16_t x = 0177777u;                           /* G513K 6: another system, MFM2P 127035B */
        if (st == 2 && mon_xmsg_port_nd500(k, port)) {
            x = 0177776u;                                /* G513K 3, 4, 5: a port of an ND-500 program */
        } else if (st == 2) {
            /* MONMP, MONMQ, MONMR G: the RT index of the owner's RT description (MFM2P 127017B) */
            const MonXmsgTask owner = mon_xmsg_port_owner(k, port);
            const MonRtDescription *rt = NULL;
            const MonSystem *sys = mon_system();
            for (size_t i = 0; owner >= 1u && owner <= MON_BACKGROUND_MAX && i < sys->background_rt_count; i++)
                if (sys->background_rt[i].background_no == owner) rt = &sys->background_rt[i];
            if (rt == NULL || rt->address < XMSG_RT_INDEX_0 || (rt->address - XMSG_RT_INDEX_0) % MON_RT_WORDS != 0u) {
                snprintf(text, sizeof text,
                         "XFM2P of local port %u: its owner is not a background program with a known BAKnn "
                         "address, X not measured", (unsigned)port);
                return stop(ctx, text);
            }
            x = (uint16_t)((rt->address - XMSG_RT_INDEX_0) / MON_RT_WORDS);
        }
        /* G513K 3, 4, 5 (local), 6 (another system). T 2 for a port of a privileged task: lane 2 XROUT's
         * XFM2P of a port whose program gave XFPRV, MFM2P 127027B (bit 6 of the port block's word 1). */
        a->RegT = (st == 2 && mon_xmsg_port_privileged(k, port)) ? 2u : 1u;
        a->RegA = port;
        a->RegD = system;
        a->RegX = x;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFSND with no option (T 14B, A D the magic number, X the port sent from; Communication
     * Guide ND-60.134.2 4.3.2.8): the current message to that port. nd-lang probes MONXA J,
     * MONXK and MONXL on lane 2: T 1, A 1, D X as loaded, the message queued on the port of a
     * local magic number. A magic number of another system (the network is not built), a stale or
     * closed one, -1 (reply) and no current message are not measured and stop by name. */
    /* XFSND with XFSEC alone (T 001014B), as XMP-100-1-B02 XMPSEND sends RXECHO's answer: nd-lang
     * probe MONYA on lane 2 (docs/measurements/xmsg-secure-send-2026-12-05.md there). To a held
     * port: T 1, A 1, D X as loaded, received there as XMTNO (G, H). To the magic number of a port
     * that has been closed: T 1, A 0, D X as loaded, and the message comes back to the sending
     * port as XMTRE (XFRCV T 4, A the destination's hashed magic, X 177755B XEIMA; XFMST T 4,
     * A D the destination's magic, X the length) (Q, R, S). */
    /* XFSND with XFSEC + XFHIP + XFWTF (T 121014B), TADADM's form at a disconnect: nd-lang probe
     * MONYG L on lane 2, to an open port of the program: T 1, A 1, D X as loaded, at once (no wait);
     * received there as XMTHI, type 3 (M, N). The kernel is given XFSEC + XFHIP; XFWTF on a send
     * that was delivered has nothing to wait for. To a closed port it is not measured. */
    /* V:200B.nd100_xfsnd */
    /* To a port of another system (nd-lang probe MONYQ on lane 2,
     * docs/measurements/xmsg-remote-hdlc-2026-12-06.md there): XFSND 14B, 1014B, 20014B and 21014B
     * each answered T 1, A 1, D X as loaded - also to a closed port over there, whose refusal came
     * back later as XMTRE. The kernel hands the message to the network (BUGS.md M79). */
    /* Also to another system (nd-lang probes MONYR and MONYS, xmsg-remote-hdlc-2-2026-12-06.md
     * section 6, the guest MON trace): XFSND 000414B (XFTCM), 010014B (XFBNC), 100014B (XFWTF) and
     * 040014B (XFWAK) answered T 1, A 1, D X as loaded; 004014B (XFFWD alone) T 177773B (XENIM),
     * A D X as loaded, nothing sent. To a port of this system those options are not measured. */
    const int remote_only = options == MON_XF_OPT_TCM || options == MON_XF_OPT_BNC || options == MON_XF_OPT_WTF
                            || options == MON_XF_OPT_WAK || options == MON_XF_OPT_FWD;
    if (fn == 12u && (options == 0u || options == MON_XF_OPT_SEC
                      || options == (MON_XF_OPT_SEC | MON_XF_OPT_HIP | MON_XF_OPT_WTF)
                      || options == MON_XF_OPT_HIP || options == (MON_XF_OPT_SEC | MON_XF_OPT_HIP) || remote_only)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFSND: the session has no background program, so no XMSG task (not measured)");
        uint32_t magic = ((uint32_t)(a->InA & 0xFFFFu) << 16) | (a->InD & 0xFFFFu);
        /* -1: the current message's own last sender (nd-lang probe MONZA on lane 2: COS-CONN-TO-E02's
         * ESCAPE handler sets a message it received current with XFSCM and sends it so); A D stay as
         * loaded, -1 (MONZA P) */
        if (magic == 0xFFFFFFFFu) {
            const int r = mon_xmsg_reply_magic(k, task, &magic);
            if (r == MON_XMSG_NOT_BUILT) {
                snprintf(text, sizeof text, "%s: not measured", mon_xmsg_why(k));
                return stop(ctx, text);
            }
            if (r != 1) {
                snprintf(text, sizeof text, "XFSND to magic number -1 gave %d: not measured", r);
                return stop(ctx, text);
            }
        }
        const int remote = (magic >> 16) != mon_system()->xmsg_system_number;
        /* XFSEC + XFHIP (T 021014B), COS-CONN-TO-E02's form in its ESCAPE handler: nd-lang probe MONYT
         * on lane 2 answered it as 121014B above (T 1, A 1, D X as loaded; XMTHI, type 3). XFHIP
         * alone (T 020014B) to this system the same: nd-lang probe MXRM H, I on lane 2
         * (docs/measurements/xmsg-round5-lane2-2026-12-14.md section 2): T 1, A 1, D X as loaded,
         * queued as type 3 (XFGST's D). */
        if (!remote && remote_only) {
            snprintf(text, sizeof text, "XFSND %06oB to a port of this system: not measured", (unsigned)a->Function);
            return stop(ctx, text);
        }
        if (remote && (options & MON_XF_OPT_WTF) && options != MON_XF_OPT_WTF)
            return stop(ctx, "XFSND with XFWTF and other options to a port of another system: not measured");
        /* XFWTF alone goes to the kernel as it is (role 00h); with XFSEC + XFHIP to this system it
         * has nothing to wait for (above) */
        const uint32_t kopt = (options == MON_XF_OPT_WTF) ? options : (options & ~(uint32_t)MON_XF_OPT_WTF);
        const int st = mon_xmsg_send(k, task, kopt, magic, (uint16_t)a->InX);
        if (st == MON_XE_NIM) {
            a->RegT = (uint16_t)(int16_t)MON_XE_NIM;   /* 177773B, A D X as loaded (MONYR) */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st == 2) {
            a->RegT = 1u;
            a->RegA = 0u;   /* MONYA Q */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st == MON_XE_IPN) {
            /* From a port that is not the program's: T 177752B (XEIPN), A D X as loaded - nd-lang
             * probe MONYN I on lane 2 (an RT program's second start, the port its first start opened). */
            a->RegT = (uint16_t)(int16_t)MON_XE_IPN;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st == MON_XMSG_NOT_BUILT && mon_xmsg_why(k)[0] != '\0') return stop(ctx, mon_xmsg_why(k));
        if (st != 1) {
            snprintf(text, sizeof text, "XFSND to %06o %06o from port %u gave XMSG error %d, whose answer is not measured",
                     (unsigned)(magic >> 16), (unsigned)(magic & 0xFFFFu), (unsigned)a->InX, st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        a->RegA = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFCLS (Communication Guide ND-60.134.2 4.3.1.2: A the port, -1 every port that is not
     * permanent, -2 every port). nd-lang probe MONXJ on lane 2: T 1, A D X as loaded (D and X
     * are not read; NOTIS-DS-NO-D04's call 29 loads D 072114B X 063170B), for a port whose
     * letter's answer was received and released (G), with the answer still queued (M), with the
     * received answer kept (T), and for -1 and -2 with ports open and with none (X, [, ]); a
     * port the program has closed: T 177752B (XEIPN), A D X as loaded (H, Y, \). Every case at
     * P+1. XFOPN takes no XFPRM here, so no port is permanent and -1 closes what -2 does. */
    /* V:200B.nd100_xfcls */
    if (fn == 11u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFCLS: the session has no background program, so no XMSG task (not measured)");
        const uint16_t port = (uint16_t)a->InA;
        int st;
        if (port == 0177777u || port == 0177776u) {
            st = mon_xmsg_close(k, task, -1);
        } else if (port == 0u) {
            /* Port 0, the default port: the task's port opened last that is still open, T 1, A D X
             * as loaded; with none open T 177743B (XENDP), A D X as loaded; P+1 (nd-lang probes MXRC,
             * MXRD, MXRE on lane 2, docs/measurements/xmsg-round4-lane2-2026-12-14.md: with 7, 10B,
             * 11B opened and 10B closed, port 0 closed 11B and then 7; with 7 and 11B opened and 11B
             * closed, port 0 closed 7). */
            st = mon_xmsg_close(k, task, 0);
        } else if (port > MON_XMSG_PORTS) {
            snprintf(text, sizeof text, "XFCLS of port %06oB: the answer is not measured", (unsigned)port);
            return stop(ctx, text);
        } else {
            const MonXmsgTask owner = mon_xmsg_port_owner(k, port);
            if (owner != 0u && owner != task) {
                snprintf(text, sizeof text, "XFCLS of port %u, held by another program: the answer is not measured",
                         (unsigned)port);
                return stop(ctx, text);
            }
            st = mon_xmsg_close(k, task, port);
        }
        if (st != 1 && st != MON_XE_IPN && st != MON_XE_NDP) {
            snprintf(text, sizeof text, "XFCLS of port %06oB gave XMSG error %d, whose answer is not measured",
                     (unsigned)port, st);
            return stop(ctx, text);
        }
        a->RegT = (uint16_t)st;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFPRV (Communication Guide ND-60.134.2 4.5.1: A the XMSG password, 0 to stop being
     * privileged). nd-lang probe MONYG C, D, E on lane 2, a background program of user SYSTEM:
     * A -1 (TADADM's form), the password 010214B and 0 each gave T 1, A D X as loaded. An RT
     * program (TADADM is one), RT-loaded and started with RT from SYSTEM: A -1 and 0 the same
     * (nd-lang probes MONYH, MONYI, MONYJ C, D). What privilege then allows is not used by any
     * function built here, so nothing is kept. A background program of another user: nd-lang
     * probe MXRK on lane 2 as UTILITY, LANE2 and RONNY (docs/measurements/xmsg-round5-lane2-2026-12-14.md
     * section 3): A -1 and A 010214B gave T 177750B (XEPVR, -24, "Privilege request refused",
     * XMSG-PL-VALUES-L.INCL line 144), A D X as loaded, and XFSIN after it still XEPRV; A 0 gave T 1. */
    /* V:200B.nd100_xfprv */
    if (fn == 30u && options == 0u) {
        const MonSession *s = mon_session();
        if (s->rt_program == NULL && strcmp(s->user, "SYSTEM") != 0) {
            a->RegT = (a->InA & 0xFFFFu) != 0u ? (uint16_t)(int16_t)MON_XE_PVR : 1u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        /* The task is privileged from here on: XROUT's XFM2P of its port then answered T 2 (nd-lang
         * probes MONZL, MONZM; mon_xmsg_set_privileged). A 0 takes it back (guide, not measured). */
        const MonXmsgTask task = mon_xmsg_session_task(s);
        if (task == 0u) return stop(ctx, "XFPRV: the session has no XMSG task");
        const int st = mon_xmsg_set_privileged(mon_xmsg_system(), task, (a->InA & 0xFFFFu) != 0u);
        if (st != 1) {
            snprintf(text, sizeof text, "XFPRV: the task's record could not be kept (%d)", st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFWHD (Communication Guide ND-60.134.2 4.3.2.5: A D X the first six bytes of the current
     * message). nd-lang probe MONYG I, Y on lane 2: T 1, A D X as loaded; the message's length
     * then 6 (J) and XFRHD gives the bytes (K). No current message is not measured. */
    /* V:200B.nd100_xfwhd */
    if (fn == 5u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFWHD: the session has no background program, so no XMSG task (not measured)");
        const uint8_t b[6] = {(uint8_t)(a->InA >> 8), (uint8_t)a->InA, (uint8_t)(a->InD >> 8),
                              (uint8_t)a->InD, (uint8_t)(a->InX >> 8), (uint8_t)a->InX};
        const int st = mon_xmsg_write_header(k, task, b);
        if (st != 1) {
            snprintf(text, sizeof text, "XFWHD gave XMSG error %d (no current message, or a buffer under 6 bytes): not measured", st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFGST (Communication Guide ND-60.134.2 4.3.1.4): which of the program's ports has a message.
     * nd-lang probes MXRJ, MXRL, MXRM on lane 2 (user SYSTEM, background;
     * docs/measurements/xmsg-round5-lane2-2026-12-14.md section 2): the ports are looked at in the
     * order opened last first, from the one after the port in A (A 0: the default port, the one
     * opened last) round to that port itself (mon_xmsg_general_status). Found: T 1, A the port, D the
     * first message's type (1, 3 for XFHIP), X that port's queue length; the same with XFWTF and with
     * XFWAK. None: T 0, X 0, A D as loaded. A port not open: T 177752B (XEIPN), A D X as loaded.
     * XFWAK with none waiting (nd-lang probes MXGW, MXGX, docs/measurements/monb11-2026-12-14.md
     * section 1; the form of ID-TSSERVER-B03 and SSY-SERVER-A05): T 0, X 0, A D as loaded, and the
     * next message to any of the program's ports sets its restart flag, one wake-up for all ports.
     * XFWAK from an RT program with one port open: the same, and a letter by name to it restarts the
     * program from its 135B (nd-lang probes XWRT, XWSN). Not measured, stopped by name: XFWTF with none
     * waiting, XFWAK from an RT program with more ports open, A 0 with no
     * port open, a returned message (XMTRE) first, other option bits. */
    /* V:200B.nd100_xfgst */
    if (fn == 15u && (options == 0u || options == MON_XF_OPT_WTF || options == MON_XF_OPT_WAK)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFGST: the session has no background program, so no XMSG task (not measured)");
        uint16_t port = 0;
        uint32_t qlen = 0;
        const int st = mon_xmsg_general_status(k, task, (uint16_t)a->InA, &port, &qlen);
        if (st == MON_XE_IPN) {
            a->RegT = (uint16_t)(int16_t)st;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st < 0 || st == MON_XM_TRE) {
            snprintf(text, sizeof text, "XFGST (T %06o, A %06o) gave %d (no port open, or a returned message): not "
                     "measured", (unsigned)a->Function, (unsigned)a->InA, st);
            return stop(ctx, text);
        }
        /* None waiting: XFWAK arms every port of a background program, no option clears that
         * (nd-lang probes MXGW, MXGX; mon_xmsg_general_wake). XFWTF, an RT program, or an arming
         * by another call: stopped by name. */
        if (st == 0 && mon_xmsg_general_wake(k, task, options) == MON_XMSG_NOT_BUILT) {
            snprintf(text, sizeof text, "XFGST (T %06o, A %06o), none waiting: XFWTF, XFWAK of an RT program with more ports, "
                     "or a port armed by XFRCV, XFRRH or XFPST: not measured",
                     (unsigned)a->Function, (unsigned)a->InA);
            return stop(ctx, text);
        }
        if (st == 0) {
            a->RegT = 0u;
            a->RegX = 0u;
        } else {
            a->RegT = 1u;
            a->RegA = port;
            a->RegD = (uint16_t)st;
            a->RegX = (uint16_t)qlen;
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFPST (Communication Guide ND-60.134.2 4.3.1.3): the first message on the port, left there.
     * nd-lang probe MONYG on lane 2: an empty port T 0, A D as loaded, X 0 (F); one message, sent
     * XFSEC + XFHIP: T 3 (XMTHI), A the sender's hashed magic number as XFRCV gives it, D its id,
     * X 1, the queue length (M). With XFWAK (CONNECT-TO's form; nd-lang probes MONYH E, J, N and
     * MONYI, an RT program): the same answers, empty and with one queued. On an empty port XFWAK
     * sets the wake-up bit (MONYL X to \ and MONYM X to \, a background program: the next 104B came
     * back at once); in MONYI the XFRRH with no option after it cleared it again (as MONYM Q).
     * XFPST with XFWTF is not measured. */
    /* V:200B.nd100_xfpst */
    if (fn == 14u && (options == 0u || options == MON_XF_OPT_WAK)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFPST: the session has no background program, so no XMSG task (not measured)");
        MonXmsgReceived r;
        uint32_t qlen = 0;
        const int st = mon_xmsg_port_status(k, task, (uint16_t)a->InA, &r, &qlen);
        if (st == 0 && mon_xmsg_empty_port_wake(k, task, (uint16_t)a->InA, 14u, options) == MON_XMSG_NOT_BUILT) {
            snprintf(text, sizeof text, "XFPST (T %06o) on port %u, whose wake-up bit an XMSG call with XFWAK set: "
                     "this pair was not measured", (unsigned)a->Function, (unsigned)a->InA);
            return stop(ctx, text);
        }
        if (st < 0 || st == MON_XM_TRE) {
            snprintf(text, sizeof text, "XFPST on port %u gave %d (an XMSG error or a returned message): not measured",
                     (unsigned)a->InA, st);
            return stop(ctx, text);
        }
        a->RegT = (uint16_t)st;
        a->RegX = (uint16_t)qlen;
        if (st > 0) {
            a->RegA = mon_xmsg_hashed_magic(r.sender_magic);
            a->RegD = (uint16_t)(XMSG_LANE2_FIRST_MESAD + XMSG_MESAD_STEP * (r.msg - 1u));
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFRRH (Communication Guide ND-60.134.2 4.3.2.11): XFRCV that gives bytes 0 and 1 of the
     * message in X instead of its length. nd-lang probe MONYG on lane 2: an empty port T 0, A D X
     * as loaded (G); a message T its type, A the sender's hashed magic number, D its id, X bytes 0
     * and 1 (N: T 3 for one sent XFHIP; [: T 1 with XFWTF, T 100040B); it is then current and read
     * from 0 (O). XFWTF on an empty port waits as XFRCV with XFWTF does ("The message types and
     * wait options are as for the receive function", 4.3.1.3). With XFWAK (nd-lang probes MONYH
     * F, K and MONYJ, an RT program): the same answers, and on an empty port the wake-up bit is
     * set - a message sent to the port later made SINTRAN start the program again after its
     * MON 0, and LIST-RT-DESCRIPTION showed REPEAT (that start is not built: BUGS.md M77). A
     * returned message (XMTRE) is not measured. */
    /* V:200B.nd100_xfrrh */
    if (fn == 32u && (options == 0u || options == MON_XF_OPT_WTF || options == MON_XF_OPT_WAK)) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFRRH: the session has no background program, so no XMSG task (not measured)");
        MonXmsgReceived r;
        const int st = mon_xmsg_receive(k, task, options, (uint16_t)a->InA, &r);
        if ((st == 0 || st == MON_XMSG_WAIT)
            && mon_xmsg_empty_port_wake(k, task, (uint16_t)a->InA, 32u, options) == MON_XMSG_NOT_BUILT) {
            /* the wake-up bit of an empty port: the pairs measured on lane 2 (nd-lang probes MONYM,
             * MONYP, docs/measurements/xmsg-background-wake-2026-12-06.md there) */
            snprintf(text, sizeof text, "XFRRH (T %06o) on port %u, whose wake-up bit an XMSG call with XFWAK set: "
                     "this pair was not measured", (unsigned)a->Function, (unsigned)a->InA);
            return stop(ctx, text);
        }
        if (st == MON_XMSG_WAIT) {
            if (!ctx->waits_made)
                return stop(ctx, "XFRRH with XFWTF: nothing is queued, and no run library makes the program's wait");
            MonSession *s = mon_session();
            s->xmsg_wait.stop = ctx->run_stop;
            s->xmsg_wait.events = &mon_system()->xmsg_events;
            const MonCallWait w = {mon_xmsg_wait, (void *)&s->xmsg_wait, mon_xmsg_events(k),
                                   "200B XFRRH XFWTF", -1};
            mon_request_wait(ctx, &w);
            return MON_SUCCESS;
        }
        if (st == 0) {
            a->RegT = 0u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (st < 0 || st == MON_XM_TRE || r.length < 2u) {
            snprintf(text, sizeof text, "XFRRH on port %u gave %d, length %u (an XMSG error, a returned message "
                     "or one under 2 bytes): not measured", (unsigned)a->InA, st, (unsigned)r.length);
            return stop(ctx, text);
        }
        a->RegT = (uint16_t)st;
        a->RegA = mon_xmsg_hashed_magic(r.sender_magic);
        a->RegD = (uint16_t)(XMSG_LANE2_FIRST_MESAD + XMSG_MESAD_STEP * (r.msg - 1u));
        a->RegX = r.data0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFALM (COSMOS Programmer Guide ND-60.164.3 3.2.4: A the size in bytes, X how many). nd-lang
     * probe MONYG Q on lane 2: 2 of 10B, T 1, A D X as loaded; the two were then not free (R: an
     * XFGET 20B got the next element) and an XFGET 10B took the second first (X). XFEXC, and the
     * cases whose error is not given (another size, too little space), stop by name. */
    /* V:200B.nd100_xfalm */
    if (fn == 38u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u)
            return stop(ctx, "XFALM: the session has no background program, so no XMSG task (not measured)");
        const int st = mon_xmsg_allocate(k, task, a->InA, a->InX);
        if (st != 1) {
            snprintf(text, sizeof text, "XFALM of %u messages of %u bytes gave %d: not measured",
                     (unsigned)a->InX, (unsigned)a->InA, st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFSIN, "service initialisation function (privileged)" (XMSG-VALUES-L.SYMB). XMSG-COMMAND L03
     * calls it at LIST-SYSTEMS with A 0, D 47B, X 0 (owner's sintranx dump, 2026-12-13, P 072366B).
     * nd-lang probes MONZW and MONZY on lane 2 (user SYSTEM, background;
     * docs/measurements/xfsin-lane2-2026-12-13.md there): without XFPRV (or after XFPRV A 0) back at
     * P+1 with T 177751B (XEPRV) and A D X as loaded; after XFPRV A -1, T 1 and A 120200B, the same
     * on a second call. XMSG-COMMAND keeps that A and uses it as an address for its next calls,
     * which by the XMSG-VALUES text are XFABR reads of XMSG's own area; that area in SINTRAN's
     * layout is not built here, so the privileged call stops by name (BUGS.md M131). */
    /* V:200B.nd100_xfsin */
    if (fn == 16u && options == 0u) {
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u) return stop(ctx, "XFSIN: the session has no XMSG task (not measured)");
        if (!mon_xmsg_task_privileged(mon_xmsg_system(), task)) {
            /* only A 0, D 47B, X 0 was measured (XMSG-COMMAND itself calls with X 3 after XFPRV) */
            if (a->InA != 0u || a->InD != 047u || a->InX != 0u) {
                snprintf(text, sizeof text,
                         "XFSIN without XFPRV with A %06oB, D %06oB, X %06oB: only A 0, D 47B, X 0 was measured",
                         (unsigned)a->InA, (unsigned)a->InD, (unsigned)a->InX);
                return stop(ctx, text);
            }
            a->RegT = (uint16_t)MON_XE_PRV;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        /* After XFPRV A -1: T 1, A 120200B (XMSG's basefield), D and X as loaded; the same on a
         * second call (MONZY), and with A 0, D 47B, X 14B as XMSG-COMMAND M calls it at
         * LIST-SYSTEMS (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md, call 1). BUGS.md M131. */
        /* V:200B.nd100_xfsin_privileged */
        a->RegT = 1u;
        a->RegA = mon_xmsg_tables_base();
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFDMM, define maximum memory (COSMOS Programmer Guide ND-60.164.3 4.3: A the bytes the task may
     * own as message space; privileged). nd-lang probes MPAH and MPAI on lane 2 (user SYSTEM,
     * background; docs/measurements/round22-lane2-2026-12-13.md section 5) and MONZV
     * (docs/measurements/xfdmm-lane2-2026-12-14.md): without XFPRV back at P+1 with T 177751B (XEPRV)
     * and A D X as loaded, for A 100000B, 1000B, 0, 177777B and 4000B; after XFPRV, T 1 and A D X as
     * loaded for the same and 100B. The value is kept in the task's record (mon_xmsg_set_max_memory)
     * and XFGET keeps to it (mon_xmsg_get). XMSG L03's worker is MFDMM 124421B (D100 dump of segments 33/34): on
     * one path it stores the pair 0, A at task block words 36B-37B (XTMMH, XTMML, at 124452B-124455B);
     * the other path, taken on bit 14 of the word at B+67B, shifts and compares first and is not
     * decoded. What is open: BUGS.md M138. */
    /* V:200B.nd100_xfdmm */
    if (fn == 37u && options == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u) return stop(ctx, "XFDMM: the session has no XMSG task (not measured)");
        if (!mon_xmsg_task_privileged(k, task)) {
            a->RegT = (uint16_t)MON_XE_PRV;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        const int st = mon_xmsg_set_max_memory(k, task, (uint16_t)a->InA);
        if (st != 1) {
            snprintf(text, sizeof text, "XFDMM: the task's record could not be kept (%d)", st);
            return stop(ctx, text);
        }
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFABR, "absolute read" of XMSG's own area (privileged). XMSG-COMMAND M at LIST-SYSTEMS and
     * LIST-PORTS on lane 2 (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md, calls 2-12): A the
     * program's buffer, D the byte count (2 and 1000B), X the word address, T bits 14-8 a bank
     * (0, or 7 = XBTBK for the system table); back at P+1 with T 1 and A D X as loaded. The words
     * come from the kernel's SINTRAN-layout tables (mon_xmsg_tables_read, libxmsg
     * src/libxmsg/kernel/xmsg_tables.h): a word in none of them is 0 (owner decision 2026-12-13,
     * never read by XMSG-COMMAND); a read none of whose words is in a table stops by name. What
     * XMSG-COMMAND checks after XFSIN (its call 2, X8END at 120201B, then an XFGET) gets the
     * words lane 2 gave, from the same tables. */
    /* V:200B.nd100_xfabr */
    if (fn == 18u && (options & 0100000u) == 0u) {
        MonXmsg *k = mon_xmsg_system();
        const MonXmsgTask task = mon_xmsg_session_task(mon_session());
        if (task == 0u) return stop(ctx, "XFABR: the session has no XMSG task (not measured)");
        if (!mon_xmsg_task_privileged(k, task))
            return stop(ctx, "XFABR without XFPRV: not measured");
        const uint16_t bank = (uint16_t)((a->Function >> 8) & 0177u);
        const uint32_t bytes = a->InD;
        if (bytes == 0u || (bytes & 1u) != 0u || bytes > 01000u) {
            snprintf(text, sizeof text, "XFABR of %06oB bytes: only even counts up to 1000B were measured",
                     (unsigned)bytes);
            return stop(ctx, text);
        }
        uint16_t words[256];
        const char *why = "XFABR";
        if (!mon_xmsg_tables_read(k, bank, (uint16_t)a->InX, (uint16_t)(bytes / 2u), words, &why)) {
            snprintf(text, sizeof text, "%s (bank %o, X %06oB, %u bytes)", why, (unsigned)bank,
                     (unsigned)a->InX, (unsigned)bytes);
            return stop(ctx, text);
        }
        uint8_t buf[01000];
        for (uint32_t i = 0; i < bytes / 2u; i++) {
            buf[2u * i] = (uint8_t)(words[i] >> 8);
            buf[2u * i + 1u] = (uint8_t)(words[i] & 0xFFu);
        }
        mon_area_put(&a->UserArea, buf, bytes);
        a->RegT = 1u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* XFSMC, start multi-call (COSMOS Programmer Guide ND-60.164.3 4.2): A the address of NCALLS
     * entries of 4 words (T, A, D, X), X NCALLS. The XMSG kernel (L03 MFSMC 124033B, read in the
     * D100 dump of segments 33/34, NDInsight SINTRAN/XMSG/DOC/captures/XMSG-CRASH-2026-08-22)
     * copies the entries into the task's own area (XCOPY), ends them with -1, and its call loop
     * (XKNEX 122215B) takes them one by one as if each were its own XMSG call. nd-lang probes MONZX
     * and MONZZ on lane 2 (docs/measurements/xfsmc-lane2-2026-12-14.md there): the registers come
     * back as the last call that ran gave them, and the list stops at the first call whose T is 0
     * or negative (an empty XFRCV: T 0, A D X as loaded; XFREL 0: T 177772B); NCALLS 0 or 177777B
     * runs the last list again, A not read. A call that waits, a list in a list, more calls than
     * measured and an option bit stop by name. More than 10B calls
     * (MONZZ): T 177726B (XETMU), A D X as loaded. */
    /* V:200B.nd100_xfsmc */
    if (fn == 36u && options == 0u) {
        MonSession *s = mon_session();
        const MonXmsgTask task = mon_xmsg_session_task(s);
        if (task == 0u) return stop(ctx, "XFSMC: the session has no XMSG task (not measured)");
        if (a->UserArea.c == NULL) return stop(ctx, "XFSMC from an ND-500 program (not measured)");
        const uint16_t ncalls = (uint16_t)a->InX;
        if (ncalls == 0u || ncalls == 0177777u) {
            if (s->xmsg_multicall.task != task || s->xmsg_multicall.n == 0u) {
                snprintf(text, sizeof text, "XFSMC with X %06oB and no earlier list of this task (not measured)",
                         (unsigned)ncalls);
                return stop(ctx, text);
            }
        } else if (ncalls > XMSG_MULTICALL_MAX) {
            /* MONZZ D to I (X 12B to 177B): T 177726B, A D X as loaded; MFSMC tests this before it
             * copies, so the last list is kept (124056B-124061B, 124104B) */
            a->RegT = XMSG_XE_TMU;
            mon_set_success(ctx);
            return MON_SUCCESS;
        } else {
            uint8_t buf[XMSG_MULTICALL_MAX * 8u];
            mon_area_get(&a->UserArea, buf, 8u * ncalls);
            for (uint32_t i = 0; i < 4u * ncalls; i++)
                s->xmsg_multicall.words[i] = (uint16_t)((buf[2u * i] << 8) | buf[2u * i + 1u]);
            s->xmsg_multicall.n = ncalls;
            s->xmsg_multicall.task = task;
        }
        for (uint32_t i = 0; i < s->xmsg_multicall.n; i++) {
            const uint16_t *e = &s->xmsg_multicall.words[4u * i];
            if ((e[0] & 0377u) == 36u) {
                snprintf(text, sizeof text, "XFSMC: call %u of the list is an XFSMC itself (T %06oB; not measured)",
                         (unsigned)(i + 1u), (unsigned)e[0]);
                return stop(ctx, text);
            }
            MonArgs_200B sub;
            memset(&sub, 0, sizeof sub);
            sub.Function = e[0];
            sub.InA = e[1];
            sub.InD = e[2];
            sub.InX = e[3];
            sub.UserArea = a->UserArea;
            sub.UserArea.addr = e[1];
            mon_log(MON_LOG_DEBUG, "200B XFSMC call %u of %u: T %06o A %06o D %06o X %06o", (unsigned)(i + 1u),
                    (unsigned)s->xmsg_multicall.n, (unsigned)e[0], (unsigned)e[1], (unsigned)e[2], (unsigned)e[3]);
            const MonResult r = mon_work_200B_XMSGFunction(ctx, &sub);
            if (r != MON_SUCCESS || ctx->halt_requested) return r;
            if (ctx->wait_requested) {
                snprintf(text, sizeof text, "XFSMC: call %u of the list (T %06oB) waits (not measured)",
                         (unsigned)(i + 1u), (unsigned)e[0]);
                return stop(ctx, text);
            }
            a->RegT = sub.RegT;
            a->RegA = sub.RegA;
            a->RegD = sub.RegD;
            a->RegX = sub.RegX;
            /* the end of the list: a status 0 or below, or XFDCT, which ends the task (guide 4.2) */
            if ((int16_t)(uint16_t)sub.RegT <= 0 || (e[0] & 0377u) == 1u) break;
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* V:200B.nd100_other_functions */
    snprintf(text, sizeof text, "function %s (T %06oB, A %06oB, D %06oB, X %06oB) is not built", /* BUGS.md M59 */
             fn < 48u ? xf_names[fn] : "beyond XFGSM", (unsigned)a->Function, (unsigned)a->InA,
             (unsigned)a->InD, (unsigned)a->InX);
    return stop(ctx, text);
}

/* ---- the ND-500 doors, 512B and 513B ---------------------------------------------------------
 * SINTRAN III's A5XMSG/B5XMSG (NDInsight SINTRAN/NPL-SOURCE/NPL/MP-P2-N500.NPL, SUBR A5XMSG,B5XMSG:
 * one body for both numbers) takes the XMSG function from the first parameter, loads A, D and X
 * from the others by function class, makes the same MON 2XMSG as the ND-100's 200B, and at X5RET
 * writes the registers back into parameters by result group, each write let through by the
 * function's bit in XMRETMASK (bit n = parameter n+1). So the ND-500 call runs the 200B work part
 * above: one XMSG, two calling forms. nd-lang probe G513A on lane 2 (direct calls, six INTEGER
 * parameters; docs/measurements/xmsg-nd500-door-2026-12-05.md there) measured XFDUM, XFOPN, XFGET,
 * XFP2M, XFREL, XFCLS (and its XEIPN), XFDCT, and XFOPN through 512B: the function value is T
 * widened to 32 bits, the error exit is never taken, the writes are the ones below. */

/* XMRETMASK of MP-P2-N500.NPL, octal, index = the function */
static const uint16_t xm_ret_mask[48] = {
    016, 0, 04, 0, 034, 0, 020, 020, 0, 014, 02, 0, 0, 074, 034, 04,
    0, 0, 0, 0, 0, 0, 034, 04, 0, 0, 0, 0, 0, 0, 0, 0,
    034, 0, 0, 0, 0, 0, 0, 04, 070, 0360, 014, 0, 0, 0, 0, 016
};

/* A5XMSG's input classes (MP-P2-N500.NPL :2240-2410) and X5RET's result groups (:2673-2745) */
enum { IN_NONE, IN_ADX, IN_AD_X, IN_A_X, IN_X_A, IN_BUFFER, IN_ILLEGAL };
enum { OUT_NONE, OUT_DUM, OUT_P2M, OUT_RCV, OUT_WRI, OUT_REA };

static int xm_in_class(uint32_t fn)
{
    switch (fn) {
    case 0: case 1: case 10: case 47: return IN_NONE;                       /* LFDUM LFDCT LFOPN LFGSM */
    case 2: case 3: case 4: case 5: case 8: case 9: case 11: case 13: case 14: case 15:
    case 23: case 30: case 31: case 32: case 37: case 42: return IN_ADX;    /* A p2, D p3, X p4 */
    case 12: case 22: return IN_AD_X;                                       /* AD p2, X p3 (LFSND LFM2P) */
    case 38: case 40: return IN_A_X;                                        /* A p2, X p3 (LFALM LFLMP) */
    case 39: return IN_X_A;                                                 /* X p2, A p3 (LFFRM) */
    case 6: case 7: case 41: case 43: return IN_BUFFER;                     /* LFREA LFWRI LFRRE LFWRT */
    default: return IN_ILLEGAL;                                             /* X5EILF */
    }
}

static int xm_out_group(uint32_t fn)
{
    switch (fn) {
    case 0: case 10: case 47: return OUT_DUM;            /* RFDUM RFOPN RFGSM: p2 A, p3 D, p4 X */
    case 23: case 9: return OUT_P2M;                     /* RFP2M RFMST: p3 AD, p4 X */
    case 13: case 32: case 4: case 14: case 22: case 42: case 2: case 15: case 39:
        return OUT_RCV;                                  /* p3 A, p4 D, p5 X, p6 T */
    case 7: case 40: return OUT_WRI;                     /* RFWRI RFLMP: p4 A, p5 D, p6 X */
    case 6: return OUT_REA;                              /* RFREA: p5 D, the bytes read */
    default: return OUT_NONE;
    }
}

static uint32_t xm_param(MonContext *ctx, uint32_t i, int *missing)
{
    if (i >= ctx->arg_count) {
        *missing = 1;
        return 0u;
    }
    return mon_read_param_word(ctx, (int)i);
}

static void xm_put(MonContext *ctx, uint32_t fn, uint32_t i, uint32_t value)
{
    if (i < ctx->arg_count && ((xm_ret_mask[fn] >> (i)) & 1u)) mon_write_param_word(ctx, (int)i, value);
}

MonResult mon_xmsg_nd500_door(MonContext *ctx)
{
    static char text[160];
    if (ctx->arg_count < 1u) return stop(ctx, "called with no parameter (the function): not measured");
    const uint32_t word = mon_read_param_word(ctx, 0);
    const uint32_t fn = word & 077u;                     /* A5XMSG masks it with X5MASK, 77B */
    const int in = xm_in_class(fn);
    /* XFREA with bit 15 alone (100006B), as XMP-500-B02 XMPOPNM reads XROUT's answer: the same as
     * XFREA 6 (nd-lang probe G513G 7, 8, 14 on lane 2) */
    const int buffer_ok = in == IN_BUFFER && (fn == 6u || fn == 7u)
                          && ((word & ~(uint32_t)077u) == 0u || (fn == 6u && (word & ~(uint32_t)077u) == MON_XF_OPT_WTF));
    /* XFRCV with XFWTF alone (100015B), as XMP-500-B02 XMPFRCV makes it for XECHO.SNX: with a
     * message queued answered as with no option (nd-lang probe G513F 6 = 11 on lane 2). On an empty
     * port it waits as the ND-100 call does: A5XMSG (MP-P2-N500.NPL 142417-142422) makes the same
     * MON 2XMSG with the whole function word, the process waits in N5XMWAIT (X5LEAVE, 142464) and
     * the results are written back at X5RET (142502) when XMSG restarts it - carved, and in step with
     * G513G 13 (XFRCV 100015B straight after a letter to XROUT: its answer, written back). The wait
     * is the work part's (mon_request_wait), made by the host's run library. */
    /* XFREL with bit 15 alone (100003B), as XMP-500-B02 XMPOPNM releases XROUT's answer: as XFREL 3
     * (nd-lang probe G513H on lane 2: of -1 1, again XENDM, of an id 1, again XEBFC, nothing written) */
    const int rcv_wtf = (fn == 13u || fn == 3u) && (word & ~(uint32_t)077u) == MON_XF_OPT_WTF;
    if (in == IN_ILLEGAL || (in == IN_BUFFER && !buffer_ok) || (word & 0xFFFF0000u) != 0u
        || ((word & MON_XF_OPT_WTF) != 0u && !rcv_wtf && !buffer_ok)) {
        snprintf(text, sizeof text, "function word %011oB (%s): %s", (unsigned)word,
                 fn < 48u ? xf_names[fn] : "beyond XFGSM",
                 in == IN_BUFFER ? "this buffer function, or XFREA/XFWRI with an option bit, is not measured"
                 : in == IN_ILLEGAL ? "an illegal function (X5EILF): its answer is not measured"
                 : "these option bits through the ND-500 door are not measured");
        return stop(ctx, text);
    }
    MonArgs_200B a;
    memset(&a, 0, sizeof a);
    int missing = 0;
    a.Function = word & 0xFFFFu;                         /* MONXM gives N5XFU, options and all, as T */
    switch (in) {
    case IN_ADX:
        a.InA = xm_param(ctx, 1, &missing) & 0xFFFFu;
        /* XFREL with two parameters (the function, the message), as XMP-500-B02 XMPOPNM makes it in
         * XECHO.DOM: answered as with three (nd-lang probe G513I on lane 2); XFREL reads A only and
         * writes nothing back (XMRETMASK 0). XFCLS with two parameters (the function, the port), as
         * XMP-500-B02 XMPFCLS makes it in XPING.DOM: answered as with three and six (nd-lang probe
         * G513J on lane 2: an open port 1, again -22 XEIPN, -1 1, a port never opened -22, p2 never
         * written); its work part reads A only. Every other function with two stops below. */
        if (ctx->arg_count == 2u && (fn == 3u || fn == 11u)) break;
        a.InD = xm_param(ctx, 2, &missing) & 0xFFFFu;
        /* XFGET, XFREL and XFP2M with three parameters (no p4, so no X): probe G513B on lane 2
         * answered them as with six (sintranx src/docs/measurements-xmsg-513b-three-2026-12-05.md);
         * their work parts above do not read X. Every other function without p4 stops below. */
        /* XFSCM with three parameters (the function, the message, the port), as XMP-500-B02 XMPFSCM
         * makes it: nd-lang probe G513E on lane 2 answered it as with six (value 1, nothing written,
         * the message current; XEBFC, XEIBP as with six); its work part does not read X. */
        if (ctx->arg_count == 3u && (fn == 2u || fn == 3u || fn == 8u || fn == 23u)) break;
        a.InX = xm_param(ctx, 3, &missing) & 0xFFFFu;
        break;
    case IN_AD_X: {
        const uint32_t ad = xm_param(ctx, 1, &missing);
        a.InA = ad >> 16;
        a.InD = ad & 0xFFFFu;
        a.InX = xm_param(ctx, 2, &missing) & 0xFFFFu;
        break;
    }
    case IN_A_X:
        a.InA = xm_param(ctx, 1, &missing) & 0xFFFFu;
        a.InX = xm_param(ctx, 2, &missing) & 0xFFFFu;
        break;
    case IN_X_A:
        a.InX = xm_param(ctx, 1, &missing) & 0xFFFFu;
        a.InA = xm_param(ctx, 2, &missing) & 0xFFFFu;
        break;
    case IN_BUFFER: {
        /* XFREA, XFWRI (A5XMSG LFREA/LFWRI): p2 the byte count as a double word, p3 the buffer -
         * the bytes at its address, which SINTRAN III moves between the ND-500 and its
         * communication buffer (X5BUF, 3RMED/3WMED) - and X from p4, the displacement. nd-lang
         * probes G513C and G513D on lane 2, the real XMP-500-B02's form (4 parameters) and 6. */
        const uint32_t count = xm_param(ctx, 1, &missing);
        a.InX = xm_param(ctx, 3, &missing) & 0xFFFFu;
        if (missing) break;
        if ((count >> 16) != 0u) {
            snprintf(text, sizeof text, "%s of %011oB bytes (a high half): not measured", xf_names[fn], (unsigned)count);
            return stop(ctx, text);
        }
        if (count > 04000u) {
            /* IF A><0 OR 4000<<D THEN XEITL; GO X5ILP (MP-P2-N500.NPL LFREA): the value XEITL, no
             * XMSG call and nothing written. Measured with 4001B bytes (G513C 14, G513D 11). */
            if (ctx->set_i1) ctx->set_i1(ctx->cpu, (uint32_t)(int32_t)MON_XE_ITL);
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        a.InD = count;
        a.UserArea.ctx = ctx;
        a.UserArea.c = NULL;
        a.UserArea.addr = ctx->arg_addresses[2];
        break;
    }
    default:
        break;
    }
    if (missing) {
        snprintf(text, sizeof text, "%s with %u parameters, fewer than it reads: not measured", xf_names[fn],
                 (unsigned)ctx->arg_count);
        return stop(ctx, text);
    }
    const MonResult r = mon_work_200B_XMSGFunction(ctx, &a);
    /* a port opened through this door is an ND-500 program's (XFM2P gives its X as 177776B, G513K) */
    if (r == MON_SUCCESS && fn == 10u && a.RegT == 1u) mon_xmsg_port_set_nd500(mon_xmsg_system(), (uint16_t)a.RegA);
    if (r != MON_SUCCESS || ctx->halt_requested || ctx->wait_requested) return r;
    const uint32_t value = (uint32_t)(int32_t)(int16_t)(a.RegT & 0xFFFFu);
    if ((int32_t)value > 0) {                            /* X5RET: T < 0 goes to X5ERET, no write-back */
        switch (xm_out_group(fn)) {
        case OUT_DUM:
            xm_put(ctx, fn, 1, a.RegA & 0xFFFFu);
            xm_put(ctx, fn, 2, a.RegD & 0xFFFFu);
            xm_put(ctx, fn, 3, a.RegX & 0xFFFFu);
            break;
        case OUT_P2M:
            xm_put(ctx, fn, 2, ((a.RegA & 0xFFFFu) << 16) | (a.RegD & 0xFFFFu));
            xm_put(ctx, fn, 3, a.RegX & 0xFFFFu);
            break;
        case OUT_RCV:
            /* X5RET RFRCV..RFM2P (MP-P2-N500.NPL 142711B-142726B): p3 0:A, p4 0:D, but p5 is
             * X:D shifted right 16 (A:=B; AD SH -20), so X is sign-extended (G513K 3: 37777777776B) */
            xm_put(ctx, fn, 2, a.RegA & 0xFFFFu);
            xm_put(ctx, fn, 3, a.RegD & 0xFFFFu);
            xm_put(ctx, fn, 4, (uint32_t)(int32_t)(int16_t)(a.RegX & 0xFFFFu));
            xm_put(ctx, fn, 5, value);
            break;
        case OUT_WRI:
            xm_put(ctx, fn, 3, a.RegA & 0xFFFFu);
            xm_put(ctx, fn, 4, a.RegD & 0xFFFFu);
            xm_put(ctx, fn, 5, a.RegX & 0xFFFFu);
            break;
        case OUT_REA:   /* G513C 6 to 9: p5 the bytes read, when there is a p5 */
            xm_put(ctx, fn, 4, a.RegD & 0xFFFFu);
            break;
        default:
            if (xm_ret_mask[fn] != 0u) {
                snprintf(text, sizeof text, "%s: its write-back group is not read from X5RET", xf_names[fn]);
                return stop(ctx, text);
            }
            break;
        }
    }
    if (ctx->set_i1) ctx->set_i1(ctx->cpu, value);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
