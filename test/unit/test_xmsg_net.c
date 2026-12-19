/*
 * test_xmsg_net.c - the XMSG kernel's network side (mon_xmsg_net.h; BUGS.md M79).
 *
 * Part 1: one ndmonlib kernel as system 100 against a bare libxmsg node as system 901, the set-up
 * of nd-lang probe MONYQ on lane 2 (docs/measurements/xmsg-remote-hdlc-2026-12-06.md there): the
 * XROUT letters of DEF-REMOTE, START-LINK and DEFINE-FRIEND-SYSTEM and their replies byte for
 * byte, the sub-header of each XFSND option and of a forwarded XSLET letter, a secure message
 * refused XEIMA coming back as XMTRE, and a frame from the other side received as XMTNO.
 * Part 2: two ndmonlib kernels joined by an in-memory byte pipe: a message from a port on system
 * 100 reaches a port on system 901, and the answer comes back.
 * Part 3: the real CONNECT-TO's letter to *TADADM on another system and TADADM's answers, with the
 * bytes of nd-lang docs/measurements/connect-to-remote-lane2-2026-12-08.md (two linked lane-2
 * SINTRANs, A = 100 LANEA, B = 200 LANEB).
 * Part 4: a 1032-byte message to and from another system, sent as a first fragment and a
 * continuation; what goes out equals the real file server's two frames (xmsg_long_message_capture.h).
 * Part 7: a full send window: messages wait and go, in order, when the peer acknowledges.
 */
#include "mon_xmsg_net.h"
#include "mon_session.h"
#include "libxmsg/xmsg.h"
#include "xmsg_long_message_capture.h"
#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)

enum { CLIENT = 11, SERVER = 22, LU = 01360 };

static uint16_t test_atim2(void)
{
    return 4711u;
}

/* ---- a byte pipe one way ---- */
typedef struct Pipe {
    uint8_t buf[1u << 16];
    size_t len;
} Pipe;

static int pipe_write(void *ctx, const uint8_t *bytes, size_t len)
{
    Pipe *p = ctx;
    if (p->len + len > sizeof p->buf) return 0;
    memcpy(p->buf + p->len, bytes, len);
    p->len += len;
    return (int)len;
}

/* ---- frames system 100 sent, decoded ---- */
typedef struct Seen {
    int hdr_count;               /* every I frame: its SINTRAN subtype and Flags1, in order */
    uint8_t hdr_subtype[64];
    uint16_t hdr_flags1[64];
    int count;
    XmsgSubhdr sub[16];
    uint8_t body[16][64];
    size_t body_len[16];
    uint16_t length_word[16];
    int raw_count;               /* every I frame's datagram as sent, in order (the first 8) */
    uint8_t raw[8][640];
    size_t raw_len[8];
} Seen;

static byte_frame_rx seen_rx;
static uint8_t seen_rx_buf[XMSG_LAPB_N1 + 4];

static void note_frames_rx(byte_frame_rx *rx, Seen *s, const uint8_t *bytes, size_t len)
{
    size_t off = 0;
    while (off < len) {
        size_t used = 0;
        const byte_frame_rx_status st = byte_frame_rx_feed(rx, bytes + off, len - off, &used);
        off += used;
        if (st != BYTE_FRAME_RX_FRAME) continue;
        size_t flen = 0;
        const uint8_t *f = byte_frame_rx_frame(rx, &flen);
        if (!f || flen < 2u + SINTRAN_HDR_SIZE || (f[1] & 1u) != 0u) continue;   /* I frames only */
        XmsgDatagram dg;
        if (xmsg_dg_parse(f + 2, flen - 2u, &dg) != XMSG_OK) continue;
        if (s->raw_count < 8 && flen - 2u <= sizeof s->raw[0]) {
            memcpy(s->raw[s->raw_count], f + 2, flen - 2u);
            s->raw_len[s->raw_count] = flen - 2u;
            s->raw_count++;
        }
        if (s->hdr_count < 64) {
            s->hdr_subtype[s->hdr_count] = dg.hdr.subtype;
            s->hdr_flags1[s->hdr_count] = dg.hdr.flags1;
            s->hdr_count++;
        }
        if (!dg.has_subhdr || s->count >= 16) continue;
        s->sub[s->count] = dg.sub;
        s->body_len[s->count] = dg.body_len < 64u ? dg.body_len : 64u;
        memcpy(s->body[s->count], dg.body, s->body_len[s->count]);
        s->length_word[s->count] = (uint16_t)((f[12] << 8) | f[13]);   /* the header length word, frame offset 12 */
        s->count++;
    }
}

static void note_frames(Seen *s, const uint8_t *bytes, size_t len)
{
    note_frames_rx(&seen_rx, s, bytes, len);
}

/* ---- the far end of part 1: a bare libxmsg node, system 901, one session ---- */
static XmsgNode peer;
static Pipe to_a, to_peer;
static XmsgSession peer_session;
static uint8_t peer_got[1200];
static size_t peer_got_len;
static int peer_got_count;
static XmsgSubhdr peer_got_sub;
static uint8_t peer_first[32];   /* the first body byte of each message, in the order received */
static int hold_to_peer;         /* part 7: bytes for the peer are kept back (no acknowledgement) */

static void peer_datagram(XmsgSession *s, const XmsgDatagram *dg, uint32_t now_ms)
{
    (void)s;
    (void)now_ms;
    if (peer_got_count < (int)sizeof peer_first && dg->body_len > 0u) peer_first[peer_got_count] = dg->body[0];
    peer_got_sub = dg->sub;
    peer_got_len = dg->body_len < sizeof peer_got ? dg->body_len : sizeof peer_got;
    memcpy(peer_got, dg->body, peer_got_len);
    peer_got_count++;
}

static const XmsgSessionOps peer_ops = {peer_datagram, NULL, NULL, NULL, NULL, NULL};

static MonXmsgNet *net_a;
static MonXmsg *k_a;
static Seen seen_a;
static uint32_t now_ms;
static int net_status;
static const char *net_why;

/* Move bytes both ways until both pipes are empty. */
static void pump_peer(void)
{
    for (int round = 0; round < 50 && (to_a.len || (to_peer.len && !hold_to_peer)); round++) {
        if (to_peer.len && !hold_to_peer) {
            uint8_t tmp[sizeof to_peer.buf];
            const size_t n = to_peer.len;
            memcpy(tmp, to_peer.buf, n);
            to_peer.len = 0;
            note_frames(&seen_a, tmp, n);
            (void)xmsg_node_feed(&peer, tmp, n, now_ms);
        }
        if (to_a.len) {
            uint8_t tmp[sizeof to_a.buf];
            const size_t n = to_a.len;
            memcpy(tmp, to_a.buf, n);
            to_a.len = 0;
            const int st = mon_xmsg_net_input(net_a, LU, tmp, n, now_ms, &net_why);
            if (st != 1) net_status = st;
        }
    }
}

static void pass_time_peer(uint32_t ms)
{
    const uint32_t end = now_ms + ms;
    while (now_ms < end) {
        now_ms += 50u;
        (void)xmsg_node_tick(&peer, now_ms);
        const int st = mon_xmsg_net_tick(net_a, now_ms, &net_why);
        if (st != 1) net_status = st;
        pump_peer();
    }
}

/* A letter from the task's port to XROUT; XROUT serves it. Returns mon_xrout_serve's answer. The
 * buffer is the letter's own size, as probes MONYQ and MONYR reserved it (XFGET 20, 14): XMCSM, the
 * buffer size, then equals the length, as measured there. */
static int letter(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *b, uint32_t n, uint32_t options,
                  const char **why)
{
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k, task, n, &msg) == 1);
    CHECK(mon_xmsg_write(k, task, 0u, b, n, 0, &written) == 1);
    CHECK(mon_xmsg_send_xrout(k, task, options, port) == 1);
    return mon_xrout_serve(k, why);
}

/* letter() in a buffer of size bytes (LIST-SYSTEMS' XSGNI letters: the answer is longer than the
 * letter, so the buffer must hold it). */
static int letter_sized(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *b, uint32_t n, uint32_t size,
                        uint32_t options, const char **why)
{
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k, task, size, &msg) == 1);
    CHECK(mon_xmsg_write(k, task, 0u, b, n, 0, &written) == 1);
    CHECK(mon_xmsg_send_xrout(k, task, options, port) == 1);
    return mon_xrout_serve(k, why);
}

/* XROUT's answer on the port: 1 when it is there, type XMROU, with exactly the bytes want. */
static int answer_is(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *want, uint32_t n)
{
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    if (mon_xmsg_receive(k, task, 0u, port, &r) != MON_XM_ROU) return 0;
    uint8_t got[64];
    uint32_t len = 0;
    const int ok = mon_xmsg_read(k, task, got, sizeof got, 0, &len) == 1 && len == n && memcmp(got, want, n) == 0;
    (void)mon_xmsg_release(k, task);
    return ok;
}

/* A message of the text's bytes from the task's port to magic with options, in a buffer of that
 * size (MONYQ: XFGET 6 for its 6-byte messages). */
static int send_bytes(MonXmsg *k, MonXmsgTask task, uint16_t port, uint32_t magic, uint32_t options,
                      const char *text)
{
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k, task, (uint32_t)strlen(text), &msg) == 1);
    CHECK(mon_xmsg_write(k, task, 0u, (const uint8_t *)text, (uint32_t)strlen(text), 0, &written) == 1);
    return mon_xmsg_send(k, task, options, magic, port);
}

static void test_against_capture_node(void)
{
    const char *why = "";
    k_a = mon_xmsg_start(100u, test_atim2);
    CHECK(k_a != NULL);
    net_a = mon_xmsg_net_create(k_a);
    CHECK(net_a != NULL);
    const MonXmsgLinkIo io = {&to_peer, pipe_write};
    CHECK(mon_xmsg_net_link_add(net_a, LU, &io) == 1);
    CHECK(byte_frame_rx_init(&seen_rx, seen_rx_buf, sizeof seen_rx_buf, true) == 0);

    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, 901u);
    cfg.own_system = 901u;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);
    ports.transport.ctx = &to_a;
    ports.transport.write = pipe_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    CHECK(xmsg_node_init(&peer, &cfg, &ports, &cb) == XMSG_OK);

    uint16_t port = 0;
    CHECK(mon_xmsg_open(k_a, CLIENT, &port) == 1);
    uint32_t my_magic = 0;
    CHECK(mon_xmsg_p2m(k_a, CLIENT, port, &my_magic) == 1);

    /* DEFINE-LOCAL-SYSTEM 100 on system 100 (nd-lang docs/measurements/xmsg-command-lane2-2026-12-09.md
     * section 2): XMSG-COMMAND sent XSDLO 01 53 00 08 01 02 00 64 02 02 00 00 (parameter 1 the number,
     * parameter 2 zero), XROUT answered 01 00 00 00 and the program printed Ok. Another number than the
     * system's own (900, section 4) was answered 01 1A 00 00, XRSYD. */
    const uint8_t dlo[] = {0x01, 0x53, 0x00, 0x08, 0x01, 0x02, 0x00, 0x64, 0x02, 0x02, 0x00, 0x00};
    CHECK(letter(k_a, CLIENT, port, dlo, sizeof dlo, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t dlo_reply[] = {0x01, 0x00, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, dlo_reply, sizeof dlo_reply));
    const uint8_t dlo_other[] = {0x01, 0x53, 0x00, 0x08, 0x01, 0x02, 0x03, 0x84, 0x02, 0x02, 0x00, 0x00};
    CHECK(letter(k_a, CLIENT, port, dlo_other, sizeof dlo_other, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t dlo_other_reply[] = {0x01, 0x1A, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, dlo_other_reply, sizeof dlo_other_reply));
    /* XSDLO with number 0 (L07 077-S3XROU, XSDLO handler 011444: 011455 calls 010260, which makes the
     * 16-bit number, and 011456-011457 JAF 2 / LDA ,B -171 take the local system number for a 0) is
     * compared as the local number and answered 0. */
    const uint8_t dlo_zero[] = {0x01, 0x53, 0x00, 0x08, 0x01, 0x02, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00};
    CHECK(letter(k_a, CLIENT, port, dlo_zero, sizeof dlo_zero, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, dlo_reply, sizeof dlo_reply));

    /* XSDRN from a program that has not given XFPRV: lane 2 answered XRPRV 10 (nd-lang probe MONZL,
     * docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 1; XROUT's XFM2P of the port
     * gave T 1). XROUT checks before it reads a parameter (L07 077-S3XROU 005707, routine 020156). */
    const uint8_t drn_priv[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '6', 0x02, 0x02, 0x03, 0x8A};
    CHECK(letter(k_a, CLIENT, port, drn_priv, sizeof drn_priv, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t drn_prv[] = {0x01, 0x0A, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, drn_prv, sizeof drn_prv));
    CHECK(mon_xmsg_port_privileged(k_a, port) == 0);
    /* XMSG-COMMAND gives XFPRV first (lane 2 MON trace): the client does the same from here on. */
    CHECK(mon_xmsg_set_privileged(k_a, CLIENT, 1) == 1);
    CHECK(mon_xmsg_port_privileged(k_a, port) == 1);

    /* DEFINE-SYSTEM-ROUTE,,LANEB,SINTRANX with both named and no link (section 4): 200 via 900 is
     * answered 01 00 00 00. Here 907 via 906, both named first; the routes are dropped after. */
    const uint8_t drn906[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '6', 0x02, 0x02, 0x03, 0x8A};
    CHECK(letter(k_a, CLIENT, port, drn906, sizeof drn906, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, dlo_reply, sizeof dlo_reply));
    const uint8_t drn907[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '7', 0x02, 0x02, 0x03, 0x8B};
    CHECK(letter(k_a, CLIENT, port, drn907, sizeof drn907, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, dlo_reply, sizeof dlo_reply));
    const uint8_t dsy_named[] = {0x01, 0x4A, 0x00, 0x08, 0x01, 0x02, 0x03, 0x8B, 0x02, 0x02, 0x03, 0x8A};
    CHECK(letter(k_a, CLIENT, port, dsy_named, sizeof dsy_named, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, dlo_reply, sizeof dlo_reply));
    {
        MonXroutNet *xn0 = mon_xmsg_xrout_net(k_a);
        CHECK(xn0->routes[0].used && xn0->routes[0].system == 907u && xn0->routes[0].via == 906u);
    }
    /* LIST-SYSTEMS' walk (section 5): the names XSDRN gave are XSGNI rows with port word 1. */
    const uint8_t gni_a[] = {0x00, 0x45, 0x00, 0x06, 0x01, 0x04, 0x00, 0x64, 0x00, 0x02};
    CHECK(letter_sized(k_a, CLIENT, port, gni_a, sizeof gni_a, 32u, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t gni_a_reply[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x04, 0x03, 0x8A, 0x00, 0x01, 0xFE, 0x04, 'D', '9', '0', '6'};
    CHECK(answer_is(k_a, CLIENT, port, gni_a_reply, sizeof gni_a_reply));
    const uint8_t gni_b[] = {0x00, 0x45, 0x00, 0x06, 0x01, 0x04, 0x03, 0x8A, 0x00, 0x02};
    CHECK(letter_sized(k_a, CLIENT, port, gni_b, sizeof gni_b, 32u, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t gni_b_reply[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x04, 0x03, 0x8B, 0x00, 0x01, 0xFE, 0x04, 'D', '9', '0', '7'};
    CHECK(answer_is(k_a, CLIENT, port, gni_b_reply, sizeof gni_b_reply));
    /* COS-CONN-TO-E02's letter to *TADADM on a named system no link reaches (section 5): returned
     * whole, byte 1 XRNRO 0Ch; LIST-SYSTEMS' form with parameter 4 = 1, for a system with a route:
     * XRNCO 2Eh. */
    uint8_t tad[] = {0x00, 0x41, 0x00, 0x14, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A', 'D', 'M', 0x00,
                     0xFE, 0x04, 'D', '9', '0', '7', 0x04, 0x02, 0x00, 0x01};
    tad[3] = 0x10;
    CHECK(letter(k_a, CLIENT, port, tad, 20u, MON_XF_OPT_SEC, &why) == 1);   /* no parameter 4 */
    tad[1] = 0x0C;
    CHECK(answer_is(k_a, CLIENT, port, tad, 20u));
    tad[1] = 0x41; tad[3] = 0x14;
    CHECK(letter(k_a, CLIENT, port, tad, sizeof tad, MON_XF_OPT_SEC, &why) == 1);
    tad[1] = 0x2E;
    CHECK(answer_is(k_a, CLIENT, port, tad, sizeof tad));
    {
        MonXroutNet *xn1 = mon_xmsg_xrout_net(k_a);
        memset(xn1->routes, 0, sizeof xn1->routes);
    }

    /* DEF-REMOTE,,D901 901 */
    const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '1', 0x02, 0x02, 0x03, 0x85};
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t drn_reply[] = {0x01, 0x00, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    CHECK(to_peer.len == 0u);   /* nothing on the line */
    /* XSDRN with a name only takes it away; an unknown name is answered status 2 (XRUNN), no
     * parameter at all status 6 (XRMMP): L07 077-S3XROU 005722-005777, 020246-020261, 006000-006004. */
    const uint8_t drn_away[] = {0x01, 0x49, 0x00, 0x06, 0xFF, 0x04, 'D', '9', '0', '9'};
    CHECK(letter(k_a, CLIENT, port, drn_away, sizeof drn_away, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t drn_unn[] = {0x01, 0x02, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, drn_unn, sizeof drn_unn));
    const uint8_t drn_none[] = {0x01, 0x49, 0x00, 0x00};
    CHECK(letter(k_a, CLIENT, port, drn_none, sizeof drn_none, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t drn_mmp[] = {0x01, 0x06, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, drn_mmp, sizeof drn_mmp));
    /* A defined name taken away, with no link and no route (lane 2, probe MONZM after XFPRV, section 2
     * of the same file): XSDRN "LANEB" 00 00, then XSGIN "LANEB" 00 02 (XRUNN), XSDRN "LANEB" again
     * 00 02, and DEFINE-REMOTE-NAME,,LANEB,200 Ok once more. Here D901, then D902 for 901 as a second
     * name before it is taken away: D902 keeps key 901/2 and D901, given again, takes 901/1, the lowest
     * free (L07 077-S3XROU 005741-005756). */
    const uint8_t drn902[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '2', 0x02, 0x02, 0x03, 0x85};
    CHECK(letter(k_a, CLIENT, port, drn902, sizeof drn902, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    const uint8_t drn_away901[] = {0x01, 0x49, 0x00, 0x06, 0xFF, 0x04, 'D', '9', '0', '1'};
    CHECK(letter(k_a, CLIENT, port, drn_away901, sizeof drn_away901, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    const uint8_t gin901[] = {0x01, 0x52, 0x00, 0x06, 0xFF, 0x04, 'D', '9', '0', '1'};
    CHECK(letter(k_a, CLIENT, port, gin901, sizeof gin901, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_unn, sizeof drn_unn));
    CHECK(letter(k_a, CLIENT, port, drn_away901, sizeof drn_away901, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_unn, sizeof drn_unn));
    const uint8_t gni901[] = {0x00, 0x45, 0x00, 0x06, 0x01, 0x04, 0x03, 0x85, 0x00, 0x00};
    CHECK(letter_sized(k_a, CLIENT, port, gni901, sizeof gni901, 32u, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t gni902_reply[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x04, 0x03, 0x85, 0x00, 0x02, 0xFE, 0x04, 'D', '9', '0', '2'};
    CHECK(answer_is(k_a, CLIENT, port, gni902_reply, sizeof gni902_reply));
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    CHECK(letter_sized(k_a, CLIENT, port, gni901, sizeof gni901, 32u, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t gni901_reply[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x04, 0x03, 0x85, 0x00, 0x01, 0xFE, 0x04, 'D', '9', '0', '1'};
    CHECK(answer_is(k_a, CLIENT, port, gni901_reply, sizeof gni901_reply));
    CHECK(to_peer.len == 0u);   /* nothing on the line */

    /* START-LINK,1360,,,-1,, */
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(k_a, CLIENT, port, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t lki_reply[] = {0x01, 0x00, 0x00, 0x08, 0x01, 0x02, 0x00, 0x02, 0x02, 0x02, 0x00, 0x01};
    CHECK(answer_is(k_a, CLIENT, port, lki_reply, sizeof lki_reply));
    CHECK(to_peer.len > 0u);    /* SABM */
    pump_peer();
    pass_time_peer(1000u);
    CHECK(mon_xmsg_net_link_ready(net_a, LU) == 1);
    CHECK(net_status == 0);

    /* DEFINE-FRIEND-SYSTEM, System? D901 */
    const uint8_t gin[] = {0x01, 0x52, 0x00, 0x06, 0xFF, 0x04, 'D', '9', '0', '1'};
    CHECK(letter(k_a, CLIENT, port, gin, sizeof gin, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t gin_reply[] = {0x01, 0x00, 0x00, 0x04, 0x02, 0x02, 0x03, 0x85};
    CHECK(answer_is(k_a, CLIENT, port, gin_reply, sizeof gin_reply));
    const uint8_t dat[] = {0x01, 0x58, 0x00, 0x08, 0x01, 0x02, 0x00, 0x01, 0x02, 0x02, 0x03, 0x85};
    CHECK(letter(k_a, CLIENT, port, dat, sizeof dat, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t dat_reply[] = {0x01, 0x00, 0x00, 0x08, 0x01, 0x02, 0x00, 0x01, 0x02, 0x02, 0x03, 0x85};
    CHECK(answer_is(k_a, CLIENT, port, dat_reply, sizeof dat_reply));

    /* DEFINE-SYSTEM-ROUTE 100, 902, 901 (xmsg-remote-hdlc-2 section 1): XSDSY to the local XROUT,
     * answered 01 00 00 00, nothing on the line. */
    const size_t line_before = to_peer.len;
    const uint8_t dsy[] = {0x01, 0x4A, 0x00, 0x08, 0x01, 0x02, 0x03, 0x86, 0x02, 0x02, 0x03, 0x85};
    CHECK(letter(k_a, CLIENT, port, dsy, sizeof dsy, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    CHECK(to_peer.len == line_before);
    const MonXroutNet *xn = mon_xmsg_xrout_net(k_a);
    CHECK(xn->routes[0].used && xn->routes[0].system == 902u && xn->routes[0].via == 901u);
    /* the same route again: answered Ok (lane 2, nd-lang xmsg-command-lane2-2026-12-09.md section 8) */
    CHECK(letter(k_a, CLIENT, port, dsy, sizeof dsy, MON_XF_OPT_SEC, &why) == 1);
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
    /* a second route for 902 through another system: not measured */
    const uint8_t dsy_other[] = {0x01, 0x4A, 0x00, 0x08, 0x01, 0x02, 0x03, 0x86, 0x02, 0x02, 0x03, 0x87};
    CHECK(letter(k_a, CLIENT, port, dsy_other, sizeof dsy_other, MON_XF_OPT_SEC, &why) == MON_XMSG_NOT_BUILT);
    CHECK(mon_xmsg_route_discard(k_a) == 1);
    /* a via system XSDRN did not name: not measured */
    const uint8_t dsy2[] = {0x01, 0x4A, 0x00, 0x08, 0x01, 0x02, 0x03, 0x87, 0x02, 0x02, 0x03, 0x88};
    CHECK(letter(k_a, CLIENT, port, dsy2, sizeof dsy2, MON_XF_OPT_SEC, &why) == MON_XMSG_NOT_BUILT);
    CHECK(strstr(why, "XSDSY") != NULL);
    CHECK(mon_xmsg_route_discard(k_a) == 1);

    /* The far end's session, its port word minted by libxmsg (00DDh in the MONYQ run). */
    memset(&peer_session, 0, sizeof peer_session);
    peer_session.ops = &peer_ops;
    peer_session.peer_node = 100u;
    peer_session.any_peer_port = true;   /* the returned letter comes from its own port word */
    CHECK(xmsg_node_attach(&peer, &peer_session) == XMSG_OK);
    const uint16_t far_port = peer_session.local_port;
    const uint32_t far = (901u << 16) | far_port;

    /* An idle link sends nothing (xmsg-remote-hdlc-2 section 5: 634 s idle in boot 2). */
    const int hdrs_idle = seen_a.hdr_count;
    pass_time_peer(10000u);
    CHECK(seen_a.hdr_count == hdrs_idle);
    CHECK(net_status == 0);

    /* The first message for 901: SINTRAN sends a reachability request of its own first
     * (subtype 19h, Flags1 FFFF), then after the reply the data at Flags1 0000 (section 5). The
     * call answers at once. The four XFSND forms (MONYQ section 3) follow: 82 and the role per
     * option, XMCSM the length. */
    const uint32_t opts[4] = {0u, MON_XF_OPT_SEC, MON_XF_OPT_HIP, MON_XF_OPT_SEC | MON_XF_OPT_HIP};
    const uint8_t roles[4] = {0x00, 0x84, 0x10, 0x94};
    const char *texts[4] = {"SND000", "SND010", "SND200", "SND210"};
    for (int i = 0; i < 4; i++) {
        const int before = seen_a.count;
        CHECK(send_bytes(k_a, CLIENT, port, far, opts[i], texts[i]) == 1);
        pump_peer();
        pass_time_peer(100u);
        CHECK(seen_a.count == before + 1);
        if (seen_a.count != before + 1) continue;
        const XmsgSubhdr *s = &seen_a.sub[before];
        CHECK(s->frame_flags == 0x82u);
        CHECK(s->role == roles[i]);
        CHECK(s->dst_system == 901u && s->dst_port == far_port);
        CHECK(s->src_system == 100u && s->src_port == (uint16_t)my_magic);
        CHECK(s->xmcsm == 6u);
        CHECK(seen_a.length_word[before] == 6u);
        CHECK(seen_a.body_len[before] == 6u && memcmp(seen_a.body[before], texts[i], 6u) == 0);
        CHECK(peer_got_count == i + 1 && peer_got_len == 6u && memcmp(peer_got, texts[i], 6u) == 0);
        if (i == 0) {
            CHECK(seen_a.hdr_count == hdrs_idle + 2);
            CHECK(seen_a.hdr_subtype[hdrs_idle] == 0x19u && seen_a.hdr_flags1[hdrs_idle] == 0xFFFFu);
            CHECK(seen_a.hdr_subtype[hdrs_idle + 1] == 0x0Eu && seen_a.hdr_flags1[hdrs_idle + 1] == 0x0000u);
        }
    }
    CHECK(net_status == 0);

    /* The other XFSND options of section 6, to 901:far: XFTCM, XFWTF and XFWAK give role 00h,
     * XFBNC 08h; XFFWD alone gives XENIM (-5) and sends nothing. */
    const uint32_t opts2[4] = {MON_XF_OPT_TCM, MON_XF_OPT_BNC, MON_XF_OPT_WTF, MON_XF_OPT_WAK};
    const uint8_t roles2[4] = {0x00, 0x08, 0x00, 0x00};
    for (int i = 0; i < 4; i++) {
        const int before = seen_a.count;
        CHECK(send_bytes(k_a, CLIENT, port, far, opts2[i], "OPTION") == 1);
        pump_peer();
        pass_time_peer(100u);
        CHECK(seen_a.count == before + 1);
        if (seen_a.count == before + 1) {
            CHECK(seen_a.sub[before].frame_flags == 0x82u && seen_a.sub[before].role == roles2[i]);
            CHECK(seen_a.sub[before].xmcsm == 6u && seen_a.sub[before].dst_port == far_port);
        }
    }
    {
        const int before = seen_a.count;
        CHECK(send_bytes(k_a, CLIENT, port, far, MON_XF_OPT_FWD, "FWDONE") == MON_XE_NIM);
        pump_peer();
        pass_time_peer(100u);
        CHECK(seen_a.count == before);
        CHECK(mon_xmsg_release(k_a, CLIENT) == 1);   /* left as it was */
    }

    /* A non-secure message to a closed port on 901: refused XEIMA over there, the sender sees
     * nothing (section 4). */
    {
        const int before = seen_a.count;
        CHECK(send_bytes(k_a, CLIENT, port, (901u << 16) | 0x0123u, 0u, "NSCLOS") == 1);
        pump_peer();
        pass_time_peer(100u);
        CHECK(seen_a.count == before + 1);
        CHECK(net_status == 0);
        MonXmsgReceived r0;
        memset(&r0, 0, sizeof r0);
        CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r0) == 0);
    }

    /* XFSND 022014B (XFROU + XFRRO, A 901): the letter goes straight to 901's XROUT, 82/00,
     * XMCSM the buffer (= the body here), source the program (section 6). With XFSEC (023014B): stops by name. */
    {
        const uint8_t let0[] = {0x01, 0x41, 0x00, 0x0A, 0xFF, 0x05, '*', 'P', 'R', 'B', 'Q', 0x00, 'H', 'I'};
        const int before = seen_a.count;
        uint16_t msg = 0;
        uint32_t written = 0;
        CHECK(mon_xmsg_get(k_a, CLIENT, sizeof let0, &msg) == 1);   /* MONYR W: XFGET 14 */
        CHECK(mon_xmsg_write(k_a, CLIENT, 0u, let0, sizeof let0, 0, &written) == 1);
        CHECK(mon_xmsg_send_remote_xrout(k_a, CLIENT, MON_XF_OPT_SEC, 901u, port) == MON_XMSG_NOT_BUILT);
        CHECK(strstr(mon_xmsg_why(k_a), "C4h") != NULL);
        CHECK(mon_xmsg_send_remote_xrout(k_a, CLIENT, 0u, 901u, port) == 1);
        pump_peer();
        pass_time_peer(100u);
        CHECK(seen_a.count == before + 1);
        if (seen_a.count == before + 1) {
            const XmsgSubhdr *s = &seen_a.sub[before];
            CHECK(s->frame_flags == 0x82u && s->role == 0x00u);
            CHECK(s->dst_system == 901u && s->dst_port == 0u);
            CHECK(s->src_system == 100u && s->src_port == (uint16_t)my_magic);
            CHECK(s->xmcsm == sizeof let0);
        }
        CHECK(net_status == 0);
    }

    /* A secure message to a closed port on the other side: refused XEIMA, back as XMTRE. */
    const uint32_t closed = (901u << 16) | 0x0123u;
    CHECK(send_bytes(k_a, CLIENT, port, closed, MON_XF_OPT_SEC, "CLOSED") == 1);
    pump_peer();
    pass_time_peer(100u);
    CHECK(net_status == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == MON_XM_TRE);
    CHECK(r.status == MON_XE_IMA);                                 /* X 177755B */
    CHECK(mon_xmsg_hashed_magic(r.sender_magic) == 024443u);      /* XFRCV A, MONYQ [ */
    uint32_t length = 0, sender = 0;
    int type = 0;
    CHECK(mon_xmsg_status(k_a, CLIENT, r.msg, &length, &type, &sender) == 1);
    CHECK(length == 6u && type == MON_XM_TRE && sender == closed);   /* XFMST: 001605 000443, T 4, X 6 */
    uint8_t got[16];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(k_a, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 6u && memcmp(got, "CLOSED", 6u) == 0);
    CHECK(mon_xmsg_release(k_a, CLIENT) == 1);

    /* XSLET to -1 *PRBQ -2 D901, sent with XFROU alone: forwarded, 86/E4, to 901:0000. */
    const uint8_t let[] = {0x01, 0x41, 0x00, 0x0E, 0xFF, 0x05, '*', 'P', 'R', 'B', 'Q', 0x00,
                           0xFE, 0x04, 'D', '9', '0', '1', 'H', 'I'};
    const int before = seen_a.count;
    CHECK(letter(k_a, CLIENT, port, let, sizeof let, 0u, &why) == 1);
    pump_peer();
    pass_time_peer(100u);
    CHECK(seen_a.count == before + 1);
    if (seen_a.count == before + 1) {
        const XmsgSubhdr *s = &seen_a.sub[before];
        CHECK(s->frame_flags == 0x86u && s->role == 0xE4u);
        CHECK(s->dst_system == 901u && s->dst_port == 0u);
        CHECK(s->src_system == 100u && s->src_port == (uint16_t)my_magic);
        CHECK(s->xmcsm == 0x14u && seen_a.length_word[before] == 0x14u);
        CHECK(seen_a.body_len[before] == sizeof let && memcmp(seen_a.body[before], let, sizeof let) == 0);
    }
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == 0);   /* no answer from the local XROUT */

    /* The other way: a frame from 901 to the probe's port, received T 1 (MONYQ section 5). */
    uint8_t *body = NULL;
    size_t cap = 0;
    CHECK(xmsg_node_send_begin(&peer, &body, &cap) == XMSG_OK);
    memcpy(body, "RCV082", 6u);
    XmsgSubhdr sub = {0x82u, 0x00u, 100u, (uint16_t)my_magic, 901u, far_port, 6u};
    CHECK(xmsg_node_send_commit(&peer, 100u, &sub, 6u, now_ms, NULL) == XMSG_OK);
    pump_peer();
    pass_time_peer(100u);
    CHECK(net_status == 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == MON_XM_TNO);
    CHECK(r.length == 6u);
    CHECK(r.sender_magic == far);
    CHECK(mon_xmsg_hashed_magic((901u << 16) | 0x00DDu) == 024335u);   /* MONYQ: XFRCV A for 901:00DD */
    CHECK(mon_xmsg_read(k_a, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 6u && memcmp(got, "RCV082", 6u) == 0);
    CHECK(mon_xmsg_release(k_a, CLIENT) == 1);

    /* The role byte decides T (section 3; section 1 for 60h with XMCSM 0100h): X is the body
     * length whatever XMCSM says. */
    {
        const uint8_t rroles[5] = {0xE4, 0x10, 0x94, 0x00, 0x60};
        const uint16_t rxmcsm[5] = {6u, 6u, 6u, 0x0400u, 0x0100u};
        const int rtype[5] = {MON_XM_ROU, MON_XM_THI, MON_XM_THI, MON_XM_TNO, MON_XM_ROU};
        for (int i = 0; i < 5; i++) {
            CHECK(xmsg_node_send_begin(&peer, &body, &cap) == XMSG_OK);
            memcpy(body, "RCVROL", 6u);
            XmsgSubhdr sr = {0x82u, rroles[i], 100u, (uint16_t)my_magic, 901u, far_port, rxmcsm[i]};
            CHECK(xmsg_node_send_commit(&peer, 100u, &sr, 6u, now_ms, NULL) == XMSG_OK);
            pump_peer();
            pass_time_peer(100u);
            CHECK(net_status == 0);
            memset(&r, 0, sizeof r);
            CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == rtype[i]);
            CHECK(r.length == 6u && r.sender_magic == far);
            CHECK(mon_xmsg_release(k_a, CLIENT) == 1);
        }
    }

    /* Letters from 901 for *PRBQ, which a program here holds (section 2): the local XROUT sends
     * them on to the holder, T 2, the sender the program on 901, the bytes as sent. */
    {
        uint16_t holder = 0;
        CHECK(mon_xmsg_open(k_a, SERVER, &holder) == 1);
        const uint8_t nam[] = {0x53, 0x42, 0x00, 0x08, 0xFF, 0x05, '*', 'P', 'R', 'B', 'Q', 0x00};
        CHECK(letter(k_a, SERVER, holder, nam, sizeof nam, 0u, &why) == 1);
        const uint8_t nam_reply[] = {0x53, 0x00, 0x00, 0x00};
        CHECK(answer_is(k_a, SERVER, holder, nam_reply, sizeof nam_reply));
        const uint8_t l1[] = {0x01, 0x41, 0x00, 0x08, 0xFF, 0x05, '*', 'P', 'R', 'B', 'Q', 0x00, 'H', 'I'};
        const uint8_t l2[] = {0x01, 0x41, 0x00, 0x0E, 0xFF, 0x05, '*', 'P', 'R', 'B', 'Q', 0x00,
                              0xFE, 0x04, 'D', '1', '0', '0', 'H', 'I'};
        const uint8_t *ls[2] = {l1, l2};
        const size_t lens[2] = {sizeof l1, sizeof l2};
        const uint8_t lflags[2] = {0x82u, 0x86u};
        const uint8_t lroles[2] = {0x00u, 0xE4u};
        for (int i = 0; i < 2; i++) {
            CHECK(xmsg_node_send_begin(&peer, &body, &cap) == XMSG_OK);
            memcpy(body, ls[i], lens[i]);
            XmsgSubhdr sl = {lflags[i], lroles[i], 100u, 0u, 901u, far_port, (uint16_t)lens[i]};
            CHECK(xmsg_node_send_commit(&peer, 100u, &sl, lens[i], now_ms, NULL) == XMSG_OK);
            pump_peer();
            pass_time_peer(100u);
            CHECK(net_status == 0);
            memset(&r, 0, sizeof r);
            CHECK(mon_xmsg_receive(k_a, SERVER, 0u, holder, &r) == MON_XM_ROU);
            CHECK(r.length == lens[i] && r.sender_magic == far);
            CHECK(mon_xmsg_hashed_magic((901u << 16) | 0x00BBu) == 024273u);   /* MONYR ^: A for 901:00BB */
            uint8_t lgot[32];
            CHECK(mon_xmsg_read(k_a, SERVER, lgot, sizeof lgot, 0, &nread) == 1 && nread == lens[i]
                  && memcmp(lgot, ls[i], lens[i]) == 0);
            CHECK(mon_xmsg_release(k_a, SERVER) == 1);
        }
    }

    /* A frame to a port that is not open here: refused with XEIMA, the link goes on (test_closed_port). */
    CHECK(xmsg_node_send_begin(&peer, &body, &cap) == XMSG_OK);
    memcpy(body, "NOPORT", 6u);
    XmsgSubhdr sub2 = {0x82u, 0x00u, 100u, 0x7F01u, 901u, far_port, 6u};
    CHECK(xmsg_node_send_commit(&peer, 100u, &sub2, 6u, now_ms, NULL) == XMSG_OK);
    pump_peer();
    CHECK(net_status == 0);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == 0);

    mon_xmsg_net_destroy(net_a);
    mon_xmsg_stop(k_a);
}

/* ---- part 2: two ndmonlib kernels ---- */
static Pipe ab, ba;

static void pump_two(MonXmsgNet *na, MonXmsgNet *nb, uint32_t t, int *bad)
{
    const char *why = "";
    for (int round = 0; round < 50 && (ab.len || ba.len); round++) {
        if (ab.len) {
            uint8_t tmp[sizeof ab.buf];
            const size_t n = ab.len;
            memcpy(tmp, ab.buf, n);
            ab.len = 0;
            if (mon_xmsg_net_input(nb, LU, tmp, n, t, &why) != 1) *bad = 1;
        }
        if (ba.len) {
            uint8_t tmp[sizeof ba.buf];
            const size_t n = ba.len;
            memcpy(tmp, ba.buf, n);
            ba.len = 0;
            if (mon_xmsg_net_input(na, LU, tmp, n, t, &why) != 1) *bad = 1;
        }
    }
    if (*bad) printf("net stop: %s\n", why);
}

static void pass_two(MonXmsgNet *na, MonXmsgNet *nb, uint32_t *t, uint32_t ms, int *bad)
{
    const char *why = "";
    const uint32_t end = *t + ms;
    while (*t < end) {
        *t += 50u;
        if (mon_xmsg_net_tick(na, *t, &why) != 1 || mon_xmsg_net_tick(nb, *t, &why) != 1) *bad = 1;
        pump_two(na, nb, *t, bad);
    }
}

static void test_two_kernels(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);

    /* System 100 starts the link with START-LINK, as lane 2 did. */
    uint16_t pa = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(ka, CLIENT, pa, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);
    CHECK(mon_xmsg_net_link_ready(nb, LU) == 1);

    /* No host action: the first message makes the reachability exchange itself
     * (xmsg-remote-hdlc-2-2026-12-06.md section 5). */

    uint16_t pb = 0;
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    uint32_t mb = 0, ma = 0;
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(mon_xmsg_p2m(ka, CLIENT, pa, &ma) == 1);

    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "HELLO") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 100u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == ma && r.length == 5u);
    uint8_t got[16];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "HELLO", 5u) == 0);
    CHECK(mon_xmsg_release(kb, SERVER) == 1);

    /* The answer, a new message to the sender by its magic number (-1 would be the new message's own
     * sender, not the client: nd-lang probe MONZA V on lane 2). */
    CHECK(send_bytes(kb, SERVER, pb, ma, 0u, "WORLD!") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 100u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == mb && r.length == 6u);
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 6u && memcmp(got, "WORLD!", 6u) == 0);
    CHECK(bad == 0);

    /* A broken letter (its parameter block runs past the length field) from a program on 901 to
     * the XROUT of 100 with XFSND 022014B: lane 2 sent it back 86/60 with both address fields the
     * sender's and byte 1 replaced by 06 (xmsg-remote-hdlc-2 section 2), sent with
     * xmsg_node_send_commit_forward. 901's program gets it back as T 2 (XMROU, role 60h) with its own
     * address as sender. */
    {
        const uint8_t broken[] = {0x01, 0x41, 0x00, 0x08, 0x0F, 0xF0, 0x52, 0xA5, 0x51, 0x00, 0x48, 0x49};
        uint16_t msg = 0;
        uint32_t written = 0;
        CHECK(mon_xmsg_get(kb, SERVER, 64u, &msg) == 1);
        CHECK(mon_xmsg_write(kb, SERVER, 0u, broken, sizeof broken, 0, &written) == 1);
        CHECK(mon_xmsg_send_remote_xrout(kb, SERVER, 0u, 100u, pb) == 1);
        int st_a = 1;
        const char *why_a = "";
        for (int round = 0; round < 50 && (ab.len || ba.len); round++) {
            if (ab.len) {
                uint8_t tmp[sizeof ab.buf];
                const size_t n = ab.len;
                memcpy(tmp, ab.buf, n);
                ab.len = 0;
                (void)mon_xmsg_net_input(nb, LU, tmp, n, t, &why);
            }
            if (ba.len) {
                uint8_t tmp[sizeof ba.buf];
                const size_t n = ba.len;
                memcpy(tmp, ba.buf, n);
                ba.len = 0;
                const int st = mon_xmsg_net_input(na, LU, tmp, n, t, &why_a);
                if (st != 1) st_a = st;
            }
        }
        CHECK(st_a == 1);
        if (st_a != 1) printf("A stopped: %s\n", why_a);
        pass_two(na, nb, &t, 200u, &bad);
        memset(&r, 0, sizeof r);
        CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_ROU);
        CHECK(r.sender_magic == mb && r.length == sizeof broken);
        uint8_t back[sizeof broken];
        memcpy(back, broken, sizeof back);
        back[1] = 0x06u;
        CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == sizeof broken
              && memcmp(got, back, sizeof back) == 0);
        CHECK(mon_xmsg_release(kb, SERVER) == 1);
        CHECK(bad == 0);
    }

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 2b: two ndmonlib kernels on the ND Ethernet link (mon_xmsg_net_link_add_ndeth) ----
 * The same exchange as part 2 with whole Ethernet frames in place of the HDLC byte stream: START-LINK
 * from 100 opens the connection (libxmsg xmsg_link_ndeth: kind 0F to the peer system), a message each
 * way, then the line is cut and comes back. What START-LINK does on a real SINTRAN Ethernet line is
 * NOT VALIDATED (not measured on lane 2); here it is libxmsg's connection request. */
typedef struct FramePipe {
    uint8_t buf[1u << 17];
    size_t len;                 /* frames as 2-byte length + bytes */
    unsigned frames;
} FramePipe;
static FramePipe fab, fba;

static int frame_pipe_send(void *ctx, const uint8_t *frame, size_t len)
{
    FramePipe *p = ctx;
    if (p->len + 2u + len > sizeof p->buf) return -1;
    p->buf[p->len] = (uint8_t)(len >> 8);
    p->buf[p->len + 1u] = (uint8_t)len;
    memcpy(p->buf + p->len + 2u, frame, len);
    p->len += 2u + len;
    p->frames++;
    return (int)len;
}

static int frame_pipe_deliver(FramePipe *p, MonXmsgNet *to, uint32_t t, const char **why)
{
    static uint8_t tmp[sizeof fab.buf];
    int st = 1;
    const size_t n = p->len;
    memcpy(tmp, p->buf, n);
    p->len = 0;
    for (size_t at = 0; at + 2u <= n;) {
        const size_t fl = ((size_t)tmp[at] << 8) | tmp[at + 1u];
        const int r = mon_xmsg_net_input_frame(to, LU, tmp + at + 2u, fl, t, why);
        if (r != 1) st = r;
        at += 2u + fl;
    }
    return st;
}

static void pump_eth(MonXmsgNet *na, MonXmsgNet *nb, uint32_t t, int *bad)
{
    const char *why = "";
    for (int round = 0; round < 50 && (fab.len || fba.len); round++) {
        if (fab.len && frame_pipe_deliver(&fab, nb, t, &why) != 1) *bad = 1;
        if (fba.len && frame_pipe_deliver(&fba, na, t, &why) != 1) *bad = 1;
    }
    if (*bad) printf("net stop: %s\n", why);
}

static void pass_eth(MonXmsgNet *na, MonXmsgNet *nb, uint32_t *t, uint32_t ms, int *bad)
{
    const char *why = "";
    const uint32_t end = *t + ms;
    while (*t < end) {
        *t += 50u;
        if (mon_xmsg_net_tick(na, *t, &why) != 1 || mon_xmsg_net_tick(nb, *t, &why) != 1) *bad = 1;
        pump_eth(na, nb, *t, bad);
    }
}

static void test_two_kernels_ethernet(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgFrameIo ioa = {&fab, frame_pipe_send};
    const MonXmsgFrameIo iob = {&fba, frame_pipe_send};
    memset(&fab, 0, sizeof fab);
    memset(&fba, 0, sizeof fba);
    CHECK(mon_xmsg_net_link_add_ndeth(na, LU, 0x2143u, 901u, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add_ndeth(nb, LU, 0x0212u, 100u, &iob) == 1);
    /* Refused: a taken lu, link id 0, no send function, and the wrong kind of input for the link. */
    CHECK(mon_xmsg_net_link_add_ndeth(na, LU, 0x2144u, 901u, &ioa) == 0);
    CHECK(mon_xmsg_net_link_add_ndeth(na, LU + 1u, 0u, 901u, &ioa) == 0);
    {
        const MonXmsgFrameIo none = {&fab, NULL};
        CHECK(mon_xmsg_net_link_add_ndeth(na, LU + 1u, 0x2145u, 901u, &none) == 0);
        const uint8_t byte = 0x7E;
        CHECK(mon_xmsg_net_input(na, LU, &byte, 1u, t, &why) == 0);
    }
    CHECK(fab.frames == 0u && fba.frames == 0u);   /* nothing is sent before START-LINK */

    uint16_t pa = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(ka, CLIENT, pa, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);
    CHECK(fab.frames == 1u);                         /* the connection request */
    pump_eth(na, nb, t, &bad);
    pass_eth(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);
    CHECK(mon_xmsg_net_link_ready(nb, LU) == 1);
    /* The side that opened the connection sends its reachability request at once, with no message
     * waiting: a SINTRAN K that opened an Ethernet connection sent its request 2 ms after our confirm,
     * and one that confirmed ours repeated its confirm for 2 s while nothing followed, then answered
     * our first data 9 s later with kind 6F (private hub capture, 2026-12-19; one run). So both sides
     * have made the exchange before any message. */
    {
        struct XmsgNode *node = NULL;
        CHECK(mon_xmsg_net_node_reach(na, 901u, &node) == 1);
        CHECK(mon_xmsg_net_node_reach(nb, 100u, &node) == 1);
    }

    uint16_t pb = 0;
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    uint32_t mb = 0, ma = 0;
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(mon_xmsg_p2m(ka, CLIENT, pa, &ma) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "HELLO") == 1);
    pump_eth(na, nb, t, &bad);
    pass_eth(na, nb, &t, 200u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == ma && r.length == 5u);
    uint8_t got[16];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "HELLO", 5u) == 0);
    CHECK(mon_xmsg_release(kb, SERVER) == 1);
    CHECK(send_bytes(kb, SERVER, pb, ma, 0u, "WORLD!") == 1);
    pump_eth(na, nb, t, &bad);
    pass_eth(na, nb, &t, 200u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == mb && r.length == 6u);
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 6u && memcmp(got, "WORLD!", 6u) == 0);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);
    /* A long message: two fragments, which the Ethernet link queues behind its window. */
    {
        static uint8_t big[900];
        for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)i;
        uint16_t msg = 0;
        uint32_t written = 0;
        CHECK(mon_xmsg_get(ka, CLIENT, sizeof big, &msg) == 1);
        CHECK(mon_xmsg_write(ka, CLIENT, 0u, big, sizeof big, 0, &written) == 1);
        CHECK(mon_xmsg_send(ka, CLIENT, 0u, mb, pa) == 1);
        pump_eth(na, nb, t, &bad);
        pass_eth(na, nb, &t, 300u, &bad);
        memset(&r, 0, sizeof r);
        CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
        CHECK(r.length == sizeof big);
        static uint8_t back[sizeof big];
        CHECK(mon_xmsg_read(kb, SERVER, back, sizeof back, 0, &nread) == 1 && nread == sizeof big &&
              memcmp(back, big, sizeof big) == 0);
        CHECK(mon_xmsg_release(kb, SERVER) == 1);
    }
    CHECK(bad == 0);

    /* The line is cut, then back: the side that ran START-LINK opens the connection again. */
    CHECK(mon_xmsg_net_link_lost(na, LU) == 1);
    CHECK(mon_xmsg_net_link_lost(nb, LU) == 1);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 0);
    fab.len = fba.len = 0;
    CHECK(mon_xmsg_net_link_back(nb, LU, t) == 1);
    CHECK(mon_xmsg_net_link_back(na, LU, t) == 1);
    pump_eth(na, nb, t, &bad);
    pass_eth(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);
    CHECK(mon_xmsg_net_link_ready(nb, LU) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "AGAIN") == 1);
    pump_eth(na, nb, t, &bad);
    pass_eth(na, nb, &t, 300u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "AGAIN", 5u) == 0);
    CHECK(mon_xmsg_release(kb, SERVER) == 1);
    CHECK(bad == 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* The host starts the link and names the other system itself (mon_xrout_start_link,
 * mon_xrout_define_remote), as SINTRAN's start-up commands do with XMSG-COMMAND START-LINK and
 * DEF-REMOTE: the same XROUT code as the letters, so the same refusals. */
static void test_host_start(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_define_remote(ka, "B901", 901u, &why) == 1);
    const MonXroutNet *xn = mon_xmsg_xrout_net(ka);
    CHECK(xn->remotes[0].used && xn->remotes[0].number == 901u && xn->remotes[0].len == 4u &&
          memcmp(xn->remotes[0].name, "B901", 4u) == 0);
    CHECK(mon_xrout_define_remote(ka, "B901", 902u, &why) == MON_XMSG_NOT_BUILT);
    CHECK(mon_xrout_define_remote(ka, "OTHER", 901u, &why) == 1);   /* a second name for 901: Ok on lane 2 (nd-lang xmsg-command-lane2-2026-12-09.md section 9) */
    CHECK(mon_xrout_define_remote(ka, "SELF", 100u, &why) == MON_XMSG_NOT_BUILT);
    CHECK(mon_xrout_start_link(ka, 0777u, &why) == MON_XMSG_NOT_BUILT); /* no transport there */
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == MON_XMSG_NOT_BUILT);    /* a second: not measured */
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);
    CHECK(mon_xmsg_net_link_ready(nb, LU) == 1);
    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* Bytes on both pipes, given to the other side; *st_b and *st_a keep the first stop of each. */
static void pump_ab(MonXmsgNet *na, MonXmsgNet *nb, uint32_t t, int *st_a, const char **why_a, int *st_b,
                    const char **why_b)
{
    for (int round = 0; round < 50 && (ab.len || ba.len); round++) {
        if (ab.len) {
            uint8_t tmp[sizeof ab.buf];
            const size_t n = ab.len;
            memcpy(tmp, ab.buf, n);
            ab.len = 0;
            const char *w = "";
            const int st = mon_xmsg_net_input(nb, LU, tmp, n, t, &w);
            if (st != 1 && *st_b == 1) {
                *st_b = st;
                *why_b = w;
            }
        }
        if (ba.len) {
            uint8_t tmp[sizeof ba.buf];
            const size_t n = ba.len;
            memcpy(tmp, ba.buf, n);
            ba.len = 0;
            const char *w = "";
            const int st = mon_xmsg_net_input(na, LU, tmp, n, t, &w);
            if (st != 1 && *st_a == 1) {
                *st_a = st;
                *why_a = w;
            }
        }
    }
}

static void test_connect_to_remote(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(200u, test_atim2);
    mon_xmsg_set_name(ka, "LANEA");   /* each kernel its own name (sintranx PLAN L4) */
    mon_xmsg_set_name(kb, "LANEB");
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_define_remote(ka, "LANEB", 200u, &why) == 1);
    CHECK(mon_xrout_define_remote(kb, "LANEA", 100u, &why) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);

    /* B: TADADM's port holds *TADADM (XSNAM, as START-TADADM gives it). */
    uint16_t pb = 0, pa = 0;
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    const uint8_t nam[] = {0x00, 0x42, 0x00, 0x0A, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A', 'D', 'M', 0x00};
    CHECK(letter(kb, SERVER, pb, nam, sizeof nam, 0u, &why) == 1);
    const uint8_t nam_ok[] = {0x00, 0x00, 0x00, 0x00};
    CHECK(answer_is(kb, SERVER, pb, nam_ok, sizeof nam_ok));
    uint32_t ma = 0, mb = 0;
    CHECK(mon_xmsg_p2m(ka, CLIENT, pa, &ma) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);

    /* Frame 1: CONNECT-TO's letter, XFSND 003014B (XFROU + XFSEC). A's XROUT sends it on to B's
     * XROUT; B's XROUT gives it to the holder of *TADADM: XFRCV T 2, X 21, XFMST the program on A,
     * the bytes as sent (frame 3, B's trace). */
    static const uint8_t k_letter[21] = {0x00, 0x41, 0x00, 0x11, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A',
                                         'D',  'M',  0x00, 0xFE, 0x05, 'L',  'A', 'N', 'E', 'B'};
    CHECK(letter(ka, CLIENT, pa, k_letter, sizeof k_letter, MON_XF_OPT_SEC, &why) == 1);
    int st_a = 1, st_b = 1;
    const char *why_a = "", *why_b = "";
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    if (st_b != 1) printf("B stopped: %s\n", why_b);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_ROU);
    CHECK(r.sender_magic == ma && r.length == sizeof k_letter);

    /* TADADM's answer, written over the letter without reading it (XFWRI 010007B) and sent plain
     * (XFSND 000014B) to the program: A's CONNECT-TO got T 1, X 12, XFMST TADADM's port. */
    static const uint8_t k_count[12] = {0x00, 0x41, 0x00, 0x08, 0x01, 0x02, 0x00, 0x00, 0x02, 0x02, 0x00, 0x0A};
    /* CONNECT-TO is a background program waiting with XFPST+XFWAK on its empty port: the answer from
     * the other system clears the wake-up bit and sets its restart flag, as a local message does. */
    CHECK(mon_xmsg_empty_port_wake(ka, CLIENT, pa, 14u, MON_XF_OPT_WAK) == 0);
    CHECK(mon_xmsg_port_wake(ka, CLIENT, pa) == 1);
    mon_system()->background_restart[CLIENT - 1] = 0u;
    uint32_t written = 0;
    CHECK(mon_xmsg_write(kb, SERVER, MON_XF_OPT_RES, k_count, sizeof k_count, 0, &written) == 1);
    CHECK(mon_xmsg_send(kb, SERVER, 0u, ma, pb) == 1);
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_port_wake(ka, CLIENT, pa) == 0 && mon_xmsg_restart_flag(ka, CLIENT) == 1u);
    mon_system()->background_restart[CLIENT - 1] = 0u;
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == mb && r.length == sizeof k_count);
    uint8_t got[64];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == sizeof k_count
          && memcmp(got, k_count, sizeof k_count) == 0);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);

    /* Frames 5 and 7: the 13-byte TAD open from a 1024-byte buffer (XMCSM 0400h) to TADADM's port,
     * and TADADM's 28-byte answer written over it with XFWRI+XFRES: the received message keeps the
     * buffer XMCSM names, so 28 bytes fit. */
    static const uint8_t k_open[13] = {0x00, 0x00, 0x00, 0x09, 0x06, 0x00, 0x1B, 0x00, 0x1C, 0x01, 0x00, 0xFF, 0x00};
    static const uint8_t k_answer[28] = {0x00, 0x00, 0x00, 0x18, 0x00, 0x07, 0x05, 0x00, 0x00, 0xC8,
                                         0x05, 0x68, 0x1F, 0x03, 0x4C, 0x00, 0x00, 0x00, 0x0B, 0x02,
                                         0x03, 0x00, 0x15, 0x02, 0x01, 0x08, 0xFF, 0x00};
    uint16_t msg = 0;
    CHECK(mon_xmsg_get(ka, CLIENT, 1024u, &msg) == 1);
    CHECK(mon_xmsg_write(ka, CLIENT, 0u, k_open, sizeof k_open, 0, &written) == 1);
    CHECK(mon_xmsg_send(ka, CLIENT, MON_XF_OPT_SEC, mb, pa) == 1);
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == ma && r.length == sizeof k_open);
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == sizeof k_open
          && memcmp(got, k_open, sizeof k_open) == 0);
    CHECK(mon_xmsg_write(kb, SERVER, MON_XF_OPT_RES, k_answer, sizeof k_answer, 0, &written) == 1
          && written == sizeof k_answer);
    CHECK(mon_xmsg_send(kb, SERVER, 0u, ma, pb) == 1);
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TNO);
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == sizeof k_answer
          && memcmp(got, k_answer, sizeof k_answer) == 0);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);

    /* 7DCON from an 8-byte buffer (frame 77: XMCSM 0008h, body 6) crosses and is taken. A plain
     * message is queued there first: the high-priority one goes ahead of it (XMSG-API.md, XFHIP). */
    CHECK(send_bytes(ka, CLIENT, pa, mb, 0u, "AB") == 1);
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    static const uint8_t k_dcon[6] = {0x00, 0x00, 0x00, 0x02, 0x09, 0x00};
    CHECK(mon_xmsg_get(ka, CLIENT, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(ka, CLIENT, 0u, k_dcon, sizeof k_dcon, 0, &written) == 1);
    CHECK(mon_xmsg_send(ka, CLIENT, MON_XF_OPT_SEC | MON_XF_OPT_HIP, mb, pa) == 1);
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_THI && r.length == sizeof k_dcon);
    CHECK(mon_xmsg_release(kb, SERVER) == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO && r.length == 2u);
    CHECK(mon_xmsg_release(kb, SERVER) == 1);
    CHECK(bad == 0);

    /* Section 6 (frame 1094.141): the same letter while nobody on B holds *TADADM. B's XROUT sends it
     * back with byte 1 = 02, frame 86/60, both sub-header addresses the sender (100:port), sent with
     * xmsg_node_send_commit_forward. A's program gets T 2 (XMROU), XFMST its own address, the 21 bytes
     * with byte 1 02 (CONNECT-TO then printed "Remote terminal access not running on LANEB"). */
    CHECK(mon_xmsg_close(kb, SERVER, (int32_t)pb) == 1);
    CHECK(letter(ka, CLIENT, pa, k_letter, sizeof k_letter, MON_XF_OPT_SEC, &why) == 1);
    st_a = 1;
    st_b = 1;
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    if (st_a != 1) printf("A stopped: %s\n", why_a);
    if (st_b != 1) printf("B stopped: %s\n", why_b);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_ROU);
    CHECK(r.sender_magic == ma && r.length == sizeof k_letter);
    {
        uint8_t back[sizeof k_letter];
        memcpy(back, k_letter, sizeof back);
        back[1] = 0x02u;
        CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == sizeof k_letter
              && memcmp(got, back, sizeof back) == 0);
    }
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);
    CHECK(bad == 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}


/* ---- part 4: a message longer than one frame, against the real file server's two frames ---- */

/* The capture's datagram with the words that are per run put to what this run used: Flags1 (word 4)
 * and, on the first fragment, the two port words of the sub-header; then the checksum (word 6) made
 * again over words 0..5 (sintran_hdr.h). Every other byte stays the capture's. */
static void expected_frame(uint8_t *out, const uint8_t *cap, size_t len, uint16_t flags1, int first, uint16_t dst_port,
                           uint16_t src_port)
{
    memcpy(out, cap, len);
    out[8] = (uint8_t)(flags1 >> 8);
    out[9] = (uint8_t)flags1;
    if (first) {
        out[20] = (uint8_t)(dst_port >> 8);
        out[21] = (uint8_t)dst_port;
        out[24] = (uint8_t)(src_port >> 8);
        out[25] = (uint8_t)src_port;
    }
    const uint16_t sum = sintran_hdr_checksum(out);
    out[12] = (uint8_t)(sum >> 8);
    out[13] = (uint8_t)sum;
}

/* XROUT's answer on the port taken and dropped: 1 when it was an XMROU. */
static int drop_answer(MonXmsg *k, MonXmsgTask task, uint16_t port)
{
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    const int t = mon_xmsg_receive(k, task, 0u, port, &r);
    (void)mon_xmsg_release(k, task);
    return t == MON_XM_ROU;
}

static void test_long_message(void)
{
    const char *why = "";
    enum { LONG = 1032, FIRST_BODY = 594 };
    memset(&to_a, 0, sizeof to_a);
    memset(&to_peer, 0, sizeof to_peer);
    memset(&seen_a, 0, sizeof seen_a);
    net_status = 0;
    peer_got_count = 0;
    k_a = mon_xmsg_start(102u, test_atim2);
    CHECK(k_a != NULL);
    net_a = mon_xmsg_net_create(k_a);
    CHECK(net_a != NULL);
    const MonXmsgLinkIo io = {&to_peer, pipe_write};
    CHECK(mon_xmsg_net_link_add(net_a, LU, &io) == 1);
    CHECK(byte_frame_rx_init(&seen_rx, seen_rx_buf, sizeof seen_rx_buf, true) == 0);

    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, 100u);
    cfg.own_system = 100u;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);
    ports.transport.ctx = &to_a;
    ports.transport.write = pipe_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    CHECK(xmsg_node_init(&peer, &cfg, &ports, &cb) == XMSG_OK);

    uint16_t port = 0;
    CHECK(mon_xmsg_open(k_a, CLIENT, &port) == 1);
    CHECK(mon_xmsg_set_privileged(k_a, CLIENT, 1) == 1);   /* XMSG-COMMAND's XFPRV */
    uint32_t my_magic = 0;
    CHECK(mon_xmsg_p2m(k_a, CLIENT, port, &my_magic) == 1);

    /* The letters of part 1 with system 100 (D100) for 901: DEF-REMOTE, START-LINK,
     * DEFINE-FRIEND-SYSTEM. */
    const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '1', '0', '0', 0x02, 0x02, 0x00, 0x64};
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(k_a, CLIENT, port, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    pump_peer();
    pass_time_peer(1000u);
    CHECK(mon_xmsg_net_link_ready(net_a, LU) == 1);
    const uint8_t gin[] = {0x01, 0x52, 0x00, 0x06, 0xFF, 0x04, 'D', '1', '0', '0'};
    CHECK(letter(k_a, CLIENT, port, gin, sizeof gin, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    const uint8_t dat[] = {0x01, 0x58, 0x00, 0x08, 0x01, 0x02, 0x00, 0x01, 0x02, 0x02, 0x00, 0x64};
    CHECK(letter(k_a, CLIENT, port, dat, sizeof dat, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));

    memset(&peer_session, 0, sizeof peer_session);
    peer_session.ops = &peer_ops;
    peer_session.peer_node = 102u;
    peer_session.any_peer_port = true;
    CHECK(xmsg_node_attach(&peer, &peer_session) == XMSG_OK);
    const uint16_t far_port = peer_session.local_port;
    const uint32_t far = (100u << 16) | far_port;

    /* The body: the first fragment's after its header and sub-header, the continuation's after its
     * header. */
    uint8_t body[LONG];
    memcpy(body, k_long_first + 28, FIRST_BODY);
    memcpy(body + FIRST_BODY, k_long_cont + 14, LONG - FIRST_BODY);

    /* Sending: XFSND with XFSEC from a buffer of the message's length (the file server's way) goes
     * out as the capture's two frames. */
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k_a, CLIENT, LONG, &msg) == 1);
    CHECK(mon_xmsg_write(k_a, CLIENT, 0u, body, LONG, 0, &written) == 1);
    const int raw_before = seen_a.raw_count;
    CHECK(mon_xmsg_send(k_a, CLIENT, MON_XF_OPT_SEC, far, port) == 1);
    pump_peer();
    pass_time_peer(200u);
    CHECK(net_status == 0);
    /* the reachability request first (part 1), then the two fragments */
    CHECK(seen_a.raw_count == raw_before + 3);
    if (seen_a.raw_count == raw_before + 3) {
        const int f = raw_before + 1;
        uint8_t want[sizeof k_long_first];
        const uint16_t flags1 = (uint16_t)((seen_a.raw[f][8] << 8) | seen_a.raw[f][9]);
        expected_frame(want, k_long_first, sizeof k_long_first, flags1, 1, far_port, (uint16_t)my_magic);
        CHECK(seen_a.raw_len[f] == sizeof k_long_first && memcmp(seen_a.raw[f], want, sizeof want) == 0);
        uint8_t want2[sizeof k_long_cont];
        expected_frame(want2, k_long_cont, sizeof k_long_cont, flags1, 0, 0, 0);
        CHECK(seen_a.raw_len[f + 1] == sizeof k_long_cont && memcmp(seen_a.raw[f + 1], want2, sizeof want2) == 0);
    }
    CHECK(peer_got_count == 1 && peer_got_len == LONG && memcmp(peer_got, body, LONG) == 0);

    /* Receiving: the same message from 100 to our port arrives as two fragments, joined; the
     * program reads all 1032 bytes. */
    uint8_t *stage = NULL;
    size_t cap = 0;
    CHECK(xmsg_node_send_begin(&peer, &stage, &cap) == XMSG_OK);
    CHECK(cap >= LONG);
    if (stage && cap >= LONG) memcpy(stage, body, LONG);
    const XmsgSubhdr sub = {0x82, 0x84, 102u, (uint16_t)my_magic, 100u, far_port, LONG};
    CHECK(xmsg_node_send_commit(&peer, 102u, &sub, LONG, now_ms, NULL) == XMSG_OK);
    pump_peer();
    pass_time_peer(200u);
    CHECK(net_status == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) > 0);
    static uint8_t got[LONG + 8];
    uint32_t len = 0;
    CHECK(mon_xmsg_read(k_a, CLIENT, got, sizeof got, 0, &len) == 1);
    CHECK(len == LONG && memcmp(got, body, LONG) == 0);
    (void)mon_xmsg_release(k_a, CLIENT);

    /* A long message from a buffer larger than its body: the first fragment carries the total
     * length as XMCSM (the capture above), so what a larger buffer gives is not measured. */
    CHECK(mon_xmsg_get(k_a, CLIENT, LONG + 2u, &msg) == 1);
    CHECK(mon_xmsg_write(k_a, CLIENT, 0u, body, LONG, 0, &written) == 1);
    CHECK(mon_xmsg_send(k_a, CLIENT, MON_XF_OPT_SEC, far, port) == MON_XMSG_NOT_BUILT);
    CHECK(strstr(mon_xmsg_why(k_a), "XMCSM") != NULL);

    mon_xmsg_net_destroy(net_a);
    mon_xmsg_stop(k_a);
}

/* XSGSY (XROUT service 113B, "get routing info for system N") from another system, about this system.
 * The frame: a private D100 copy (system 100) sent it to port 0 of sintranx (19999) when the link came
 * up during its boot (nd-lang docs/measurements/d100-copy-cosmos-fa-2026-12-09.md, run 0, relay time
 * 27.767): sub-header 86/C4, from 100:023B to 19999:0000, XMCSM 0100h, body 01 4B 00 04 01 02 4E 1F.
 * The answer is D100's own answer to the same question about itself (RetroIO
 * src/RetroIO.Protocols.Xmsg/tests/ListRoutingTests.cs, the captured request 102 -> 100 for system 100
 * and its response): frame 86/60, both address fields the asker's, XMCSM 0100h, body 01 00 00 10 and
 * four parameters 1 = the system, 2 = 4 (Local), 3 = the system, 4 = 0. The parameter meanings: COSMOS
 * Programmer Guide, XSGSY (NDInsight SINTRAN/XMSG/DOC/XMSG-API.md 4.3: 3 is the local system number
 * when 2 is Local). */
static void test_xsgsy_about_this_system(void)
{
    const char *why = "";
    memset(&to_a, 0, sizeof to_a);
    memset(&to_peer, 0, sizeof to_peer);
    memset(&seen_a, 0, sizeof seen_a);
    net_status = 0;
    k_a = mon_xmsg_start(19999u, test_atim2);
    CHECK(k_a != NULL);
    net_a = mon_xmsg_net_create(k_a);
    const MonXmsgLinkIo io = {&to_peer, pipe_write};
    CHECK(mon_xmsg_net_link_add(net_a, LU, &io) == 1);
    CHECK(byte_frame_rx_init(&seen_rx, seen_rx_buf, sizeof seen_rx_buf, true) == 0);
    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, 100u);
    cfg.own_system = 100u;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);
    ports.transport.ctx = &to_a;
    ports.transport.write = pipe_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    CHECK(xmsg_node_init(&peer, &cfg, &ports, &cb) == XMSG_OK);

    uint16_t port = 0;
    CHECK(mon_xmsg_open(k_a, CLIENT, &port) == 1);
    CHECK(mon_xmsg_set_privileged(k_a, CLIENT, 1) == 1);   /* XMSG-COMMAND's XFPRV */
    const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '1', '0', '0', 0x02, 0x02, 0x00, 0x64};
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(k_a, CLIENT, port, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    pump_peer();
    pass_time_peer(1000u);
    CHECK(mon_xmsg_net_link_ready(net_a, LU) == 1);

    /* The asker's port: 023B in the frame; here the port the test's peer has open (libxmsg mints its
     * own port words), so that the peer takes the answer. */
    memset(&peer_session, 0, sizeof peer_session);
    peer_session.ops = &peer_ops;
    peer_session.peer_node = 19999u;
    peer_session.any_peer_port = true;
    CHECK(xmsg_node_attach(&peer, &peer_session) == XMSG_OK);
    const uint16_t asker = peer_session.local_port;
    static const uint8_t ask[8] = {0x01, 0x4B, 0x00, 0x04, 0x01, 0x02, 0x4E, 0x1F};
    memset(&seen_a, 0, sizeof seen_a);   /* only what 19999 sends from here */
    const int before = 0;
    uint8_t *stage = NULL;
    size_t cap = 0;
    CHECK(xmsg_node_send_begin(&peer, &stage, &cap) == XMSG_OK);
    if (stage && cap >= sizeof ask) memcpy(stage, ask, sizeof ask);
    const XmsgSubhdr sub = {0x86, 0xC4, 19999u, 0x0000u, 100u, asker, 0x0100u};
    CHECK(xmsg_node_send_commit(&peer, 19999u, &sub, sizeof ask, now_ms, NULL) == XMSG_OK);
    pump_peer();
    pass_time_peer(100u);
    CHECK(net_status == 0);
    if (net_status != 0) printf("net: %d %s\n", net_status, net_why);
    const int st = mon_xrout_serve(k_a, &why);
    CHECK(st == 1);
    if (st != 1) printf("XROUT stopped: %s\n", why);
    pump_peer();
    pass_time_peer(200u);
    CHECK(net_status == 0);
    static const uint8_t want[20] = {0x01, 0x00, 0x00, 0x10, 0x01, 0x02, 0x4E, 0x1F, 0x02, 0x02,
                                     0x00, 0x04, 0x03, 0x02, 0x4E, 0x1F, 0x04, 0x02, 0x00, 0x00};
    int found = 0;
    for (int i = before; i < seen_a.count; i++) {
        const XmsgSubhdr *s = &seen_a.sub[i];
        if (s->frame_flags == 0x86u && s->role == 0x60u && s->dst_system == 100u && s->dst_port == asker
            && s->src_system == 100u && s->src_port == asker && s->xmcsm == 0x0100u
            && seen_a.body_len[i] == sizeof want && memcmp(seen_a.body[i], want, sizeof want) == 0)
            found = 1;
    }
    CHECK(found);
    if (!found)
        for (int i = before; i < seen_a.count; i++)
            printf("  sent %02X/%02X %u:%04X <- %u:%04X XMCSM %04X, %u bytes\n", seen_a.sub[i].frame_flags,
                   seen_a.sub[i].role, (unsigned)seen_a.sub[i].dst_system, (unsigned)seen_a.sub[i].dst_port,
                   (unsigned)seen_a.sub[i].src_system, (unsigned)seen_a.sub[i].src_port,
                   (unsigned)seen_a.sub[i].xmcsm, (unsigned)seen_a.body_len[i]);

    mon_xmsg_net_destroy(net_a);
    mon_xmsg_stop(k_a);
}

/* ---- part 6: a message for a port that is not open here (BUGS.md M79 item 6) ----
 * nd-lang docs/measurements/d100-copy-connect-to-2026-12-09.md fault 2, run 3: a private D100 copy
 * (system 100) sends TADADM's FD poll to the TAD port of a CONNECT-TO that had ended on sintranx
 * (system 19999 = 4E1Fh). The I frame at 390.082, after its two LAPB bytes:
 *   21 13 00 0e 4e 1f 00 64 00 15 00 06 90 40  21 00 82 54 4e 1f 01 75 00 64 03 53 00 06  00 00 00 02 fd 00
 * Sub-header: frame flags 82h, role 54h, to 19999:0175, from 100:0353, XMCSM 0006. Real SINTRAN III
 * answers data for a closed port with a 14-byte error frame, subtype 07, Flags1 the refused frame's
 * own, Flags2 FFEDh (XEIMA), and no acknowledgement (NDInsight SINTRAN/XMSG/DOC/captures/
 * TRIO-SEQUENCE-2026-08-11, seq.txt: "NetErr 0091 FFED step +0 from 0091" and three more). */
static byte_frame_rx peer_rx;
static uint8_t peer_rx_buf[XMSG_LAPB_N1 + 4];
static Seen seen_p;   /* what the D100 side sent */

static void pump_closed(void)
{
    for (int round = 0; round < 50 && (to_a.len || to_peer.len); round++) {
        if (to_peer.len) {
            uint8_t tmp[sizeof to_peer.buf];
            const size_t n = to_peer.len;
            memcpy(tmp, to_peer.buf, n);
            to_peer.len = 0;
            note_frames(&seen_a, tmp, n);
            (void)xmsg_node_feed(&peer, tmp, n, now_ms);
        }
        if (to_a.len) {
            uint8_t tmp[sizeof to_a.buf];
            const size_t n = to_a.len;
            memcpy(tmp, to_a.buf, n);
            to_a.len = 0;
            note_frames_rx(&peer_rx, &seen_p, tmp, n);
            const int st = mon_xmsg_net_input(net_a, LU, tmp, n, now_ms, &net_why);
            if (st != 1) net_status = st;
        }
    }
}

static void pass_time_closed(uint32_t ms)
{
    const uint32_t end = now_ms + ms;
    while (now_ms < end) {
        now_ms += 50u;
        (void)xmsg_node_tick(&peer, now_ms);
        const int st = mon_xmsg_net_tick(net_a, now_ms, &net_why);
        if (st != 1) net_status = st;
        pump_closed();
    }
}

/* The FD poll from 100:0353 to port word dst on 19999; returns its Flags1 as sent (or -1). */
static int send_fd_poll(uint16_t dst)
{
    static const uint8_t fd_poll[6] = {0x00, 0x00, 0x00, 0x02, 0xFD, 0x00};
    uint8_t *body = NULL;
    size_t cap = 0;
    memset(&seen_p, 0, sizeof seen_p);
    memset(&seen_a, 0, sizeof seen_a);
    if (xmsg_node_send_begin(&peer, &body, &cap) != XMSG_OK) return -1;
    memcpy(body, fd_poll, sizeof fd_poll);
    XmsgSubhdr sub = {0x82u, 0x54u, 19999u, dst, 100u, 0x0353u, 6u};
    if (xmsg_node_send_commit(&peer, 19999u, &sub, sizeof fd_poll, now_ms, NULL) != XMSG_OK) return -1;
    pump_closed();
    pass_time_closed(200u);
    for (int i = 0; i < seen_p.raw_count; i++) {
        /* the D100 side's data frame: its sub-header and body as in the capture */
        if (seen_p.raw_len[i] == 34u && seen_p.raw[i][3] == 0x0Eu) {
            const uint8_t want_tail[20] = {0x21, 0x00, 0x82, 0x54, 0x4E, 0x1F, (uint8_t)(dst >> 8), (uint8_t)dst,
                                           0x00, 0x64, 0x03, 0x53, 0x00, 0x06, 0x00, 0x00, 0x00, 0x02, 0xFD, 0x00};
            CHECK(memcmp(seen_p.raw[i] + 14, want_tail, sizeof want_tail) == 0);
            return (int)seen_p.hdr_flags1[i];
        }
    }
    return -1;
}

static void test_closed_port(void)
{
    const char *why = "";
    net_status = 0;
    net_why = NULL;
    to_a.len = 0;
    to_peer.len = 0;
    now_ms = 0;
    memset(&seen_a, 0, sizeof seen_a);
    memset(&seen_p, 0, sizeof seen_p);
    CHECK(byte_frame_rx_init(&seen_rx, seen_rx_buf, sizeof seen_rx_buf, true) == 0);
    CHECK(byte_frame_rx_init(&peer_rx, peer_rx_buf, sizeof peer_rx_buf, true) == 0);

    /* The header checksum libxmsg writes, against the capture's own short frame on this link
     * (329.795 SX>D100, the acknowledgement of the first poll): 21 13 00 03 00 64 4e 1f 00 14 00 01 90 51. */
    const uint8_t cap_ack[14] = {0x21, 0x13, 0x00, 0x03, 0x00, 0x64, 0x4E, 0x1F, 0x00, 0x14, 0x00, 0x01, 0x90, 0x51};
    CHECK(sintran_hdr_checksum(cap_ack) == 0x9051u);

    k_a = mon_xmsg_start(19999u, test_atim2);
    CHECK(k_a != NULL);
    net_a = mon_xmsg_net_create(k_a);
    CHECK(net_a != NULL);
    const MonXmsgLinkIo io = {&to_peer, pipe_write};
    CHECK(mon_xmsg_net_link_add(net_a, LU, &io) == 1);
    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, 100u);
    cfg.own_system = 100u;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);
    ports.transport.ctx = &to_a;
    ports.transport.write = pipe_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    CHECK(xmsg_node_init(&peer, &cfg, &ports, &cb) == XMSG_OK);
    CHECK(mon_xrout_define_remote(k_a, "D100", 100u, &why) == 1);
    CHECK(mon_xrout_start_link(k_a, LU, &why) == 1);
    pump_closed();
    pass_time_closed(1000u);
    CHECK(mon_xmsg_net_link_ready(net_a, LU) == 1);
    CHECK(net_status == 0);

    /* Twice, as D100 sent it (390.082 and the resends): each refused, the link goes on. */
    for (int round = 0; round < 2; round++) {
        const int f1 = send_fd_poll(0x0175u);
        CHECK(f1 >= 0);
        CHECK(net_status == 0);
        int errors = 0, acks = 0;
        for (int i = 0; i < seen_a.raw_count; i++) {
            const uint8_t *e = seen_a.raw[i];
            if (seen_a.raw_len[i] == 14u && e[3] == 0x03u && seen_a.hdr_flags1[i] == (uint16_t)f1) acks++;
            if (seen_a.raw_len[i] != 14u || e[3] != 0x07u) continue;
            errors++;
            /* 21 13 00 07 | to 0064 | from 4E1F | Flags1 the poll's | FFED | checksum */
            const uint8_t want[12] = {0x21, 0x13, 0x00, 0x07, 0x00, 0x64, 0x4E, 0x1F,
                                      (uint8_t)(f1 >> 8), (uint8_t)f1, 0xFF, 0xED};
            CHECK(memcmp(e, want, sizeof want) == 0);
            CHECK(((uint16_t)((e[12] << 8) | e[13])) == sintran_hdr_checksum(e));
        }
        CHECK(errors == 1);
        CHECK(acks == 0);
    }

    /* The same poll to a port that is open here: acknowledged and queued, T 3 (role 54h). */
    uint16_t port = 0;
    CHECK(mon_xmsg_open(k_a, CLIENT, &port) == 1);
    uint32_t magic = 0;
    CHECK(mon_xmsg_p2m(k_a, CLIENT, port, &magic) == 1);
    const int f1 = send_fd_poll((uint16_t)magic);
    CHECK(f1 >= 0);
    CHECK(net_status == 0);
    int acks = 0, errors = 0;
    for (int i = 0; i < seen_a.raw_count; i++) {
        if (seen_a.raw_len[i] == 14u && seen_a.raw[i][3] == 0x03u && seen_a.hdr_flags1[i] == (uint16_t)f1) acks++;
        if (seen_a.raw_len[i] == 14u && seen_a.raw[i][3] == 0x07u) errors++;
    }
    CHECK(acks == 1 && errors == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k_a, CLIENT, 0u, port, &r) == MON_XM_THI);
    CHECK(r.length == 6u && r.sender_magic == ((100u << 16) | 0x0353u));
    CHECK(mon_xmsg_release(k_a, CLIENT) == 1);

    mon_xmsg_net_destroy(net_a);
    mon_xmsg_stop(k_a);
}

/* ---- part 7: a full send window (nd-lang docs/measurements/d100-copy-cosmos-fa-2026-12-09.md, rerun) ----
 * sintranx's file server stopped on its first 1032-byte data message with "the link to system 100
 * has no room for a message now (window full)", and CONNECT-TO stopped at MON 200B the same way. A
 * message the link has no room for must wait until the peer acknowledges and go then, in order; the
 * XFSND answers at once (COSMOS Programmer Guide ND-60.164.3: only XFWT on a secure message suspends
 * the sender). Here the peer's side of the pipe is held, so nothing is acknowledged. The send window
 * is the peer's announced one, 4 frames (libxmsg's node sends I and RR frames at address 09h or 89h,
 * window bits 1..3 = 4; lapb_frame.h), so two two-frame messages fill it and the next three wait;
 * when the held bytes reach the peer its acknowledgements open the window and the three go. */
static void test_full_window(void)
{
    const char *why = "";
    enum { LONG = 1032, MESSAGES = 5 };
    memset(&to_a, 0, sizeof to_a);
    memset(&to_peer, 0, sizeof to_peer);
    memset(&seen_a, 0, sizeof seen_a);
    net_status = 0;
    peer_got_count = 0;
    hold_to_peer = 0;
    k_a = mon_xmsg_start(102u, test_atim2);
    CHECK(k_a != NULL);
    net_a = mon_xmsg_net_create(k_a);
    CHECK(net_a != NULL);
    const MonXmsgLinkIo io = {&to_peer, pipe_write};
    CHECK(mon_xmsg_net_link_add(net_a, LU, &io) == 1);
    CHECK(byte_frame_rx_init(&seen_rx, seen_rx_buf, sizeof seen_rx_buf, true) == 0);

    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, 100u);
    cfg.own_system = 100u;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);
    ports.transport.ctx = &to_a;
    ports.transport.write = pipe_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    CHECK(xmsg_node_init(&peer, &cfg, &ports, &cb) == XMSG_OK);

    uint16_t port = 0;
    CHECK(mon_xmsg_open(k_a, CLIENT, &port) == 1);
    CHECK(mon_xmsg_set_privileged(k_a, CLIENT, 1) == 1);   /* XMSG-COMMAND's XFPRV */
    /* DEF-REMOTE, START-LINK, DEFINE-FRIEND-SYSTEM for system 100, as in part 4 */
    const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '1', '0', '0', 0x02, 0x02, 0x00, 0x64};
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(letter(k_a, CLIENT, port, lki, sizeof lki, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    pump_peer();
    pass_time_peer(1000u);
    CHECK(mon_xmsg_net_link_ready(net_a, LU) == 1);
    const uint8_t gin[] = {0x01, 0x52, 0x00, 0x06, 0xFF, 0x04, 'D', '1', '0', '0'};
    CHECK(letter(k_a, CLIENT, port, gin, sizeof gin, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));
    const uint8_t dat[] = {0x01, 0x58, 0x00, 0x08, 0x01, 0x02, 0x00, 0x01, 0x02, 0x02, 0x00, 0x64};
    CHECK(letter(k_a, CLIENT, port, dat, sizeof dat, MON_XF_OPT_SEC, &why) == 1);
    CHECK(drop_answer(k_a, CLIENT, port));

    memset(&peer_session, 0, sizeof peer_session);
    peer_session.ops = &peer_ops;
    peer_session.peer_node = 102u;
    peer_session.any_peer_port = true;
    CHECK(xmsg_node_attach(&peer, &peer_session) == XMSG_OK);
    const uint32_t far = (100u << 16) | peer_session.local_port;

    /* One short message first: the reachability exchange is made and acknowledged. */
    CHECK(send_bytes(k_a, CLIENT, port, far, 0u, "HELLO") == 1);
    pump_peer();
    pass_time_peer(200u);
    CHECK(net_status == 0);
    CHECK(peer_got_count == 1);

    /* The peer hears nothing now; five 1032-byte messages, body byte 0 = 1..5. Each XFSND answers 1. */
    hold_to_peer = 1;
    static uint8_t body[LONG];
    for (int i = 0; i < LONG; i++) body[i] = (uint8_t)i;
    for (int m = 1; m <= MESSAGES; m++) {
        uint16_t msg = 0;
        uint32_t written = 0;
        body[0] = (uint8_t)m;
        CHECK(mon_xmsg_get(k_a, CLIENT, LONG, &msg) == 1);
        CHECK(mon_xmsg_write(k_a, CLIENT, 0u, body, LONG, 0, &written) == 1);
        CHECK(mon_xmsg_send(k_a, CLIENT, MON_XF_OPT_SEC, far, port) == 1);
    }
    pump_peer();
    CHECK(net_status == 0);
    /* What went on the line while the window was full: the first two messages' four frames only (a
     * first fragment 0Ah and a continuation 0Ch each). */
    {
        static byte_frame_rx held_rx;
        static uint8_t held_buf[XMSG_LAPB_N1 + 4];
        static Seen held;
        memset(&held, 0, sizeof held);
        CHECK(byte_frame_rx_init(&held_rx, held_buf, sizeof held_buf, true) == 0);
        note_frames_rx(&held_rx, &held, to_peer.buf, to_peer.len);
        CHECK(held.hdr_count == 4);
        for (int q = 0; q < held.hdr_count && q < 4; q++) CHECK(held.hdr_subtype[q] == ((q % 2) ? 0x0Cu : 0x0Au));
    }
    uint32_t acked = 0;
    CHECK(mon_xmsg_net(k_a)->unacknowledged(mon_xmsg_net(k_a)->ctx, 100u, &acked) == MESSAGES);

    /* The held bytes reach the peer; its acknowledgements open the window and the last two go. */
    hold_to_peer = 0;
    pump_peer();
    pass_time_peer(1000u);
    CHECK(net_status == 0);
    CHECK(peer_got_count == 1 + MESSAGES);
    for (int m = 1; m <= MESSAGES && m < peer_got_count; m++) CHECK(peer_first[m] == (uint8_t)m);
    CHECK(peer_got_len == LONG);
    CHECK(mon_xmsg_net(k_a)->unacknowledged(mon_xmsg_net(k_a)->ctx, 100u, &acked) == 0);

    mon_xmsg_net_destroy(net_a);
    mon_xmsg_stop(k_a);
}

/* A session of the host's own beside the link's (the COSMOS file-access client in sintranx) sends
 * only after the reachability exchange (mon_xmsg_net_node_reach). Live in sintranx fa_link_app
 * 2026-12-09 it sent at once: its letter went at Flags1 0000, the server's first answer made the
 * exchange, our count started again at 0, and the next request went at 0000 again; the server took
 * it for a repeat of the letter and dropped it. Here: the host session sends, a task on 100 answers
 * it, the host session sends again, and 100 must get both. */
static int host_got;
static void host_datagram(XmsgSession *s, const XmsgDatagram *dg, uint32_t now_ms)
{
    (void)s;
    (void)now_ms;
    if (!dg->repeat) host_got++;
}
static const XmsgSessionOps host_ops = {host_datagram, NULL, NULL, NULL, NULL, NULL};

static int host_send(XmsgNode *node, const XmsgSession *s, uint16_t dst_port, const char *text, uint32_t t)
{
    uint8_t *buf;
    size_t cap;
    XmsgSubhdr sub;
    const size_t len = strlen(text);
    if (xmsg_node_send_begin(node, &buf, &cap) != XMSG_OK) return 0;
    memcpy(buf, text, len);
    memset(&sub, 0, sizeof sub);
    sub.frame_flags = 0x82u; /* as the file-access client's request (sintranx fa_link_app capture) */
    sub.role = 0x84u;
    sub.dst_system = 100u;
    sub.dst_port = dst_port;
    sub.src_system = 901u;
    sub.src_port = s->local_port;
    sub.xmcsm = (uint16_t)len;
    if (xmsg_node_send_commit(node, 100u, &sub, len, t, NULL) != XMSG_OK) {
        xmsg_node_send_cancel(node);
        return 0;
    }
    return 1;
}

static void test_host_session_after_reach(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(nb, LU) == 1);

    /* No exchange yet: the first call asks, a later one gives the node. */
    XmsgNode *node = (XmsgNode *)&node;
    CHECK(mon_xmsg_net_node_reach(nb, 777u, &node) == -1 && node == NULL);
    int rc = mon_xmsg_net_node_reach(nb, 100u, &node);
    for (int i = 0; i < 40 && rc == 0; i++) {
        pass_two(na, nb, &t, 50u, &bad);
        rc = mon_xmsg_net_node_reach(nb, 100u, &node);
    }
    CHECK(rc == 1 && node != NULL);
    if (rc != 1) goto out;

    uint16_t pa = 0;
    CHECK(mon_xmsg_open(ka, SERVER, &pa) == 1);
    uint32_t ma = 0;
    CHECK(mon_xmsg_p2m(ka, SERVER, pa, &ma) == 1);
    const uint16_t wire_port = (uint16_t)(ma & 0xFFFFu); /* the wire port field is the magic's low word */
    XmsgSession hs;
    memset(&hs, 0, sizeof hs);
    hs.ops = &host_ops;
    hs.peer_node = 100u;
    host_got = 0;
    CHECK(xmsg_node_attach(node, &hs) == XMSG_OK);

    /* 1: the host session's first message reaches the task on 100. */
    CHECK(host_send(node, &hs, wire_port, "ONE!", t) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);
    MonXmsgReceived r;
    uint8_t got[16];
    uint32_t nread = 0;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, SERVER, 0u, pa, &r) == MON_XM_TNO);
    CHECK(mon_xmsg_read(ka, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 4u && memcmp(got, "ONE!", 4u) == 0);
    const uint32_t asker = r.sender_magic;
    CHECK(mon_xmsg_release(ka, SERVER) == 1);

    /* 2: the task answers: 100's first message to 901. */
    CHECK(send_bytes(ka, SERVER, pa, asker, 0u, "ANSWER") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(host_got == 1);

    /* 3: the host session's second message must reach the task too, not be taken for a repeat. */
    CHECK(host_send(node, &hs, wire_port, "TWO!", t) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, SERVER, 0u, pa, &r) == MON_XM_TNO);
    nread = 0;
    CHECK(mon_xmsg_read(ka, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 4u && memcmp(got, "TWO!", 4u) == 0);
    (void)mon_xmsg_release(ka, SERVER);
    CHECK(bad == 0);
    (void)xmsg_node_detach(node, &hs);
out:
    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 10: the line between two systems cut and given back (sintranx PLAN G2) ----
 * nd-lang docs/measurements/xmsg-link-drop-lane2-2026-12-12.md: two lane-2 SINTRANs (100 LANEA,
 * 200 LANEB), both ran START-LINK; the TCP line was cut for 224 s and given back. During the cut,
 * CONNECT-TO LANEB on A printed "UNSUCCESSFUL CONNECT: Remote system LANEB not available" (no frame
 * could go). When the line came back each side sent SABM by itself, 1.0 s and 1.1 s after the TCP
 * connection, UA both ways, then RR; nobody typed START-LINK again. 64 s later CONNECT-TO LANEA on
 * B went: 19h FFFF, 13h, the letter at 0000, "CONNECTION ESTABLISHED". */
static void test_line_cut_and_back(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(200u, test_atim2);
    mon_xmsg_set_name(ka, "LANEA");
    mon_xmsg_set_name(kb, "LANEB");
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_define_remote(ka, "LANEB", 200u, &why) == 1);
    CHECK(mon_xrout_define_remote(kb, "LANEA", 100u, &why) == 1);
    CHECK(mon_xrout_start_link(kb, LU, &why) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);

    uint16_t pb = 0, pa = 0;
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    const uint8_t nam[] = {0x00, 0x42, 0x00, 0x0A, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A', 'D', 'M', 0x00};
    CHECK(letter(kb, SERVER, pb, nam, sizeof nam, 0u, &why) == 1);
    const uint8_t nam_ok[] = {0x00, 0x00, 0x00, 0x00};
    CHECK(answer_is(kb, SERVER, pb, nam_ok, sizeof nam_ok));

    /* The cut: both transports gone, nothing more crosses. */
    CHECK(mon_xmsg_net_link_lost(na, LU) == 1);
    CHECK(mon_xmsg_net_link_lost(nb, LU) == 1);
    CHECK(mon_xmsg_net_link_lost(na, 0777u) == 0);
    ab.len = 0;
    ba.len = 0;
    CHECK(mon_xmsg_net_link_ready(na, LU) == 0 && mon_xmsg_net_link_ready(nb, LU) == 0);

    /* CONNECT-TO LANEB on A during the cut: the letter comes back with XRNRO 12 (CONNECT-TO: "Remote
     * system LANEB not available"), as with no link started (xmsg-command-lane2-2026-12-09.md section 5). */
    static const uint8_t k_letter[21] = {0x00, 0x41, 0x00, 0x11, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A',
                                         'D',  'M',  0x00, 0xFE, 0x05, 'L',  'A', 'N', 'E', 'B'};
    CHECK(letter(ka, CLIENT, pa, k_letter, sizeof k_letter, MON_XF_OPT_SEC, &why) == 1);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_ROU);
    uint8_t got[64];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == sizeof k_letter && got[1] == 12u);
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(ab.len == 0 && ba.len == 0);   /* the line is down: nothing was written */

    /* The line back: each side sends SABM by itself; the link is up again with no START-LINK. */
    CHECK(mon_xmsg_net_link_back(na, LU, t) == 1);
    CHECK(mon_xmsg_net_link_back(nb, LU, t) == 1);
    CHECK(mon_xmsg_net_link_back(na, 0777u, t) == 0);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);

    /* CONNECT-TO again: the letter crosses and *TADADM on B gets it. */
    CHECK(letter(ka, CLIENT, pa, k_letter, sizeof k_letter, MON_XF_OPT_SEC, &why) == 1);
    int st_a = 1, st_b = 1;
    const char *why_a = "", *why_b = "";
    pump_ab(na, nb, t, &st_a, &why_a, &st_b, &why_b);
    pass_two(na, nb, &t, 500u, &bad);
    CHECK(st_a == 1 && st_b == 1);
    if (st_a != 1) printf("A stopped: %s\n", why_a);
    if (st_b != 1) printf("B stopped: %s\n", why_b);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_ROU && r.length == sizeof k_letter);
    CHECK(bad == 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 11: the line cut while a letter waits for its acknowledgement (sintranx PLAN G2) ----
 * nd-lang docs/measurements/xmsg-link-cut-with-letter-lane2-2026-12-12.md: lane 2 (100) sent a letter
 * to 901 that got no XMSG acknowledgement, then the TCP line was cut, 5 s (boots M, N, P) or 15 s
 * (boot Q) after the letter. In all four XMSG-COMMAND printed "Remote system is not accessible" (the
 * text of a resend give-up, whose letter comes back XMTRE with XERNA: xmsg-repeat-resend-2026-12-07.md
 * section 3) about 25 s after the letter, during the cut, so the time runs from the letter, not from
 * the cut. The letter was never sent again after the line came back (120 s watched). */
static void test_line_cut_with_letter(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);

    uint16_t pa = 0, pb = 0;
    uint32_t mb = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    /* One letter first: the reachability exchange is made and the letter acknowledged. */
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "FIRST") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    (void)mon_xmsg_release(kb, SERVER);

    /* The second letter goes on the line and gets no acknowledgement (901 never hears it). */
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "LOST!") == 1);
    ab.len = 0;
    const uint32_t letter_ms = t;
    /* 5 s with the line silent both ways: LAPB repeats of the frame do not reach 901 either. */
    while (t < letter_ms + 5000u) {
        t += 50u;
        CHECK(mon_xmsg_net_tick(na, t, &why) == 1);
        CHECK(mon_xmsg_net_tick(nb, t, &why) == 1);
        ab.len = 0;
        ba.len = 0;
    }

    /* The cut, 5 s after the letter. Nothing stops; the letter is not yet back. */
    CHECK(mon_xmsg_net_link_lost(na, LU) == 1);
    CHECK(mon_xmsg_net_link_lost(nb, LU) == 1);
    while (t < letter_ms + 24000u) {
        t += 50u;
        CHECK(mon_xmsg_net_tick(na, t, &why) == 1);
        CHECK(mon_xmsg_net_tick(nb, t, &why) == 1);
    }
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) <= 0);
    /* About 25 s after the letter it comes back to its port: XMTRE, XERNA, the bytes unchanged. */
    while (t < letter_ms + 26000u) {
        t += 50u;
        CHECK(mon_xmsg_net_tick(na, t, &why) == 1);
    }
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE);
    CHECK(r.status == MON_XE_RNA && r.length == 5u);
    uint8_t got[8];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "LOST!", 5u) == 0);
    (void)mon_xmsg_release(ka, CLIENT);
    CHECK(ab.len == 0 && ba.len == 0);   /* nothing could go on the cut line */

    /* The line back: the link comes up again, and the letter is never sent again. */
    CHECK(mon_xmsg_net_link_back(na, LU, t) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 30000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) <= 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 12: the line back before the letters of the cut are returned (sintranx PLAN G2) ----
 * nd-lang docs/measurements/xmsg-link-cut-with-letter-lane2-2026-12-12.md boot R (one letter, cut 2 s
 * after it, line back 10 s after it: the same bytes and Flags1 again 19.90 s after the first send, ACKed,
 * no error) and boot S (two letters on the line at once, Flags1 0000 and 0001: both resent in the same
 * order with the same Flags1 and bytes after the line came back). */
static void test_line_back_before_return(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    ba.len = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    CHECK(mon_xmsg_net_link_add(nb, LU, &iob) == 1);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    CHECK(mon_xrout_start_link(kb, LU, &why) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);

    uint16_t pa = 0, pb = 0;
    uint32_t mb = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "FIRST") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    (void)mon_xmsg_release(kb, SERVER);

    /* Two letters on the line at once; 901 hears neither. */
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "LOST1") == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "LOST2") == 1);
    ab.len = 0;
    const uint32_t letter_ms = t;
    while (t < letter_ms + 2000u) {
        t += 50u;
        CHECK(mon_xmsg_net_tick(na, t, &why) == 1);
        CHECK(mon_xmsg_net_tick(nb, t, &why) == 1);
        ab.len = 0;
        ba.len = 0;
    }
    /* The cut 2 s after the letters, the line back 10 s after them. */
    CHECK(mon_xmsg_net_link_lost(na, LU) == 1);
    CHECK(mon_xmsg_net_link_lost(nb, LU) == 1);
    while (t < letter_ms + 10000u) {
        t += 50u;
        CHECK(mon_xmsg_net_tick(na, t, &why) == 1);
        CHECK(mon_xmsg_net_tick(nb, t, &why) == 1);
    }
    CHECK(ab.len == 0 && ba.len == 0);
    CHECK(mon_xmsg_net_link_back(na, LU, t) == 1);
    CHECK(mon_xmsg_net_link_back(nb, LU, t) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1);
    /* Up again, and nothing resent before 19.9 s after the first send. */
    pass_two(na, nb, &t, letter_ms + 19800u - t, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) <= 0);
    /* At 19.9 s both again, in the old order; no error back on A, and a long wait sends nothing more. */
    pass_two(na, nb, &t, 1000u, &bad);
    CHECK(bad == 0);
    uint8_t got[8];
    uint32_t nread = 0;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "LOST1", 5u) == 0);
    (void)mon_xmsg_release(kb, SERVER);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) == MON_XM_TNO);
    CHECK(mon_xmsg_read(kb, SERVER, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "LOST2", 5u) == 0);
    (void)mon_xmsg_release(kb, SERVER);
    pass_two(na, nb, &t, 30000u, &bad);
    CHECK(bad == 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) <= 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(kb, SERVER, 0u, pb, &r) <= 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

#define RESEND_TEST_MS 19900u   /* nd-lang xmsg-repeat-resend-2026-12-07.md section 3 */

/* ---- part 13: a letter without its acknowledgement on a line that stays up ----
 * nd-lang docs/measurements/xmsg-repeat-resend-2026-12-07.md section 3: lane 2 (100) sent a datagram to
 * 901, whose LAPB took every frame but which never sent the XMSG acknowledgement. Lane 2 sent the same
 * bytes at the same Flags1 four times, 19.83-19.93 s apart, each in a new LAPB I-frame; about 20 s after
 * the last one (79.7 s after the first) the letter came back to its port as XMTRE with XERNA (-25), with
 * nothing on the wire; the next datagram to 901 began with a 19h FFFF again. The far end here is a bare
 * LAPB link as system 901 that answers the reachability request with a 13h and acknowledges nothing at
 * the XMSG level, as the capture program did. */
static LapbLink raw;
static byte_frame_rx raw_rx;
static uint8_t raw_rx_buf[XMSG_LAPB_N1 + 4];
static int raw_data_count;
static uint32_t raw_data_ms[16];
static uint16_t raw_data_flags1[16];
static uint8_t raw_data_body[16][16];
static size_t raw_data_len[16];
static int raw_reach_count;
static uint32_t raw_reach_ms[8];
static uint32_t raw_now;

static void raw_info(void *ctx, const uint8_t *info, size_t len)
{
    (void)ctx;
    XmsgDatagram dg;
    if (xmsg_dg_parse(info, len, &dg) != XMSG_OK) return;
    if (dg.hdr.subtype == SINTRAN_SUBTYPE_REACH_REQUEST) {
        if (raw_reach_count < 8) raw_reach_ms[raw_reach_count] = raw_now;
        raw_reach_count++;
        uint8_t *out = NULL;
        size_t cap = 0;
        if (lapb_tx_reserve(&raw, &out, &cap) != XMSG_OK) return;
        const size_t n = xmsg_dg_write_short(out, (uint8_t)SINTRAN_SUBTYPE_REACH_REPLY, dg.hdr.src_node, 901u,
                                             dg.hdr.flags1, 0x0001u);
        if (lapb_tx_commit(&raw, n, raw_now) != XMSG_OK) lapb_tx_cancel(&raw);
        return;
    }
    if (dg.hdr.subtype != SINTRAN_SUBTYPE_DATA || raw_data_count >= 16) return;
    raw_data_ms[raw_data_count] = raw_now;
    raw_data_flags1[raw_data_count] = dg.hdr.flags1;
    raw_data_len[raw_data_count] = dg.body_len < 16u ? dg.body_len : 16u;
    memcpy(raw_data_body[raw_data_count], dg.body, raw_data_len[raw_data_count]);
    raw_data_count++;
}

/* Bytes from A to the bare link, and its frames back to A, until both are quiet. */
static void raw_pump(MonXmsgNet *na, uint32_t t, int *bad)
{
    const char *why = "";
    raw_now = t;
    for (int round = 0; round < 50; round++) {
        int moved = 0;
        if (ab.len) {
            uint8_t tmp[sizeof ab.buf];
            const size_t n = ab.len;
            memcpy(tmp, ab.buf, n);
            ab.len = 0;
            size_t off = 0;
            while (off < n) {
                size_t used = 0;
                const byte_frame_rx_status st = byte_frame_rx_feed(&raw_rx, tmp + off, n - off, &used);
                off += used;
                if (st != BYTE_FRAME_RX_FRAME) continue;
                size_t flen = 0;
                const uint8_t *f = byte_frame_rx_frame(&raw_rx, &flen);
                if (f) (void)lapb_rx_frame(&raw, f, flen, t);
            }
            moved = 1;
        }
        uint8_t frame[XMSG_LAPB_N1 + 4];
        int fl;
        while ((fl = lapb_pull_tx(&raw, frame, sizeof frame)) > 0) {
            uint8_t enc[2 * (XMSG_LAPB_N1 + 8)];
            const size_t el = byte_frame_encode_accm(frame, (size_t)fl, BYTE_FRAME_ACCM_NONE, true, enc, sizeof enc);
            if (mon_xmsg_net_input(na, LU, enc, el, t, &why) != 1) *bad = 1;
            moved = 1;
        }
        if (!moved) break;
    }
    if (*bad) printf("net stop: %s\n", why);
}

static void raw_pass(MonXmsgNet *na, uint32_t *t, uint32_t ms, int *bad)
{
    const char *why = "";
    const uint32_t end = *t + ms;
    while (*t < end) {
        *t += 50u;
        raw_now = *t;
        (void)lapb_tick(&raw, *t);
        if (mon_xmsg_net_tick(na, *t, &why) != 1) {
            *bad = 1;
            printf("net stop: %s\n", why);
        }
        raw_pump(na, *t, bad);
    }
}

static void test_resend_on_an_up_line(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    raw_data_count = 0;
    raw_reach_count = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);   /* for a port word on 901 only; never on the line */
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    LapbConfig lc;
    lapb_config_default(&lc, 901u);
    CHECK(lapb_init(&raw, &lc, NULL, raw_info, NULL) == XMSG_OK);
    CHECK(byte_frame_rx_init(&raw_rx, raw_rx_buf, sizeof raw_rx_buf, true) == 0);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);

    uint16_t pa = 0, pb = 0;
    uint32_t mb = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "LOST!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(raw_reach_count == 1 && raw_data_count == 1);
    const uint32_t first_ms = raw_data_ms[0];

    /* 79 s: three resends, nothing back on the port yet. */
    raw_pass(na, &t, first_ms + 79000u - t, &bad);
    CHECK(bad == 0);
    CHECK(raw_data_count == 4);
    for (int i = 1; i < raw_data_count && i < 4; i++) {
        const uint32_t gap = raw_data_ms[i] - raw_data_ms[i - 1];
        CHECK(gap >= RESEND_TEST_MS && gap < RESEND_TEST_MS + 100u);
        CHECK(raw_data_flags1[i] == raw_data_flags1[0]);
        CHECK(raw_data_len[i] == 5u && memcmp(raw_data_body[i], "LOST!", 5u) == 0);
    }
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) <= 0);

    /* RESEND_MS after the last copy: back on its port, XMTRE with XERNA, the bytes unchanged; nothing
     * more on the wire. */
    raw_pass(na, &t, 1500u, &bad);
    CHECK(bad == 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE);
    CHECK(r.status == MON_XE_RNA && r.length == 5u);
    uint8_t got[8];
    uint32_t nread = 0;
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "LOST!", 5u) == 0);
    (void)mon_xmsg_release(ka, CLIENT);
    raw_pass(na, &t, 30000u, &bad);
    CHECK(raw_data_count == 4 && raw_reach_count == 1);

    /* The next letter to 901 begins with the reachability request again, on the same link. */
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "NEXT!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(bad == 0);
    CHECK(raw_reach_count == 2 && raw_data_count == 5);
    CHECK(raw_data_count == 5 && raw_reach_ms[1] <= raw_data_ms[4] && raw_data_len[4] == 5u &&
          memcmp(raw_data_body[4], "NEXT!", 5u) == 0);

    /* Section 4 (runs B and E): 901's own 19h FFFF while a letter waits for its acknowledgement, 8 s
     * after it (run E: 1168.053 the letter, 1195.909 the 19h, after one resend). Lane 2 answers 13h and
     * the letter comes back at once, XMTRE with XERNA, and is not sent again; the next datagram carries
     * Flags1 0000 with no 19h of its own in front. */
    /* NEXT! gets no acknowledgement either: its three resends, then it is back. */
    raw_pass(na, &t, 81000u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA);
    (void)mon_xmsg_release(ka, CLIENT);
    CHECK(raw_data_count == 8);
    /* A letter of its own makes the exchange again; it is acknowledged by nobody but goes first. */
    const int data_before = raw_data_count;
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "WAIT!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 8000u, &bad);
    CHECK(raw_data_count == data_before + 1);
    {
        uint8_t *out = NULL;
        size_t cap = 0;
        CHECK(lapb_tx_reserve(&raw, &out, &cap) == XMSG_OK);
        const size_t n = xmsg_dg_write_short(out, (uint8_t)SINTRAN_SUBTYPE_REACH_REQUEST, 100u, 901u, 0xFFFFu, 0x0001u);
        CHECK(lapb_tx_commit(&raw, n, t) == XMSG_OK);
    }
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(bad == 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE);
    CHECK(r.status == MON_XE_RNA && r.length == 5u);
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 5u && memcmp(got, "WAIT!", 5u) == 0);
    (void)mon_xmsg_release(ka, CLIENT);
    raw_pass(na, &t, 45000u, &bad);
    CHECK(raw_data_count == data_before + 1);
    const int reach_before = raw_reach_count;
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "AFTER") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(bad == 0);
    CHECK(raw_reach_count == reach_before && raw_data_count == data_before + 2);
    CHECK(raw_data_count == data_before + 2 && raw_data_flags1[data_before + 1] == 0x0000u &&
          memcmp(raw_data_body[data_before + 1], "AFTER", 5u) == 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 14: two letters without their acknowledgement on a line that stays up ----
 * nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 5, run A2: two XMSG-COMMAND programs on
 * lane 2 (100), on the console and terminal 2, each sent DEFINE-SYSTEM-ROUTE to 901, whose LAPB took
 * every frame but which acknowledged nothing. The two letters left together (64.341, Flags1 0000 and
 * 0001), were sent again together 19.8-19.9 s apart three times (84.176, 104.107, 124.040), each time in
 * the order first sent, and nothing more went on the wire; both programs then printed "Remote system is
 * not accessible" (XERNA). */
static void test_two_letters_give_up_together(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    raw_data_count = 0;
    raw_reach_count = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    LapbConfig lc;
    lapb_config_default(&lc, 901u);
    CHECK(lapb_init(&raw, &lc, NULL, raw_info, NULL) == XMSG_OK);
    CHECK(byte_frame_rx_init(&raw_rx, raw_rx_buf, sizeof raw_rx_buf, true) == 0);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);

    const MonXmsgTask second = (MonXmsgTask)77u;   /* the program on terminal 2 */
    uint16_t pa = 0, pc = 0, pb = 0;
    uint32_t mb = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    CHECK(mon_xmsg_open(ka, second, &pc) == 1);
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "ONE!!") == 1);
    CHECK(send_bytes(ka, second, pc, mb, MON_XF_OPT_SEC, "TWO!!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(raw_data_count == 2);
    const uint32_t first_ms = raw_data_ms[0];
    raw_pass(na, &t, first_ms + 79000u - t, &bad);
    CHECK(bad == 0);
    CHECK(raw_data_count == 8);
    for (int i = 0; i < raw_data_count && i < 8; i++) {
        CHECK(memcmp(raw_data_body[i], (i % 2) ? "TWO!!" : "ONE!!", 5u) == 0);
        CHECK(raw_data_flags1[i] == raw_data_flags1[i % 2]);
        if (i >= 2) {
            const uint32_t gap = raw_data_ms[i] - raw_data_ms[i - 2];
            CHECK(gap >= RESEND_TEST_MS && gap < RESEND_TEST_MS + 100u);
        }
    }
    raw_pass(na, &t, 1500u, &bad);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, CLIENT);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, second, 0u, pc, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, second);
    raw_pass(na, &t, 30000u, &bad);
    CHECK(bad == 0 && raw_data_count == 8);

    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 15: a letter of a cut line given back, on a line that then acknowledges nothing ----
 * nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 6. Run C: the letter at 66.570,
 * the line cut 2 s after it for 5 s, then up again with nothing acknowledged: the same letter at 86.478,
 * 106.312 and 126.244 (19.9 s apart, from the first send), no 19h in front, nothing more; XMSG-COMMAND
 * printed "Remote system is not accessible". Run D: the same cut, then 5 s after LAPB was up the other
 * side's 19h FFFF: lane 2 answered 13h, never sent the letter again, and XMSG-COMMAND printed "Remote
 * system is not accessible". */
static void raw_cut_start(MonXmsg **ka, MonXmsg **kb, MonXmsgNet **na, uint16_t *pa, uint32_t *mb, uint32_t *t,
                          uint32_t *first_ms, int *bad, uint32_t cut_ms)
{
    const char *why = "";
    ab.len = 0;
    raw_data_count = 0;
    raw_reach_count = 0;
    *ka = mon_xmsg_start(100u, test_atim2);
    *kb = mon_xmsg_start(901u, test_atim2);
    *na = mon_xmsg_net_create(*ka);
    static MonXmsgLinkIo ioa;
    ioa.ctx = &ab;
    ioa.write = pipe_write;
    CHECK(mon_xmsg_net_link_add(*na, LU, &ioa) == 1);
    LapbConfig lc;
    lapb_config_default(&lc, 901u);
    CHECK(lapb_init(&raw, &lc, NULL, raw_info, NULL) == XMSG_OK);
    CHECK(byte_frame_rx_init(&raw_rx, raw_rx_buf, sizeof raw_rx_buf, true) == 0);
    CHECK(mon_xrout_start_link(*ka, LU, &why) == 1);
    raw_pump(*na, *t, bad);
    raw_pass(*na, t, 1000u, bad);
    CHECK(mon_xmsg_net_link_ready(*na, LU) == 1);
    uint16_t pb = 0;
    CHECK(mon_xmsg_open(*ka, CLIENT, pa) == 1);
    CHECK(mon_xmsg_open(*kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(*kb, SERVER, pb, mb) == 1);
    CHECK(send_bytes(*ka, CLIENT, *pa, *mb, MON_XF_OPT_SEC, "LOST!") == 1);
    raw_pump(*na, *t, bad);
    raw_pass(*na, t, 200u, bad);
    CHECK(raw_reach_count == 1 && raw_data_count == 1);
    *first_ms = raw_data_ms[0];
    /* the cut 2 s after the letter, cut_ms long */
    raw_pass(*na, t, *first_ms + 2000u - *t, bad);
    CHECK(mon_xmsg_net_link_lost(*na, LU) == 1);
    const uint32_t cut_end = *t + cut_ms;
    while (*t < cut_end) {
        *t += 50u;
        if (mon_xmsg_net_tick(*na, *t, &why) != 1) *bad = 1;
        ab.len = 0;
    }
    CHECK(lapb_init(&raw, &lc, NULL, raw_info, NULL) == XMSG_OK);
    CHECK(byte_frame_rx_init(&raw_rx, raw_rx_buf, sizeof raw_rx_buf, true) == 0);
    CHECK(mon_xmsg_net_link_back(*na, LU, *t) == 1);
    raw_pump(*na, *t, bad);
    raw_pass(*na, t, 1000u, bad);
    CHECK(mon_xmsg_net_link_ready(*na, LU) == 1);
}

static void test_cut_letter_given_back_to_its_end(void)
{
    int bad = 0;
    uint32_t t = 0, mb = 0, first_ms = 0;
    uint16_t pa = 0;
    MonXmsg *ka = NULL, *kb = NULL;
    MonXmsgNet *na = NULL;
    raw_cut_start(&ka, &kb, &na, &pa, &mb, &t, &first_ms, &bad, 5000u);
    /* run C: the three resends from the first send's timer, no 19h, nothing back before the last + 19.9 s */
    raw_pass(na, &t, first_ms + 79000u - t, &bad);
    CHECK(bad == 0);
    CHECK(raw_data_count == 4 && raw_reach_count == 1);
    for (int i = 1; i < raw_data_count && i < 4; i++) {
        const uint32_t from_first = raw_data_ms[i] - first_ms;
        CHECK(from_first >= (uint32_t)i * RESEND_TEST_MS && from_first < (uint32_t)i * RESEND_TEST_MS + 300u);
        CHECK(raw_data_flags1[i] == raw_data_flags1[0] && memcmp(raw_data_body[i], "LOST!", 5u) == 0);
    }
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) <= 0);
    raw_pass(na, &t, 2000u, &bad);
    CHECK(bad == 0);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, CLIENT);
    raw_pass(na, &t, 30000u, &bad);
    CHECK(bad == 0 && raw_data_count == 4);
    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

static void test_cut_letter_given_back_on_their_19h(void)
{
    int bad = 0;
    uint32_t t = 0, mb = 0, first_ms = 0;
    uint16_t pa = 0;
    MonXmsg *ka = NULL, *kb = NULL;
    MonXmsgNet *na = NULL;
    raw_cut_start(&ka, &kb, &na, &pa, &mb, &t, &first_ms, &bad, 5000u);
    /* run D: 5 s after the line is up, the other side's 19h FFFF */
    raw_pass(na, &t, 4000u, &bad);
    CHECK(raw_data_count == 1);
    {
        uint8_t *out = NULL;
        size_t cap = 0;
        CHECK(lapb_tx_reserve(&raw, &out, &cap) == XMSG_OK);
        const size_t n = xmsg_dg_write_short(out, (uint8_t)SINTRAN_SUBTYPE_REACH_REQUEST, 100u, 901u, 0xFFFFu, 0x0001u);
        CHECK(lapb_tx_commit(&raw, n, t) == XMSG_OK);
    }
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, CLIENT);
    raw_pass(na, &t, 90000u, &bad);
    CHECK(bad == 0 && raw_data_count == 1);
    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 16: the line back after the letter's resend time, before its 25 s return ----
 * nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 7, run E2: the letter at 78.833,
 * the line cut 2 s after it for 20 s; the resend time (19.9 s) passed during the cut. The TCP line was
 * back at 101.072 and XMSG-COMMAND's "Remote system is not accessible" was on the console by 101.224,
 * before lane 2's SABM (101.226): the letter went back with XERNA as the line returned, 22.4 s after it
 * was sent, and was never sent again (120 s watched), no 19h either. Run F2 (cut 30 s): the error 24.97 s
 * after the letter, during the cut. */
static void test_cut_letter_back_after_its_resend_time(void)
{
    int bad = 0;
    uint32_t t = 0, mb = 0, first_ms = 0;
    uint16_t pa = 0;
    MonXmsg *ka = NULL, *kb = NULL;
    MonXmsgNet *na = NULL;
    raw_cut_start(&ka, &kb, &na, &pa, &mb, &t, &first_ms, &bad, 20000u);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, CLIENT);
    raw_pass(na, &t, 120000u, &bad);
    CHECK(bad == 0 && raw_data_count == 1 && raw_reach_count == 1);
    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* ---- part 17: a second letter 10 s after the first, neither acknowledged ----
 * nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 8, run G: the first letter at
 * 78.820, the second at 88.639 (9.8 s later); both sent again together at 98.670, 118.616 and 138.511,
 * the first then the second, at their own Flags1: the second's first resend came 10.0 s after it was sent,
 * at the first letter's time. Nothing more went on the wire; both programs printed "Remote system is not
 * accessible". */
static void test_second_letter_on_the_first_letters_timer(void)
{
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    ab.len = 0;
    raw_data_count = 0;
    raw_reach_count = 0;
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    CHECK(mon_xmsg_net_link_add(na, LU, &ioa) == 1);
    LapbConfig lc;
    lapb_config_default(&lc, 901u);
    CHECK(lapb_init(&raw, &lc, NULL, raw_info, NULL) == XMSG_OK);
    CHECK(byte_frame_rx_init(&raw_rx, raw_rx_buf, sizeof raw_rx_buf, true) == 0);
    CHECK(mon_xrout_start_link(ka, LU, &why) == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 1000u, &bad);
    CHECK(mon_xmsg_net_link_ready(na, LU) == 1);
    const MonXmsgTask second = (MonXmsgTask)77u;
    uint16_t pa = 0, pc = 0, pb = 0;
    uint32_t mb = 0;
    CHECK(mon_xmsg_open(ka, CLIENT, &pa) == 1);
    CHECK(mon_xmsg_open(ka, second, &pc) == 1);
    CHECK(mon_xmsg_open(kb, SERVER, &pb) == 1);
    CHECK(mon_xmsg_p2m(kb, SERVER, pb, &mb) == 1);
    CHECK(send_bytes(ka, CLIENT, pa, mb, MON_XF_OPT_SEC, "ONE!!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 9800u, &bad);
    CHECK(send_bytes(ka, second, pc, mb, MON_XF_OPT_SEC, "TWO!!") == 1);
    raw_pump(na, t, &bad);
    raw_pass(na, &t, 200u, &bad);
    CHECK(raw_data_count == 2);
    const uint32_t first_ms = raw_data_ms[0];
    raw_pass(na, &t, first_ms + 79000u - t, &bad);
    CHECK(bad == 0);
    CHECK(raw_data_count == 8);
    for (int i = 2; i < raw_data_count && i < 8; i++) {
        CHECK(memcmp(raw_data_body[i], (i % 2) ? "TWO!!" : "ONE!!", 5u) == 0);
        CHECK(raw_data_flags1[i] == raw_data_flags1[i % 2]);
        const uint32_t k = (uint32_t)(i / 2);
        const uint32_t from_first = raw_data_ms[i] - first_ms;
        CHECK(from_first >= k * RESEND_TEST_MS && from_first < k * RESEND_TEST_MS + 300u);
    }
    raw_pass(na, &t, 1500u, &bad);
    CHECK(bad == 0);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, CLIENT);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, second, 0u, pc, &r) == MON_XM_TRE && r.status == MON_XE_RNA && r.length == 5u);
    (void)mon_xmsg_release(ka, second);
    raw_pass(na, &t, 30000u, &bad);
    CHECK(bad == 0 && raw_data_count == 8);
    mon_xmsg_net_destroy(na);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

int main(void)
{
    test_against_capture_node();
    test_two_kernels();
    test_two_kernels_ethernet();
    test_host_start();
    test_connect_to_remote();
    test_long_message();
    test_xsgsy_about_this_system();
    test_closed_port();
    test_full_window();
    test_host_session_after_reach();
    test_line_cut_and_back();
    test_line_cut_with_letter();
    test_line_back_before_return();
    test_resend_on_an_up_line();
    test_two_letters_give_up_together();
    test_cut_letter_given_back_to_its_end();
    test_cut_letter_given_back_on_their_19h();
    test_cut_letter_back_after_its_resend_time();
    test_second_letter_on_the_first_letters_timer();
    printf("test_xmsg_net: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
