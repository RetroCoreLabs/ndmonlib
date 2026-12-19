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
 * Names, measured on lane 2 (nd-lang probes MONXT, MONXV; docs/measurements/xmsg-names-2026-12-05.md),
 * with the XSNAM letter of the real XMP-100-1-B02 XMPOPNM (serial S, service 102B, length 8,
 * parameter -1 the name), sent with XFROU alone:
 *  - XSNAM: the answer comes back to the sending port in the same element, type XMROU, 4 bytes
 *    long: the serial, the status (XRSOK 0; XRDDF 3 when another port has the name), length 0.
 *    The sender's magic number stays the sending port's. Not secure, and still answered.
 *  - XSLET to a held name: the letter goes to the holder's port as it was sent, type XMROU, with
 *    the sender's magic number; nothing goes back to the sender.
 *  - The name goes when its port is closed by XFCLS and when its program ends (a secure XSLET then
 *    came back XRUNN, and the name could be given again).
 *
 * Built: XSNAM as above, XSLET to a held name, XSLET to a name nobody holds, secure (returned as
 * XRUNN), also not secure (MXRO); XSCRS (MONYB) and XSNSP (MONYC), and a non-secure XSLET to a
 * connection port with no seat left (returned XRBUS, MONYC); XSNSP from a port that is not a
 * connection port (XRNSE from a named port, XRUNM from a port with no name, MONYD); a non-secure
 * XSLET with parameter -2, a remote system (returned whole, XRUKS: the real CHATSV's trunk letters
 * on lane 2, nd-lang xmsg-chat-chain-lane2-2026-12-06.md; secure the same, MONMS). Everything else stops by name (MON_XMSG_NOT_BUILT): the other
 * services; a second name for a port, or the same name again from its holder; a name longer than
 * MON_XROUT_NAME_MAX or a full table; a holder whose port is gone; and every letter after a named
 * port was closed while its program still held a letter delivered to it (BUGS.md M70).
 */
#include "mon_xmsg.h"
#include "mon_session.h"
#include <stdio.h>
#include <string.h>

/* Services and statuses, ND's XMSG-VALUES-L.SYMB (NDInsight SINTRAN/XMSG/), octal there. */
#define XS_LET 0101u   /* XSLET: send a letter to a named port */
#define XS_NAM 0102u   /* XSNAM: give name to this port */
#define XS_GNI 0105u   /* XSGNI: get name (param: MC/PORTNO); XMSG-VALUES-L.SYMB XSGNI=69 */
#define XS_DRN 0111u   /* XSDRN 73: define remote system name (DEF-REMOTE); XMSG-PL-VALUES-L.INCL */
#define XS_DSY 0112u   /* XSDSY 74: define system route (DEFINE-SYSTEM-ROUTE sends it) */
#define XS_GSY 0113u   /* XSGSY 75: get routing info for system N; XMSG-PL-VALUES-L.INCL */
#define XS_LKI 0114u   /* XSLKI 76: START-LINK sends it (lane 2, MONYQ run) */
#define XS_GIN 0122u   /* XSGIN 82: get information about name */
#define XS_DLO 0123u   /* XSDLO 83: define local system (privileged); RetroIO XroutService.XSDLO */
#define XS_DAT 0130u   /* XSDAT 88: DEFINE-FRIEND-SYSTEM sends it, sub-service 1 */
#define XS_CRS 0120u   /* XSCRS: create service (name, init no of SP's); XMSG-PL-VALUES-L.INCL line 188, 80 */
#define XS_NSP 0121u   /* XSNSP: new service point(s); XMSG-PL-VALUES-L.INCL line 189, 81 */
#define XR_SOK 0u      /* XRSOK: OK */
#define XR_UNN 2u      /* XRUNN: unknown name (of server or system) */
#define XR_DDF 3u      /* XRDDF: another port already has this name */
#define XR_MMP 6u      /* XRMMP: missing mandatory parameter; XMSG-PL-VALUES-L.INCL line 252 */
#define XR_UNM 7u      /* XRUNM: unknown magic number; XMSG-PL-VALUES-L.INCL line 253 */
#define XR_PRV 10u     /* XRPRV: caller was not privileged; XMSG-PL-VALUES-L.INCL line 256 */
#define XR_ISY 11u     /* XRISY: illegal system number parameter (RetroIO XroutError) */
#define XR_NRO 12u     /* XRNRO: no access to remote system (RetroIO XroutError) */
#define XR_NCO 46u     /* XRNCO: no connection to this system, unknown status (RetroIO XroutError) */
#define XR_SYD 26u     /* XRSYD: attempt to redefine local system no (RetroIO XroutError) */
#define XR_BUS 30u     /* XRBUS: service points busy; XMSG-PL-VALUES-L.INCL line 276 (decimal there) */
#define XR_NSE 31u     /* XRNSE: this is not a service port; XMSG-PL-VALUES-L.INCL line 277 */
#define XR_UKS 33u     /* XRUKS: unknown remote system name or number; XMSG-PL-VALUES-L.INCL line 279 */

/* The longest name kept in a stop text. */
#define NAME_MAX_TEXT 32u

/* Find parameter 1 as a string; 1 and the name, or 0 when the letter does not hold it. *len is
 * its whole length (the copy in name is cut to room - 1 and ended with a 0). */
static int letter_string(const uint8_t *b, uint32_t n, int want, char *name, uint32_t room, uint32_t *full)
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
        if (number == want) {
            const uint32_t c = (len < room - 1u) ? len : room - 1u;
            memcpy(name, b + at + 2u, c);
            name[c] = '\0';
            *full = len;
            return 1;
        }
        at += 2u + len;
        at += at & 1u;   /* every block starts on an even byte */
    }
    return 0;
}

static int letter_name(const uint8_t *b, uint32_t n, char *name, uint32_t room, uint32_t *full)
{
    return letter_string(b, n, -1, name, room, full);
}

/* Find parameter number (> 0) as a 2-byte integer; 1 and *value, or 0 when the letter does not
 * hold it in that form. */
static int letter_int(const uint8_t *b, uint32_t n, int number, uint16_t *value)
{
    uint32_t at = 4u;
    while (at + 2u <= n) {
        const int8_t num = (int8_t)b[at];
        const uint32_t len = b[at + 1u];
        if (num == 0) {
            at++;
            continue;
        }
        if (at + 2u + len > n) return 0;
        if (num == number) {
            if (len != 2u) return 0;
            *value = (uint16_t)((b[at + 2u] << 8) | b[at + 3u]);
            return 1;
        }
        at += 2u + len;
        at += at & 1u;
    }
    return 0;
}

/* 1 when the letter holds parameter number (any length), 0 when not. */
static int letter_has(const uint8_t *b, uint32_t n, int number)
{
    uint32_t at = 4u;
    while (at + 2u <= n) {
        const int8_t num = (int8_t)b[at];
        const uint32_t len = b[at + 1u];
        if (num == 0) {
            at++;
            continue;
        }
        if (at + 2u + len > n) return 0;
        if (num == number) return 1;
        at += 2u + len;
        at += at & 1u;
    }
    return 0;
}

/* The entry holding name (len bytes), or NULL. */
static MonXroutName *find_name(MonXmsg *k, const char *name, uint32_t len)
{
    MonXroutName *t = mon_xmsg_xrout_names(k);
    for (uint32_t i = 0; i < MON_XROUT_NAMES; i++)
        if (t[i].used && t[i].len == len && memcmp(t[i].name, name, len) == 0) return &t[i];
    return NULL;
}

void mon_xrout_port_closed(MonXmsg *k, uint16_t i)
{
    MonXroutName *t = mon_xmsg_xrout_names(k);
    if (!t) return;
    for (uint32_t e = 0; e < MON_XROUT_NAMES; e++)
        if (t[e].used && t[e].port_index == i) memset(&t[e], 0, sizeof t[e]);
}

/* XROUT's answer to its current letter: byte 1 the status; with cut, the letter cut to its first
 * four bytes and length 0 (the XSNAM answer, MONXT G N); then back to the sending port. */
static int answer(MonXmsg *k, const uint8_t *b, uint8_t status, int cut)
{
    uint8_t head[4] = {b[0], status, 0u, 0u};
    uint32_t written = 0;
    const int st = cut ? mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, head, 4u, 0, &written)
                       : mon_xmsg_write(k, MON_XMSG_XROUT_TASK, 0u, head, 2u, 0, &written);
    if (st != 1) return st;
    return mon_xmsg_route_answer(k);
}

/* XSGNI (105B): the name of the port with the least system/port number at or above parameter 1
 * (Communication Guide ND-60.134.2 4.4.2.7). The answer, as D100's XROUT gave it to LIST-NAMES
 * (NDInsight SINTRAN/XMSG/DOC/XMSG-PROTOCOL.md 9.1.2, captures/LIST-NAMES-2026-11-10, every frame
 * decoded): serial, 00, the length, 01 04 <magic32>, FE <n> <name> [00 when n is odd]
 * [03 02 <free seats> for a connection port]; past the last row serial 00 00 04 01 02 00 00. A
 * system name is the row with port word 1; lane 2, LANE2 defined as 100, answered 100/0 with
 * 00 00 00 0E 01 04 00 64 00 01 FE 05 "LANE2" (sintranx src/docs/analysis-tadadm-connect-to.md).
 * The rows here: the local system name (MonSystem.xmsg_system_name), XROUT's named ports and the
 * names XSDRN gave other systems (port word 1). A letter with no parameter (00 45 00 00, CONNECT-TO's)
 * gets the first system-name row (see below). Not measured, so stopped by name: a walk that reaches the place of
 * the local system row when no name is given, a 16-bit parameter that is not 0, and an answer that
 * does not fit the letter's buffer. */
static int serve_gni(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[160];
    uint32_t q = 0;
    int first_system = 0;
    if (n == 4u && b[2] == 0u && b[3] == 0u) {
        /* No parameter: COS-CONN-TO-E02 writes 00 45 00 00. Lane 2 answered the LOCAL system row
         * when the local system has a name, whatever the numbers of the other names: LANE2 100/1
         * (nd-lang docs/measurements/tad-login-lane2-2026-12-07.md section 6 item 1), and LANEB
         * 200/1 on a system 200 that had LANEA 100/1 defined (xsgni-own-name-lane2-2026-12-12.md;
         * sintranx BUGS S82). With no local name, the first system-name row (port word 1): LANEB
         * 200/1 when XROUT held *XM-FIDO as 100/0205 (xmsg-command-lane2-2026-12-09.md section 5). */
        q = 0u;
        first_system = 1;
    } else if (n >= 8u && b[4] == 1u && b[5] == 2u && b[6] == 0u && b[7] == 0u) {
        q = 0u;
    } else if (n >= 10u && b[4] == 1u && b[5] == 4u) {
        q = ((uint32_t)b[6] << 24) | ((uint32_t)b[7] << 16) | ((uint32_t)b[8] << 8) | b[9];
    } else {
        *why = "XROUT: XSGNI whose parameter 1 is not a 16-bit 0 or a 32-bit number: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    const char *local_name = mon_xmsg_name_of(k);
    const uint32_t sys_row = ((uint32_t)mon_xmsg_system_number_of(k) << 16) | 1u;
    const char *best_name = NULL;
    uint32_t best = 0, best_len = 0;
    int best_conn = 0;
    uint16_t best_seats = 0;
    if (local_name[0] != '\0') {
        if (sys_row >= q) {
            best = sys_row;
            best_name = local_name;
            best_len = (uint32_t)strlen(local_name);
        }
    } else if (q <= sys_row) {
        *why = "XROUT: XSGNI over the local system row, and no XMSG system name is set: "
               "what XROUT answers then is not measured";
        return MON_XMSG_NOT_BUILT;
    }
    /* The names XSDRN gave other systems are rows too, port word 1: lane 2's LIST-SYSTEMS walk gave
     * 200/1 LANEB, 900/1 SINTRANX, 901/1 RETROIO after the local named ports (section 5). A second
     * name for the same number is the next port word: LANEB then OTHER for 200 gave 200/1 LANEB and
     * 200/2 OTHER, and LIST-SYSTEMS printed "LANEB (OTHER)" (section 9). The low half is the row's
     * key, written once when the name is given (MonXroutRemote.seq), so taking a name away does not
     * renumber the others. */
    const MonXroutNet *net = mon_xmsg_xrout_net(k);
    /* no parameter and a local name: the local row is the answer (above), no other system's row */
    const int own_only = first_system && local_name[0] != '\0';
    for (uint32_t i = 0; i < MON_XROUT_REMOTES && !own_only; i++) {
        const MonXroutRemote *r = &net->remotes[i];
        if (!r->used) continue;
        const uint32_t m = ((uint32_t)r->number << 16) | r->seq;
        if (m < q || (best_name != NULL && m >= best)) continue;
        best = m;
        best_name = (const char *)r->name;
        best_len = r->len;
        best_conn = 0;
        best_seats = 0;
    }
    MonXroutName *names = mon_xmsg_xrout_names(k);
    for (uint32_t i = 0; i < MON_XROUT_NAMES && !first_system; i++) {
        const MonXroutName *e = &names[i];
        if (!e->used) continue;
        const uint32_t m = ((uint32_t)mon_xmsg_system_number_of(k) << 16)
                         | ((((uint32_t)e->port_index + 1u) << 7 | e->random) & 0xFFFFu);
        if (m < q || (best_name != NULL && m >= best)) continue;
        best = m;
        best_name = (const char *)e->name;
        best_len = e->len;
        best_conn = e->connection;
        best_seats = e->seats;
    }
    uint8_t out[4u + 6u + 2u + MON_XROUT_NAME_MAX + 1u + 4u];
    uint32_t len;
    out[0] = b[0];
    out[1] = (uint8_t)XR_SOK;
    if (best_name == NULL) {
        out[4] = 1u; out[5] = 2u; out[6] = 0u; out[7] = 0u;
        len = 8u;
    } else {
        out[4] = 1u; out[5] = 4u;
        out[6] = (uint8_t)(best >> 24); out[7] = (uint8_t)(best >> 16);
        out[8] = (uint8_t)(best >> 8);  out[9] = (uint8_t)best;
        out[10] = 0376u; out[11] = (uint8_t)best_len;
        memcpy(&out[12], best_name, best_len);
        len = 12u + best_len;
        if (best_len & 1u) out[len++] = 0u;
        if (best_conn) {
            out[len++] = 3u; out[len++] = 2u;
            out[len++] = (uint8_t)(best_seats >> 8); out[len++] = (uint8_t)best_seats;
        }
    }
    out[2] = (uint8_t)((len - 4u) >> 8);
    out[3] = (uint8_t)(len - 4u);
    uint32_t written = 0;
    int st = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, out, len, 0, &written);
    if (st != 1) return st;
    if (written != len) {
        snprintf(text, sizeof text, "XROUT: an XSGNI answer of %u bytes in a buffer that holds %u: not measured",
                 (unsigned)len, (unsigned)written);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    return mon_xmsg_route_answer(k);
}

/* XSNAM: give the name to the port the letter came from. */
static int serve_name(MonXmsg *k, const uint8_t *b, const char *name, uint32_t len, int connection,
                      uint16_t seats, const char **why)
{
    static char text[160];
    const char *svc = connection ? "XSCRS" : "XSNAM";
    uint16_t from = 0, random = 0;
    const int open = mon_xmsg_route_from(k, &from, &random);
    if (open != 1) {
        snprintf(text, sizeof text, "XROUT: %s %s from a port that is closed: not measured", svc, name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutName *held = find_name(k, name, len);
    if (held && held->port_index == from) {
        snprintf(text, sizeof text, "XROUT: %s %s again from the port that has it: not measured", svc, name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (held) return answer(k, b, (uint8_t)XR_DDF, 1);   /* MONXT M N */
    MonXroutName *t = mon_xmsg_xrout_names(k);
    MonXroutName *room = NULL;
    for (uint32_t e = 0; e < MON_XROUT_NAMES; e++) {
        if (t[e].used && t[e].port_index == from) {
            snprintf(text, sizeof text, "XROUT: %s %s for a port that has a name already: not measured", svc, name);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        if (!t[e].used && !room) room = &t[e];
    }
    if (!room) {
        snprintf(text, sizeof text, "XROUT: %s %s with the name table full: XRNSP is not measured", svc, name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    room->used = 1u;
    room->len = (uint8_t)len;
    room->port_index = from;
    room->random = random;
    room->connection = (uint8_t)connection;
    room->seats = seats;
    memcpy(room->name, name, len);
    return answer(k, b, (uint8_t)XR_SOK, 1);   /* MONXT E G; XSCRS MONYB E */
}

/* XSNSP: more free connections (seats) for the connection port the letter came from.
 * Measured on lane 2 (nd-lang probe MONYC, docs/measurements/xmsg-xsnsp-2026-12-05.md there) with
 * the letter of the real XMP-500-B02 XMPINFC (serial, 121B, length 4, parameter 1 = 1), sent with
 * XFROU alone from a connection port of one seat whose seat was taken: answered on that port in the
 * same element, type XMROU, 4 bytes (serial, XRSOK, length 0), and the next XSLET reached the port
 * again. With parameter 2 and no parameter 1: answered XRMMP the same way, and the next XSLET came
 * back XRBUS (no seat given). Communication Guide ND-60.134.2 4.4.2.3: parameter 1 is "No of new
 * free connections"; a count other than 1 adds that many by the guide, a count of 0 or less (the
 * COSMOS Programmer Guide's "or decrements") was not measured and stops by name.
 * From a port that is not a connection port (nd-lang probe MONYD, same measurement file): a port
 * named with XSNAM is answered the same way with XRNSE (31), a port with no name with XRUNM (7). */
static int serve_nsp(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[160];
    uint16_t from = 0, random = 0, count = 0;
    if (mon_xmsg_route_from(k, &from, &random) != 1) {
        *why = "XROUT: XSNSP from a port that is closed: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutName *t = mon_xmsg_xrout_names(k);
    MonXroutName *held = NULL;
    for (uint32_t e = 0; e < MON_XROUT_NAMES; e++)
        if (t[e].used && t[e].port_index == from) held = &t[e];
    if (!held) return answer(k, b, (uint8_t)XR_UNM, 1);   /* MONYD T, U */
    if (!held->connection) return answer(k, b, (uint8_t)XR_NSE, 1);   /* MONYD L, M */
    if (!letter_int(b, n, 1, &count)) {
        uint16_t other = 0;
        if (letter_int(b, n, 2, &other)) return answer(k, b, (uint8_t)XR_MMP, 1);   /* MONYC first run */
        *why = "XROUT: XSNSP without a 2-byte parameter 1 (and not the parameter-2 form measured): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    if ((int16_t)count <= 0) {
        snprintf(text, sizeof text, "XROUT: XSNSP with a count of %d: only a count above 0 is measured",
                 (int)(int16_t)count);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if ((uint32_t)held->seats + count > 0xFFFFu) {
        *why = "XROUT: XSNSP past 65535 seats: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    held->seats = (uint16_t)(held->seats + count);
    return answer(k, b, (uint8_t)XR_SOK, 1);   /* MONYC \ */
}

/* ---- other systems: XSDRN, XSLKI, XSGIN, XSDAT (BUGS.md M79) ----
 *
 * Measured on lane 2 (nd-lang docs/measurements/xmsg-remote-hdlc-2026-12-06.md section 1): the
 * letters XMSG-COMMAND 210373M sends to the local XROUT for DEF-REMOTE, START-LINK and
 * DEFINE-FRIEND-SYSTEM, and XROUT's replies, byte for byte. None of them crossed the line. Only
 * those letter shapes are answered; any other shape of the same service stops by name. */

/* The number of parameter blocks in the letter, or -1 when one runs past its end. */
static int letter_count(const uint8_t *b, uint32_t n)
{
    uint32_t at = 4u;
    int count = 0;
    while (at + 2u <= n) {
        const int8_t num = (int8_t)b[at];
        const uint32_t len = b[at + 1u];
        if (num == 0) {
            at++;
            continue;
        }
        if (at + 2u + len > n) return -1;
        count++;
        at += 2u + len;
        at += at & 1u;
    }
    return count;
}

/* The remote system named name, or NULL. */
static MonXroutRemote *find_remote(MonXmsg *k, const char *name, uint32_t len)
{
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++) {
        MonXroutRemote *r = &net->remotes[i];
        if (r->used && r->len == len && memcmp(r->name, name, len) == 0) return r;
    }
    return NULL;
}

/* XSDLO (83): DEFINE-LOCAL-SYSTEM. Lane 2, system 100 (nd-lang
 * docs/measurements/xmsg-command-lane2-2026-12-09.md section 2): XMSG-COMMAND's DEFINE-LOCAL-SYSTEM 100
 * sent 01 53 00 08 01 02 00 64 02 02 00 00 (1 the number, 2 zero), XROUT answered 01 00 00 00 and the
 * program printed Ok. DEFINE-LOCAL-SYSTEM 900 on system 100 (same page, section 4): 01 53 00 08 01 02
 * 03 84 02 02 00 00 answered 01 1A 00 00, XRSYD 26 "attempt to redefine local system no" (RetroIO
 * XroutError.XRSYD), and the program printed "XMSG Routing/Naming error: Local system number already
 * defined" (COSMOS Operator Guide ND-30.025.02 p.126: "It is illegal to redefine the local system"). */
static int serve_dlo(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    uint16_t number = 0;
    uint16_t second = 0;
    if (letter_count(b, n) != 2 || !letter_int(b, n, 1, &number) || !letter_int(b, n, 2, &second) || second != 0u) {
        *why = "XROUT: XSDLO not of the form 1 number, 2 zero (DEFINE-LOCAL-SYSTEM's): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    /* Number 0 is the local number: L07 077-S3XROU, XSDLO handler 011444, 011456-011457 (JAF 2;
     * LDA ,B -171, B-171 the local system number XSDLO itself stores at 011471). */
    if (number == 0u) number = mon_xmsg_system_number_of(k);
    return answer(k, b, (uint8_t)(number == mon_xmsg_system_number_of(k) ? XR_SOK : XR_SYD), 1);
}

/* XSDRN (73): DEF-REMOTE,,D901 901 sent 01 49 00 0A FF 04 "D901" 02 02 03 85 (-1 the name, 2 the
 * number); XROUT answered 01 00 00 00. LIST-SYSTEMS then showed 901. */
static int serve_drn(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    char name[NAME_MAX_TEXT + 1u];
    uint32_t len = 0;
    uint16_t number = 0;
    /* Without parameter 2 XSDRN takes a name away (L07 077-S3XROU, XSDRN handler 005705: 005722-005725
     * parameter 2 read with T=2, its normal return - none - goes through 005777 to 020246, which reads
     * parameter 1 with T=1 and answers status 6 when there is none (020251-020261), else copies the
     * name (017663) and looks for the row with it (021111); 006000-006004: no row, status 2; a row:
     * its word 1 bit 0 cleared (006005-006007), routine 021216 called, status 0; NDInsight
     * SINTRAN/XMSG/DOC/xrout-functions/105B-XSGNI/README.md section 5). Not measured on lane 2. */
    /* Before any parameter, 005707 calls 020156: for a letter from a local port XROUT asks XFM2P of
     * the sender (020222-020223) and goes on only with T 2, a privileged port; any other T answers
     * XRPRV 10 (020224-020240, entry 020156 leaves 020151 at 0). Lane 2: probe MONZL without XFPRV
     * got 00 0A 00 00 for a defined name, its port's XFM2P T 1; MONZM after XFPRV went through, T 2
     * (nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md). From another system the
     * routine takes another path (020177-020221), not read. */
    {
        uint16_t from = 0, random = 0;
        const int local = mon_xmsg_route_from(k, &from, &random);
        if (local != 1) {
            *why = local == 0 ? "XROUT: XSDRN from another system or a closed port: its privilege check (020177-020221) is not read"
                              : "XROUT: XSDRN with no letter held";
            return MON_XMSG_NOT_BUILT;
        }
        if (!mon_xmsg_port_privileged(k, (uint16_t)(from + 1u))) return answer(k, b, (uint8_t)XR_PRV, 1);
    }
    if (letter_count(b, n) == 0) return answer(k, b, (uint8_t)XR_MMP, 1);
    if (letter_count(b, n) == 1 && letter_name(b, n, name, sizeof name, &len)) {
        MonXroutRemote *r = find_remote(k, name, len);
        if (!r) return answer(k, b, (uint8_t)XR_UNN, 1);
        /* A defined name: word 1 bit 0 cleared and 021216 called (006005-006012). 021216 calls 015226,
         * which looks for a record among the 76B-word records of B-166 words 42-43 with bits 15 and
         * 13 of word 1 set and words 25-26 = the row's key; none: the row is unlinked and freed. What
         * those records are, and what the other branch (word 2 := 5, routine 137302) does, is not
         * read. Lane 2 took LANEB away with no link, no route and no friend system (probe MONZM):
         * XSDRN 00 00, then XSGIN LANEB 00 02 and the name could be given again. Only that state is
         * built. */
        const MonXroutNet *net = mon_xmsg_xrout_net(k);
        int routes = 0;
        for (uint32_t i = 0; i < MON_XROUT_ROUTES; i++)
            if (net->routes[i].used) routes = 1;
        if (net->links != 0u || routes || r->is_friend) {
            *why = "XROUT: XSDRN taking a defined name away with a link, a route or a friend system: what 015226 "
                   "finds then is not read (only the state with none was measured)";
            return MON_XMSG_NOT_BUILT;
        }
        memset(r, 0, sizeof *r);
        return answer(k, b, (uint8_t)XR_SOK, 1);
    }
    if (letter_count(b, n) != 2 || !letter_name(b, n, name, sizeof name, &len) || !letter_int(b, n, 2, &number)) {
        *why = "XROUT: XSDRN not of the form -1 name, 2 number (DEF-REMOTE's): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    /* A name XSDRN gave already: lane 2, system 100 with LANEB defined as 200
     * (nd-lang docs/measurements/xmsg-command-lane2-2026-12-09.md section 8), DEFINE-REMOTE-NAME,,LANEB,300
     * sent 01 49 00 0C FF 05 "LANEB" 00 02 02 01 2C and XROUT answered 01 03 00 00, XRDDF 3; the
     * program printed "XMSG Routing/Naming error: Another port already has this name". */
    if (find_remote(k, name, len)) return answer(k, b, (uint8_t)XR_DDF, 1);
    const int st = mon_xrout_define_remote(k, name, number, why);
    if (st != 1) return st;
    return answer(k, b, (uint8_t)XR_SOK, 1);
}

int mon_xrout_define_remote(MonXmsg *k, const char *name, uint16_t number, const char **why)
{
    static char text[160];
    const uint32_t len = name ? (uint32_t)strlen(name) : 0u;
    if (len == 0u || len > MON_XROUT_NAME_MAX || len > NAME_MAX_TEXT || number == 0u) {
        *why = "XROUT: XSDRN with an empty or long name, or system 0: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    if (find_remote(k, name, len)) {
        snprintf(text, sizeof text, "XROUT: XSDRN %s again: not measured", name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    MonXroutRemote *room = NULL;
    for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++) {
        /* A second name for a number that has one: lane 2 answered Ok (nd-lang
         * docs/measurements/xmsg-command-lane2-2026-12-09.md section 9); the XSGNI walk lists it. */
        if (!net->remotes[i].used && !room) room = &net->remotes[i];
    }
    if (number == mon_xmsg_system_number_of(k)) {
        /* Lane 2 answered Ok for a name for its own number (section 9), and with no local name the
         * walk then gave it as the local row 100/1; with a local name already, as here, not measured. */
        *why = "XROUT: XSDRN for the local system number: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    if (!room) {
        *why = "XROUT: XSDRN with the table of remote systems full: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    /* The key's low half: the lowest sequence 1..127 no row of that system holds (L07 077-S3XROU
     * 005741-005756: start at 1, one more while 020271 finds a row with the key, masked 177B; all
     * 127 taken is status 34B, not measured). */
    uint16_t seq = 1u;
    for (;;) {
        int taken = 0;
        for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++)
            if (net->remotes[i].used && net->remotes[i].number == number && net->remotes[i].seq == seq) taken = 1;
        if (!taken) break;
        if (++seq > 0177u) {
            *why = "XROUT: XSDRN with all 127 keys of a system taken (status 34B): not measured";
            return MON_XMSG_NOT_BUILT;
        }
    }
    memset(room, 0, sizeof *room);
    room->used = 1u;
    room->len = (uint8_t)len;
    room->number = number;
    room->seq = seq;
    memcpy(room->name, name, len);
    return 1;
}

/* XSLKI (76): START-LINK,1360,,,-1,, sent 01 4C 00 0A 01 02 02 F0 04 04 00 00 FF FF (1 the logical
 * unit 1360B; 4 two words 0, -1); XROUT answered 01 00 00 08 01 02 00 02 02 02 00 01 and SINTRAN
 * sent SABM on the line. What the answer's two values (parameter 1 = 2, parameter 2 = 1) mean is
 * not known, so only that letter, as the first link of the system, is answered. */
static int serve_lki(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    uint16_t lu = 0;
    const uint8_t want4[6] = {4u, 4u, 0u, 0u, 0xFFu, 0xFFu};
    if (n != 14u || letter_count(b, n) != 2 || !letter_int(b, n, 1, &lu) || memcmp(b + 8, want4, 6u) != 0) {
        *why = "XROUT: XSLKI other than START-LINK <lu>,,,-1,, (parameter 1 the unit, 4 = 0, -1): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    const int st = mon_xrout_start_link(k, lu, why);
    if (st != 1) return st;
    const uint8_t out[12] = {b[0], (uint8_t)XR_SOK, 0u, 8u, 1u, 2u, 0u, 2u, 2u, 2u, 0u, 1u};
    uint32_t written = 0;
    const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if (w != 1) return w;
    if (written != sizeof out) {
        *why = "XROUT: the XSLKI answer does not fit the letter's buffer: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    return mon_xmsg_route_answer(k);
}

int mon_xrout_start_link(MonXmsg *k, uint16_t lu, const char **why)
{
    static char text[160];
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    if (net->links != 0u) {
        snprintf(text, sizeof text, "XROUT: a second XSLKI (unit %06oB): its answer is not measured", (unsigned)lu);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const MonXmsgNetOps *ops = mon_xmsg_net(k);
    if (!ops || !ops->link_start) {
        snprintf(text, sizeof text, "XROUT: XSLKI on unit %06oB, and no network is attached", (unsigned)lu);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const int st = ops->link_start(ops->ctx, lu, why);
    if (st != 1) return MON_XMSG_NOT_BUILT;
    net->links++;
    return 1;
}

/* XSGIN (82): DEFINE-FRIEND-SYSTEM's first letter 01 52 00 06 FF 04 "D901" (-1 the name); XROUT
 * answered 01 00 00 04 02 02 03 85 (parameter 2 = 901), for a name XSDRN had given.
 * nd-lang probe MONZI on lane 2 (docs/measurements/xrout-held-letter-2026-12-09.md), letters sent
 * with XFSND 023014B as DS-SERVICE-C02 sends 00 52 00 0A FF 08 "SINTRANX":
 *  - the local system's own name (LANEA after DEFINE-LOCAL-SYSTEM 100, DEFINE-REMOTE-NAME
 *    100,LANEA,100): 00 00 00 04 02 02 00 64, the same form, parameter 2 the local number;
 *  - a name XROUT does not know ("SINTRANX"; also "LANEA" before it was defined):
 *    00 02 00 00, status XRUNN and no parameters.
 * Not measured, so stopped by name: the name of a named port (RetroIO's capture answers port and
 * system, RetroIO XroutBufferFormTests XsginForAPortName; lane 2 has not been asked). */
static int serve_gin(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[160];
    char name[NAME_MAX_TEXT + 1u];
    uint32_t len = 0;
    if (letter_count(b, n) != 1 || !letter_name(b, n, name, sizeof name, &len)) {
        *why = "XROUT: XSGIN not of the form -1 name: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    uint16_t number = 0;
    const MonXroutRemote *r = find_remote(k, name, len);
    const char *local = mon_xmsg_name_of(k);
    if (r) {
        number = r->number;
    } else if (local[0] != '\0' && strlen(local) == len && memcmp(local, name, len) == 0) {
        number = mon_xmsg_system_number_of(k);   /* MONZI 2: the local name, the local number */
    } else if (find_name(k, name, len)) {
        snprintf(text, sizeof text, "XROUT: XSGIN %s, the name of a port: not measured", name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    } else {
        return answer(k, b, (uint8_t)XR_UNN, 1);   /* MONZI 3: 00 02 00 00 */
    }
    const uint8_t out[8] = {b[0], (uint8_t)XR_SOK, 0u, 4u, 2u, 2u, (uint8_t)(number >> 8), (uint8_t)number};
    uint32_t written = 0;
    const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if (w != 1) return w;
    if (written != sizeof out) {
        *why = "XROUT: the XSGIN answer does not fit the letter's buffer: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    return mon_xmsg_route_answer(k);
}

/* XSDAT (88): DEFINE-FRIEND-SYSTEM's second letter 01 58 00 08 01 02 00 01 02 02 03 85 (1 the
 * sub-service 1, 2 the system 901); XROUT answered with the letter as sent, byte 1 = 0. LIST-SYSTEMS
 * then showed access *----F for 901. Other sub-services, and a system XSDRN did not name, are not
 * measured. */
static int serve_dat(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[160];
    uint16_t sub = 0, number = 0;
    if (letter_count(b, n) != 2 || !letter_int(b, n, 1, &sub) || !letter_int(b, n, 2, &number) || sub != 1u) {
        *why = "XROUT: XSDAT not of the form 1 = 1, 2 system (DEFINE-FRIEND-SYSTEM's): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    MonXroutRemote *r = NULL;
    for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++)
        if (net->remotes[i].used && net->remotes[i].number == number) r = &net->remotes[i];
    if (!r) {
        snprintf(text, sizeof text, "XROUT: XSDAT for system %u, which XSDRN did not name: not measured", (unsigned)number);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (r->is_friend) {
        snprintf(text, sizeof text, "XROUT: XSDAT for system %u again: not measured", (unsigned)number);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    r->is_friend = 1u;
    return answer(k, b, (uint8_t)XR_SOK, 0);
}

/* XSLET with parameter -2 naming a system XSDRN gave: nd-lang probe MONYQ (section 3) sent
 * 01 41 00 0E FF 05 "*PRBQ" 00 FE 04 "D901" "HI" with XFSND 2014B (XFROU alone); the local XROUT
 * read it and sent it on with XFSND 5014B (XFFWD + XFSEC) to system 901, port word 0: one data
 * frame, frame flags 86h, role E4h, XMCSM the body length, source the program's port, the body
 * unchanged. The program got no answer from the local XROUT.
 * The secure letter (XFROU + XFSEC, XFSND 003014B) goes the same way: the real CONNECT-TO on lane 2
 * sent 00 41 00 11 FF 07 "*TADADM" 00 FE 05 "LANEB" so, and the local XROUT read it and sent it on
 * with XFSND 005014B, A = the remote system, D 0: frame 86/E4, source the program's port, the body
 * unchanged (nd-lang docs/measurements/connect-to-remote-lane2-2026-12-08.md section 5 frame 1). */
static int forward_remote(MonXmsg *k, const MonXroutRemote *r, const char *name, const uint8_t *b, uint32_t n,
                          const char **why)
{
    const MonXmsgNetOps *ops = mon_xmsg_net(k);
    if (!ops || !ops->reachable || ops->reachable(ops->ctx, r->number) != 1) {
        /* No link reaches it. Lane 2 with no link started (nd-lang
         * docs/measurements/xmsg-command-lane2-2026-12-09.md section 5): COS-CONN-TO-E02's secure
         * XSLET to -1 *TADADM, -2 a system XSDRN named came back whole with byte 1 = XRNRO 12
         * (CONNECT-TO: "Remote system SINTRANX not available"; LIST-SYSTEMS: UNAVAIL.), also for
         * LANEB, which had a route via SINTRANX. LIST-SYSTEMS' letter, with parameter 4 = 1, came back
         * with XRNCO 46 for LANEB (status column empty) and XRNRO for the systems with no route. */
        uint16_t p4 = 0;
        int routed = 0;
        const MonXroutNet *net = mon_xmsg_xrout_net(k);
        for (uint32_t i = 0; i < MON_XROUT_ROUTES; i++) {
            if (net->routes[i].used && net->routes[i].system == r->number) routed = 1;
        }
        const int has_p4 = letter_int(b, n, 4, &p4);
        return answer(k, b, (uint8_t)((routed && has_p4) ? XR_NCO : XR_NRO), 0);
    }
    uint16_t from = 0, random = 0;
    if (mon_xmsg_route_from(k, &from, &random) != 1) {
        *why = "XROUT: XSLET to another system from a port that is closed: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    MonXmsgNetSend s;
    memset(&s, 0, sizeof s);
    s.dst_system = r->number;
    s.dst_port = 0u;
    s.src_system = mon_xmsg_system_number_of(k);
    s.src_port = (uint16_t)(((uint32_t)(from + 1u) << 7) | random);
    s.frame_flags = 0x86u;
    s.role = 0xE4u;
    s.secure = 1;      /* XFFWD + XFSEC */
    s.forwarded = 1;
    return mon_xmsg_route_forward(k, &s, why);
}

/* XSDSY with parameter 1 only: XMSG-COMMAND's REMOVE-SYSTEM. Lane 2, system 100, names LANEB 200,
 * SINTRANX 900, RETROIO 901, routes LANEB and RETROIO via SINTRANX, no link (nd-lang
 * docs/measurements/xmsg-command-lane2-2026-12-09.md section 8): REMOVE-SYSTEM,,LANEB looked LANEB up
 * with XSGIN, then sent 01 4A 00 04 01 02 00 C8 and XROUT answered 01 00 00 00, Ok; LIST-ROUTING-INFO
 * then had no row for 200, and the name stayed (DEFINE-REMOTE-NAME,,LANEB,200 then: XRDDF). For a
 * system with no route (SINTRANX, and LANEB a second time) XROUT answered 01 0B 00 00, XRISY 11
 * (RetroIO XroutError.XRISY); the program printed "XMSG Routing/Naming error: Illegal system number
 * parameter". */
static int remove_route(MonXmsg *k, const uint8_t *b, uint16_t system)
{
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    for (uint32_t i = 0; i < MON_XROUT_ROUTES; i++) {
        if (net->routes[i].used && net->routes[i].system == system) {
            memset(&net->routes[i], 0, sizeof net->routes[i]);
            return answer(k, b, (uint8_t)XR_SOK, 1);
        }
    }
    return answer(k, b, (uint8_t)XR_ISY, 1);
}

/* XSDSY (74): XMSG-COMMAND's DEFINE-SYSTEM-ROUTE, answers 100 (XROUT system), 902, 901, sent
 * 01 4A 00 08 01 02 03 86 02 02 03 85 (1 = system 902, 2 = via 901) to the local XROUT; it answered
 * 01 00 00 00 and nothing went on the line (nd-lang xmsg-remote-hdlc-2-2026-12-06.md section 1).
 * 901 was a system XSDRN had named, with its link up; 902 was not named. On lane 2 with no link at
 * all (nd-lang xmsg-command-lane2-2026-12-09.md section 4), DEFINE-SYSTEM-ROUTE,,LANEB,SINTRANX with
 * both named by XSDRN (200 and 900) sent 01 4A 00 08 01 02 00 C8 02 02 03 84 and was answered
 * 01 00 00 00, Ok. So the system may be named or not, and the via system needs a name but no link.
 * Not measured: a via system with no name, a route for this system, a second route for a system
 * through another via system,
 * and what the route then does for a message to that system (nothing reads the table yet). */
static int serve_dsy(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[200];
    uint16_t system = 0, via = 0;
    if (letter_count(b, n) == 1 && letter_int(b, n, 1, &system)) return remove_route(k, b, system);
    if (letter_count(b, n) != 2 || !letter_int(b, n, 1, &system) || !letter_int(b, n, 2, &via)) {
        *why = "XROUT: XSDSY not of the form 1 system, 2 via system (DEFINE-SYSTEM-ROUTE's): not measured";
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutNet *net = mon_xmsg_xrout_net(k);
    const MonXroutRemote *via_r = NULL;
    for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++) {
        if (!net->remotes[i].used) continue;
        if (net->remotes[i].number == via) via_r = &net->remotes[i];
    }
    if (system == mon_xmsg_system_number_of(k) || !via_r) {
        snprintf(text, sizeof text,
                 "XROUT: XSDSY system %u via %u: only a system that is not this one, via a system XSDRN named, "
                 "is measured",
                 (unsigned)system, (unsigned)via);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    MonXroutRoute *room = NULL;
    for (uint32_t i = 0; i < MON_XROUT_ROUTES; i++) {
        /* The same route again: lane 2 (section 8 of the measurement named above), a second
         * DEFINE-SYSTEM-ROUTE,,LANEB,SINTRANX sent the same letter and was answered 01 00 00 00, Ok. */
        if (net->routes[i].used && net->routes[i].system == system && net->routes[i].via == via)
            return answer(k, b, (uint8_t)XR_SOK, 1);
        if (net->routes[i].used && net->routes[i].system == system) {
            snprintf(text, sizeof text, "XROUT: a second XSDSY for system %u: not measured", (unsigned)system);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        if (!net->routes[i].used && !room) room = &net->routes[i];
    }
    if (!room) {
        *why = "XROUT: XSDSY with the route table full: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    room->used = 1u;
    room->system = system;
    room->via = via;
    return answer(k, b, (uint8_t)XR_SOK, 1);
}

/* XSGSY (75, 113B) from a program on this system, "get routing info for system N": parameter 1 N.
 * Measured on lane 2, nd-lang probe MONZK (docs/measurements/xmsg-xsgsy-lane2-2026-12-09.md), the
 * letter 00 4B 00 04 01 02 HH LL sent secure (XFSND 023014B): the answer is the letter's serial, 0,
 * length 16, then four 2-byte parameters - 1 the first system at or above N that XROUT has routing
 * for, 2 the connection type, 3 extra information, 4 network information:
 *   - with no set-up (local system 100): N 0 and 100 gave 100, type 4 (local), 100, 0; N 150 gave
 *     0, 0, 0, 0 (the end);
 *   - after DEFINE-LOCAL-SYSTEM 100, DEFINE-REMOTE-NAME LANEB 200, SINTRANX 900, RETROIO 901 and
 *     DEFINE-SYSTEM-ROUTE LANEB via SINTRANX, no link: N 0 and 100 the local row as above; N 150 and
 *     200 gave 200, type 2 (via a relay), 900 (the via system), 0; N 201, 900, 901, 902 the end. A
 *     system that has only a name (900, 901) has no row.
 * Not measured, so stopped by name: a system a link reaches (a neighbour, type 1), a network server
 * (type 3), hops other than 0, and a letter not of the form 1 = N. The walk here: the local system
 * and the route table (XSDSY), the lowest at or above N. */
static int serve_gsy(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[200];
    uint16_t asked = 0;
    if (letter_count(b, n) != 1 || !letter_int(b, n, 1, &asked)) {
        *why = "XROUT: XSGSY not of the form 1 = a system: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    const uint16_t own = mon_xmsg_system_number_of(k);
    const MonXroutNet *net = mon_xmsg_xrout_net(k);
    const MonXmsgNetOps *ops = mon_xmsg_net(k);
    /* A named system a link reaches now would be a neighbour row (type 1): not measured. */
    if (ops && ops->reachable) {
        for (uint32_t i = 0; i < MON_XROUT_REMOTES; i++) {
            const MonXroutRemote *r = &net->remotes[i];
            if (r->used && r->number != own && r->number >= asked && ops->reachable(ops->ctx, r->number) == 1) {
                snprintf(text, sizeof text,
                         "XROUT: XSGSY from %u with system %u reached by a link: the neighbour row is not measured",
                         (unsigned)asked, (unsigned)r->number);
                *why = text;
                return MON_XMSG_NOT_BUILT;
            }
        }
    }
    uint32_t best = 0x10000u;
    uint16_t type = 0u, extra = 0u;
    if (own >= asked) {
        best = own;
        type = 4u;      /* local: extra = the local number (MONZK) */
        extra = own;
    }
    for (uint32_t i = 0; i < MON_XROUT_ROUTES; i++) {
        const MonXroutRoute *r = &net->routes[i];
        if (!r->used || r->system < asked || r->system >= best) continue;
        best = r->system;
        type = 2u;      /* via a relay: extra = the via system (MONZK) */
        extra = r->via;
    }
    const uint16_t found = (best == 0x10000u) ? 0u : (uint16_t)best;
    const uint8_t out[20] = {b[0], (uint8_t)XR_SOK, 0u, 0x10u,
                             1u, 2u, (uint8_t)(found >> 8), (uint8_t)found,
                             2u, 2u, 0u, (uint8_t)type,
                             3u, 2u, (uint8_t)(extra >> 8), (uint8_t)extra,
                             4u, 2u, 0u, 0u};
    uint32_t written = 0;
    const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if (w != 1) return w;
    if (written != sizeof out) {
        *why = "XROUT: the XSGSY answer does not fit the letter's buffer: not measured";
        return MON_XMSG_NOT_BUILT;
    }
    return mon_xmsg_route_answer(k);
}

/* XSGSY (75, 113B) from another system, "get routing info for system N": parameter 1 the system.
 * The answer (COSMOS Programmer Guide XSGSY; NDInsight SINTRAN/XMSG/DOC/XMSG-API.md 4.3): four
 * integer parameters, 1 the first system at or above N, 2 the connection type (0 unavailable,
 * 1 neighbour, 2 via a relay, 3 via a network server, 4 local), 3 extra information (for local the
 * local system number), 4 network information (hops; WANs in the left byte).
 *
 * Measured, the question about the answering system itself: D100 asked by D102 for system 100
 * (RetroIO src/RetroIO.Protocols.Xmsg/tests/ListRoutingTests.cs, the captured request and response)
 * answered 01 00 00 10 01 02 00 64 02 02 00 04 03 02 00 64 04 02 00 00 in a frame 86/60 whose both
 * address fields are the asker's, XMCSM the request's 0100h: the buffer back, as XROUT answers a
 * letter. A private D100 copy asked sintranx this about 19999, sintranx's own number, while it booted
 * (nd-lang docs/measurements/d100-copy-cosmos-fa-2026-12-09.md, run 0): that is the case built.
 * A system other than this one needs the walk over the routes for "the first at or above N", whose
 * answers for a neighbour or a relay were not measured: it stops by name. */
static int serve_remote_gsy(MonXmsg *k, const uint8_t *b, uint32_t n, uint16_t ssys, uint16_t sport,
                            const char **why)
{
    static char text[200];
    uint16_t asked = 0;
    n = 4u + (((uint32_t)b[2] << 8) | b[3]);
    if (letter_count(b, n) != 1 || !letter_int(b, n, 1, &asked)) {
        snprintf(text, sizeof text, "XROUT: XSGSY from %u:%04X not of the form 1 = a system: not measured",
                 (unsigned)ssys, (unsigned)sport);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const uint16_t own = mon_xmsg_system_number_of(k);
    if (asked != own) {
        snprintf(text, sizeof text,
                 "XROUT: XSGSY from %u:%04X for system %u, not this system (%u): the answer from the routes is "
                 "not measured", (unsigned)ssys, (unsigned)sport, (unsigned)asked, (unsigned)own);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const MonXmsgNetOps *ops = mon_xmsg_net(k);
    if (!ops || !ops->reachable || ops->reachable(ops->ctx, ssys) != 1) {
        snprintf(text, sizeof text, "XROUT: XSGSY from system %u, which no link reaches now: not measured",
                 (unsigned)ssys);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const uint8_t out[20] = {b[0], (uint8_t)XR_SOK, 0u, 0x10u,
                             1u, 2u, (uint8_t)(own >> 8), (uint8_t)own,
                             2u, 2u, 0u, 4u,
                             3u, 2u, (uint8_t)(own >> 8), (uint8_t)own,
                             4u, 2u, 0u, 0u};
    uint32_t written = 0;
    const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if (w != 1) return w;
    if (written != sizeof out) {
        snprintf(text, sizeof text, "XROUT: the XSGSY answer does not fit the letter's buffer from %u:%04X: not measured",
                 (unsigned)ssys, (unsigned)sport);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    MonXmsgNetSend snd;
    memset(&snd, 0, sizeof snd);
    snd.dst_system = ssys;
    snd.dst_port = sport;
    snd.src_system = ssys;   /* both address fields the asker's, as D100 answered */
    snd.src_port = sport;
    snd.frame_flags = 0x86u;
    snd.role = 0x60u;
    snd.forwarded = 1;       /* a refusal of it is not measured: stops by name */
    return mon_xmsg_route_forward(k, &snd, why);
}

/* A letter from another system (port word 0 there pointed at us). Measured on lane 2 (nd-lang
 * xmsg-remote-hdlc-2-2026-12-06.md section 2, probe MONYR holding *PRBQ):
 *  - XSLET -1 *PRBQ "HI" (frame 82/00) and XSLET -1 *PRBQ -2 D100 "HI" (86/E4, D100 the local
 *    system's number in name form): the local XROUT read it and sent it on to the holder with
 *    XFSND 105014B; the holder's XFRCV gave T 2 (XMROU), A the hashed magic of the SENDER on the
 *    other system, X the length, and the bytes as sent, -2 D100 still in them.
 *  - an XSLET whose parameter block ran past the letter's end (01 41 00 08 0F F0 ...) came back to
 *    the sender: frame flags 86h, role 60h, BOTH address fields the sender's, XMCSM the body
 *    length, the body as sent with byte 1 = 06. ND's XMSG-PL-VALUES-L.INCL names status 6 XRMMP
 *    (missing mandatory parameter); that lane 2 meant that is not measured.
 * Everything else stops by name. */
static int serve_remote_letter(MonXmsg *k, const uint8_t *b, uint32_t n, const char **why)
{
    static char text[240];
    /* the sender's magic on the other system, as mon_xmsg_net_letter put it in */
    const uint32_t sender = mon_xmsg_route_sender(k);
    const uint16_t ssys = (uint16_t)(sender >> 16);
    const uint16_t sport = (uint16_t)(sender & 0xFFFFu);
    if (b[1] == XS_GSY) return serve_remote_gsy(k, b, n, ssys, sport, why);
    if (b[1] != XS_LET) {
        snprintf(text, sizeof text, "XROUT: service %03oB in a letter from %u:%04X: not measured", (unsigned)b[1],
                 (unsigned)ssys, (unsigned)sport);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    /* The parameters end where the length field (bytes 2-3) says; what follows is the letter's
     * data ("HI" in MONYR's letters). serve_one has checked the field is within the letter. */
    n = 4u + (((uint32_t)b[2] << 8) | b[3]);
    if (letter_count(b, n) < 0) {
        const MonXmsgNetOps *ops = mon_xmsg_net(k);
        if (!ops || !ops->reachable || ops->reachable(ops->ctx, ssys) != 1) {
            snprintf(text, sizeof text, "XROUT: a broken XSLET from system %u, which no link reaches now: not measured",
                     (unsigned)ssys);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        const uint8_t head[2] = {b[0], (uint8_t)XR_MMP};
        uint32_t written = 0;
        const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, 0u, head, 2u, 0, &written);
        if (w != 1) return w;
        MonXmsgNetSend s;
        memset(&s, 0, sizeof s);
        s.dst_system = ssys;
        s.dst_port = sport;
        s.src_system = ssys;   /* both address fields the sender's, as lane 2 sent it */
        s.src_port = sport;
        s.frame_flags = 0x86u;
        s.role = 0x60u;
        s.forwarded = 1;       /* a refusal of it is not measured: stops by name */
        return mon_xmsg_route_forward(k, &s, why);
    }
    char name[NAME_MAX_TEXT + 1u];
    uint32_t len = 0;
    if (!letter_name(b, n, name, sizeof name, &len) || len == 0u || len > MON_XROUT_NAME_MAX || len > NAME_MAX_TEXT) {
        snprintf(text, sizeof text, "XROUT: an XSLET from %u:%04X with no name or a long one: not measured",
                 (unsigned)ssys, (unsigned)sport);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (letter_has(b, n, -2)) {
        /* -2 the number form D<n> of this system (MONYR, above), or this system's XMSG name: B's
         * XROUT on lane 2 took CONNECT-TO's letter with -2 LANEB, LANEB being B's own name
         * (DEFINE-REMOTE-NAME 200,LANEB,200), and gave it to the holder of *TADADM with
         * XFSND 105014B, the bytes as sent (connect-to-remote-lane2-2026-12-08.md section 5
         * frame 3). */
        char sys_name[NAME_MAX_TEXT + 1u];
        char own[16];
        uint32_t sys_len = 0;
        snprintf(own, sizeof own, "D%u", (unsigned)mon_xmsg_system_number_of(k));
        const char *local = mon_xmsg_name_of(k);
        const int got = letter_string(b, n, -2, sys_name, sizeof sys_name, &sys_len);
        const int by_number = got && sys_len == strlen(own) && memcmp(sys_name, own, sys_len) == 0;
        const int by_name = got && local[0] != '\0' && sys_len == strlen(local) && memcmp(sys_name, local, sys_len) == 0;
        if (!by_number && !by_name) {
            snprintf(text, sizeof text, "XROUT: an XSLET to %s from system %u whose -2 is not %s or %s: not measured",
                     name, (unsigned)ssys, own, local);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
    }
    MonXroutName *held = find_name(k, name, len);
    if (!held) {
        /* Nobody here holds the name. Measured on lane 2 with TADADM stopped on B
         * (connect-to-remote-lane2-2026-12-08.md section 6): B's XROUT read the 21 bytes, put 02
         * (XRUNN) over byte 1 and sent them back with XFSND 004014B (XFFWD), A -1, D -1: frame
         * flags 86h, role 60h, XMCSM 0400h, destination AND source the sender; the program got
         * T 2 (XMROU) with its own address from XFMST. The network sends it with the sender as
         * source (libxmsg xmsg_node_send_commit_forward; BUGS.md M79). */
        const MonXmsgNetOps *ops = mon_xmsg_net(k);
        if (!ops || !ops->reachable || ops->reachable(ops->ctx, ssys) != 1) {
            snprintf(text, sizeof text, "XROUT: an XSLET to %s from system %u, which no link reaches now: not measured",
                     name, (unsigned)ssys);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        const uint8_t head[2] = {b[0], (uint8_t)XR_UNN};
        uint32_t written = 0;
        const int w = mon_xmsg_write(k, MON_XMSG_XROUT_TASK, 0u, head, 2u, 0, &written);
        if (w != 1) return w;
        MonXmsgNetSend s;
        memset(&s, 0, sizeof s);
        s.dst_system = ssys;
        s.dst_port = sport;
        s.src_system = ssys;   /* both address fields the sender's, as lane 2 sent it */
        s.src_port = sport;
        s.frame_flags = 0x86u;
        s.role = 0x60u;
        s.forwarded = 1;
        return mon_xmsg_route_forward(k, &s, why);
    }
    if (held->connection) {
        snprintf(text, sizeof text, "XROUT: an XSLET from system %u to %s, a connection port: not measured",
                 (unsigned)ssys, name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    const int st = mon_xmsg_route_deliver(k, held->port_index, held->random);
    if (st == 0) {
        snprintf(text, sizeof text, "XROUT: an XSLET from system %u to %s, whose holder's port is gone: not measured",
                 (unsigned)ssys, name);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    return st;
}

/* One letter, XROUT's current message. 1 answered, or MON_XMSG_NOT_BUILT and *why. */
static int serve_one(MonXmsg *k, const char **why)
{
    static char text[160];
    uint8_t b[MON_XMSG_MAX_MSG];
    uint32_t n = 0;
    int st = mon_xmsg_read(k, MON_XMSG_XROUT_TASK, b, sizeof b, 0, &n);
    if (st != 1) return st;
    /* A length field that counts the whole letter, the 4-byte header too, in an XSNAM: IDB-XREF's letter
     * (field 36B in a 30-byte letter, sent secure) was answered XRSOK as usual (nd-lang probe MXTA on lane 2),
     * and its XSLET (field 74B in a 60-byte letter, -2 an unknown system) came back whole, XRUKS, as any such
     * XSLET (probe MXTB; xmsg-200b-plan-2026-12-18.md section 7). Any other field past the letter, or that in
     * another service, is not measured. */
    const uint32_t field = (n >= 4u) ? (((uint32_t)b[2] << 8) | b[3]) : 0u;
    const int whole = n >= 4u && (b[1] == XS_NAM || b[1] == XS_LET) && field == n;
    if (n < 4u || (4u + field > n && !whole)) {
        snprintf(text, sizeof text, "XROUT: a letter of %u bytes whose length field says more: XRMTL is not measured",
                 (unsigned)n);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (mon_xmsg_route_out_of_order(k)) {
        *why = "XROUT: a letter after a named port was closed while its program still held a letter "
               "delivered to it: not built"; /* BUGS.md M70 */
        return MON_XMSG_NOT_BUILT;
    }
    if (mon_xmsg_route_remote(k) == 1) return serve_remote_letter(k, b, n, why);
    /* XROUT's own dispatch takes the low byte of word 0 and a code 1-15 as code + 77B (63): XSNUL
     * is also 1, XSGNI also 6. L07 segment 077-S3XROU 002514B-002522B (AND 377; 0 < A < 16 gives
     * A + 77B), then the 33-slot table at 002414B, slot = code - 64 (NDInsight
     * SINTRAN/XMSG/DOC/xrout-functions/105B-XSGNI). Read for letters XROUT serves itself; a
     * letter from another system (above) is not changed. */
    if (b[1] > 0u && b[1] < 16u) b[1] = (uint8_t)(b[1] + 077u);
    if (b[1] == XS_NSP) return serve_nsp(k, b, n, why);
    if (b[1] == XS_DRN) return serve_drn(k, b, n, why);
    if (b[1] == XS_LKI) return serve_lki(k, b, n, why);
    if (b[1] == XS_GIN) return serve_gin(k, b, n, why);
    if (b[1] == XS_DLO) return serve_dlo(k, b, n, why);
    if (b[1] == XS_DAT) return serve_dat(k, b, n, why);
    if (b[1] == XS_DSY) return serve_dsy(k, b, n, why);
    if (b[1] == XS_GSY) return serve_gsy(k, b, n, why);
    if (b[1] == XS_GNI) return serve_gni(k, b, n, why);
    if (b[1] != XS_LET && b[1] != XS_NAM && b[1] != XS_CRS) {
        snprintf(text, sizeof text, "XROUT: service %03oB is not built", (unsigned)b[1]);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    char name[NAME_MAX_TEXT + 1u];
    uint32_t len = 0;
    if (!letter_name(b, n, name, sizeof name, &len)) {
        *why = (b[1] == XS_NAM) ? "XROUT: XSNAM with no name (parameter 1): XRMMP is not measured"
                                : "XROUT: XSLET with no name (parameter 1): XRMMP is not measured";
        return MON_XMSG_NOT_BUILT;
    }
    if (len == 0u || len > MON_XROUT_NAME_MAX || len > NAME_MAX_TEXT) {
        snprintf(text, sizeof text, "XROUT: a name of %u bytes: not measured", (unsigned)len);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    /* Parameter -2 naming this system by its XMSG system name (MonSystem.xmsg_system_name): the letter
     * is routed here like one without it. Measured on lane 2 (nd-lang
     * docs/measurements/tad-login-lane2-2026-12-07.md section 6 steps 2 and 3): CONNECT-TO sent
     * 00 41 00 11 FF 07 "*TADADM" 00 FE 05 "LANE2" with XFSND 003014B (XFROU + XFSEC), LANE2 being the
     * local system's name (DEFINE-LOCAL-SYSTEM 100, DEFINE-REMOTE-NAME 100,LANE2,100), and XROUT gave
     * it to the holder of *TADADM with XFSND 105014B, the bytes as sent. The number form D100 is not
     * this case: it was refused XRUKS (below). */
    int own_system = 0;
    if (b[1] == XS_LET && letter_has(b, n, -2)) {
        char own_name[NAME_MAX_TEXT + 1u];
        uint32_t own_len = 0;
        const char *local = mon_xmsg_name_of(k);
        own_system = local[0] != '\0' && letter_string(b, n, -2, own_name, sizeof own_name, &own_len)
                     && own_len == strlen(local) && memcmp(own_name, local, own_len) == 0;
    }
    if (b[1] == XS_LET && !own_system && letter_has(b, n, -2)) {
        /* Parameter -2, a remote system name. sintranx has no remote systems. Measured on lane 2
         * (nd-lang docs/measurements/xmsg-chat-chain-lane2-2026-12-06.md, the real CHATSV after
         * CHAT-MON START-TRUNK 102 and 103): letters to -1 CHAT-TRUNK, -2 D102, D100 and D103, sent
         * with XFROU alone, came back to the sending port whole, type XMROU, byte 1 = XRUKS, also
         * when the sender held the name. Lane 2 is system 100, so D100 names the local number and
         * was refused all the same. A secure one (XFROU + XFSEC, T 003014B), the letter of the real
         * COS-CONN-TO-E02 at C-T: CONNECT-TO NOSUCH, came back the same way: nd-lang probe MONMS on
         * lane 2 (docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 4), XFRCV T 2,
         * X 26B, the 22 bytes as sent with byte 1 = XRUKS. */
        char sys_name[NAME_MAX_TEXT + 1u];
        uint32_t sys_len = 0;
        if (letter_string(b, n, -2, sys_name, sizeof sys_name, &sys_len) && sys_len <= NAME_MAX_TEXT) {
            const MonXroutRemote *r = find_remote(k, sys_name, sys_len);
            if (r) return forward_remote(k, r, name, b, n, why);
        }
        st = answer(k, b, (uint8_t)XR_UKS, 0);
        if (st == MON_XMSG_NOT_BUILT) {
            snprintf(text, sizeof text,
                     "XROUT: the port that sent the XSLET letter to %s on a remote system is closed: not measured", name);
            *why = text;
        }
        return st;
    }
    if (b[1] == XS_NAM) return serve_name(k, b, name, len, 0, 0u, why);
    if (b[1] == XS_CRS) {
        /* XSCRS, the letter of XMP-500-B02 XMPOPCN (nd-lang OCHATSV: -1 *CHAT, 2: 16, 3: 1):
         * answered as XSNAM, XRSOK or XRDDF (nd-lang probe MONYB E, L on lane 2).
         * Without parameter 2, with no parameter 3 or with parameter 3 = 1 (the form of COS-XFTRA-E02
         * and VISI-SERVER-A05): XRSOK, and the name takes no letter - a connection port with no
         * seat, so each non-secure XSLET comes back XRBUS (nd-lang probes MXRA, MXRF, MXRG, MXRH,
         * MXRI on lane 2, docs/measurements/xmsg-round5-lane2-2026-12-14.md section 1); parameter 2 = 0
         * with no parameter 3 likewise (MXRP, MXRQ, section 6).
         * Parameter 3 other than 1 stops by name. */
        uint16_t seats = 0, p3 = 0;
        const int has_p2 = letter_int(b, n, 2, &seats);
        const int has_p3 = letter_int(b, n, 3, &p3);
        if (!has_p2 && (!has_p3 || p3 == 1u)) return serve_name(k, b, name, len, 1, 0u, why);
        /* Parameter 2 = 0 with no parameter 3 (WP-PRINT's letter to "client"): the same as no
         * parameter 2, XRSOK and a connection port with no seat; an XSLET to it came back XRBUS
         * (nd-lang probes MXRP, MXRQ on lane 2, xmsg-round5-lane2-2026-12-14.md section 6). */
        if (has_p2 && seats == 0u && !has_p3) return serve_name(k, b, name, len, 1, 0u, why);
        /* Parameter 2 = the seats with no parameter 3 (NOTIS-DS DSBS: 2 for *BASERVER; DSDS: 25 for
         * *DSSERVER): XRSOK, and the name takes that many letters, the rest come back XRBUS - as with
         * parameter 3 = 1. nd-lang probes MXSA (2 seats: two letters taken, the third to ninth back
         * XRBUS) and MXSB (25 seats: nine of nine taken) on lane 2, 2026-12-18
         * (xmsg-200b-plan-2026-12-18.md section 5). Round 4's MXRG *XFTI (16 seats) had its one letter
         * come back with byte 1 as sent; that run is not explained (BUGS.md M163). */
        if (has_p2 && !has_p3) return serve_name(k, b, name, len, 1, seats, why);
        if (!has_p2 || p3 != 1u) {
            snprintf(text, sizeof text, "XROUT: XSCRS %s with parameter 3 = %u%s: not measured", name, (unsigned)p3,
                     has_p2 ? "" : " and no parameter 2");
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        return serve_name(k, b, name, len, 1, seats, why);
    }
    MonXroutName *held = find_name(k, name, len);
    if (held && held->connection) {
        /* a letter to a connection port takes a seat (COSMOS Programmer Guide ND-60.164.3 section
         * 3.3; nd-lang probe MONYC L, M, S on lane 2 with one seat: the first letter reached the
         * port, the second did not). With none left the letter comes back to the sender, not
         * secure and still returned, in the same element, type XMROU, whole, byte 1 = XRBUS
         * (MONYC S, b). A secure one with no seat left was not measured. */
        if (held->seats == 0u) {
            if (mon_xmsg_route_secure(k) != 0) {
                snprintf(text, sizeof text,
                         "XROUT: a secure XSLET to the connection port %s with no seat left: not measured", name);
                *why = text;
                return MON_XMSG_NOT_BUILT;
            }
            st = answer(k, b, (uint8_t)XR_BUS, 0);
            if (st == MON_XMSG_NOT_BUILT) {
                snprintf(text, sizeof text,
                         "XROUT: the port that sent the XSLET letter to %s (no seat left) is closed: not measured", name);
                *why = text;
            }
            return st;
        }
    }
    if (held) {   /* MONXT T: on the holder's port as sent, nothing back to the sender (XSCRS: MONYB S) */
        const int st = mon_xmsg_route_deliver(k, held->port_index, held->random);
        if (st == 0) {
            snprintf(text, sizeof text, "XROUT: XSLET to %s, whose holder's port is gone: not measured", name);
            *why = text;
            return MON_XMSG_NOT_BUILT;
        }
        if (st == 1 && held->connection) held->seats--;
        return st;
    }
    /* A name nobody holds, as *UEXPM was on lane 2: the letter comes back XRUNN, secure or not. Not
     * secure (XFROU alone, XFSND 002014B): nd-lang probe MXRO on lane 2 with an XFRCV that waits
     * (docs/measurements/xmsg-round5-lane2-2026-12-14.md section 5): *CHAT and NFS-FSTAD-A00's
     * *TADADM letter each came back XMROU, whole, byte 1 = 2; a guest MON trace of NFS-FSTAD-A00 shows
     * XROUT itself reading the letter, writing byte 1 = 2 and sending it back (XFSND 004014B). Probe
     * MONXS's "does not come back" was a no-wait XFRCV made before XROUT had run. */
    st = answer(k, b, (uint8_t)XR_UNN, 0);
    if (st == MON_XMSG_NOT_BUILT) {
        snprintf(text, sizeof text, "XROUT: the port that sent the XSLET letter to %s is closed: the return is not measured",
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
        if (done != 1) {
            /* a stop always says why: a reason the kernel gave (mon_xmsg_why) when XROUT's own is empty */
            if ((*why == NULL || (*why)[0] == '\0') && mon_xmsg_why(k)[0] != '\0') *why = mon_xmsg_why(k);
            if (*why == NULL || (*why)[0] == '\0') *why = "XROUT: a letter it could not serve, for a reason not recorded";
            return (done == MON_XMSG_NOT_BUILT) ? done : MON_XMSG_NOT_BUILT;
        }
    }
}
