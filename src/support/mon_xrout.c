/*
 * mon_xrout.c - XROUT, the name and routing service of XMSG, as an XMSG task of its own
 * (mon_xmsg.h MON_XMSG_XROUT_TASK; docs/plan-xmsg.md section 5).
 *
 * Owner, 2026-12-03: XROUT is "own task, real hooks". It is reached only by letters (XFSND with
 * XFROU) and works on them through the kernel's ordinary functions under its own task number,
 * plus the two hooks mon_xmsg_route_take and mon_xmsg_route_answer. The name table is XROUT's,
 * not the kernel's.
 *
 * The letter (COSMOS Programmer Guide ND-60.164.3 appendix B; NDInsight SINTRAN/XMSG/DOC/XMSG-API.md
 * section 4): byte 0 serial, byte 1 service (XS*), bytes 2-3 the length of the rest; then parameter
 * blocks, each on an even byte: number (negative: a string), length, data. On the answer XROUT
 * writes its status (XR*) over byte 1 and sends the same buffer back.
 *
 * Measured on lane 2 (SINTRAN III VSX/500 L, XMSG 210373M; nd-lang probe MONXE,
 * docs/measurements/xmsg-xroute-letter-2026-12-04.md): the XSLET letter of NOTIS-DS-NO-D04 to the name
 * *UEXPM, which no port on lane 2 holds, came back to the sender's port as type XMROU with byte 1 =
 * 2 (XRUNN, "Unknown name (of server or system)") and every other byte as sent; it was there at the
 * sender's next call.
 *
 * Built: XSLET to a name nobody holds, secure (returned as XRUNN) or not (released, MONXS). Everything else stops by name (MON_XMSG_NOT_BUILT): the
 * other services, and a letter to a name that is held - there is none yet, since no service that
 * gives a name (XSNAM) is built.
 */
#include "mon_xmsg.h"
#include <stdio.h>
#include <string.h>

/* Services and statuses, ND's XMSG-VALUES-L.SYMB (NDInsight SINTRAN/XMSG/), octal there. */
#define XS_LET 0101u   /* XSLET: send a letter to a named port */
#define XR_UNN 2u      /* XRUNN: unknown name (of server or system) */

/* The longest name kept in a stop text. */
#define NAME_MAX_TEXT 32u

/* Find parameter 1 as a string; 1 and the name, or 0 when the letter does not hold it. */
static int letter_name(const uint8_t *b, uint32_t n, char *name, uint32_t room)
{
    uint32_t at = 4u;
    while (at + 2u <= n) {
        const int8_t number = (int8_t)b[at];
        const uint32_t len = b[at + 1u];
        if (number == 0) {   /* a fill byte */
            at++;
            continue;
        }
        if (at + 2u + len > n) return 0;
        if (number == -1) {
            const uint32_t c = (len < room - 1u) ? len : room - 1u;
            memcpy(name, b + at + 2u, c);
            name[c] = '\0';
            return 1;
        }
        at += 2u + len;
        at += at & 1u;   /* every block starts on an even byte */
    }
    return 0;
}

/* One letter, XROUT's current message. 1 answered, or MON_XMSG_NOT_BUILT and *why. */
static int serve_one(MonXmsg *k, const char **why)
{
    static char text[160];
    uint8_t b[MON_XMSG_MAX_MSG];
    uint32_t n = 0;
    int st = mon_xmsg_read(k, MON_XMSG_XROUT_TASK, b, sizeof b, 0, &n);
    if (st != 1) return st;
    if (n < 4u || 4u + (((uint32_t)b[2] << 8) | b[3]) > n) {
        snprintf(text, sizeof text, "XROUT: a letter of %u bytes whose length field says more: XRMTL is not measured",
                 (unsigned)n);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (b[1] != XS_LET) {
        snprintf(text, sizeof text, "XROUT: service %03oB is not built", (unsigned)b[1]);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    char name[NAME_MAX_TEXT + 1u];
    if (!letter_name(b, n, name, sizeof name)) {
        *why = "XROUT: XSLET with no name (parameter 1): XRMMP is not measured";
        return MON_XMSG_NOT_BUILT;
    }
    /* XROUT's name table: no service that gives a name (XSNAM) is built, so it holds none and every
     * name is unknown, as *UEXPM was on lane 2. A letter sent without XFSEC (XFROU alone, CHAT:PROG's
     * form) does not come back (nd-lang probe MONXS F, I on lane 2): XMSG discards and releases a
     * non-secure message it cannot deliver (COSMOS Programmer Guide ND-60.164.3, XFSEC). */
    if (mon_xmsg_route_secure(k) == 0) return mon_xmsg_route_discard(k);
    uint8_t head[2] = {b[0], (uint8_t)XR_UNN};
    uint32_t written = 0;
    st = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, 0u, head, 2u, 0, &written);
    if (st != 1) return st;
    st = mon_xmsg_route_answer(k);
    if (st == MON_XMSG_NOT_BUILT) {
        snprintf(text, sizeof text, "XROUT: the port that sent the XSLET letter to %s is closed: the secure return is not measured",
                 name);
        *why = text;
    }
    return st;
}

int mon_xrout_serve(MonXmsg *k, const char **why)
{
    static const char *none = "";
    if (!why) why = &none;
    for (;;) {
        const int st = mon_xmsg_route_take(k);
        if (st == 0) return 1;
        if (st != 1) {
            *why = "XROUT: still holds a letter it could not answer";
            return (st == MON_XMSG_NOT_BUILT) ? st : MON_XMSG_NOT_BUILT;
        }
        const int done = serve_one(k, why);
        if (done != 1) return (done == MON_XMSG_NOT_BUILT) ? done : MON_XMSG_NOT_BUILT;
    }
}
