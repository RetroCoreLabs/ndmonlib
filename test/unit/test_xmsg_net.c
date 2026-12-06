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
 */
#include "mon_xmsg_net.h"
#include "libxmsg/xmsg.h"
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
    int count;
    XmsgSubhdr sub[16];
    uint8_t body[16][64];
    size_t body_len[16];
    uint16_t length_word[16];
} Seen;

static byte_frame_rx seen_rx;
static uint8_t seen_rx_buf[XMSG_LAPB_N1 + 4];

static void note_frames(Seen *s, const uint8_t *bytes, size_t len)
{
    size_t off = 0;
    while (off < len) {
        size_t used = 0;
        const byte_frame_rx_status st = byte_frame_rx_feed(&seen_rx, bytes + off, len - off, &used);
        off += used;
        if (st != BYTE_FRAME_RX_FRAME) continue;
        size_t flen = 0;
        const uint8_t *f = byte_frame_rx_frame(&seen_rx, &flen);
        if (!f || flen < 2u + SINTRAN_HDR_SIZE || (f[1] & 1u) != 0u) continue;   /* I frames only */
        XmsgDatagram dg;
        if (xmsg_dg_parse(f + 2, flen - 2u, &dg) != XMSG_OK || !dg.has_subhdr || s->count >= 16) continue;
        s->sub[s->count] = dg.sub;
        s->body_len[s->count] = dg.body_len < 64u ? dg.body_len : 64u;
        memcpy(s->body[s->count], dg.body, s->body_len[s->count]);
        s->length_word[s->count] = (uint16_t)((f[12] << 8) | f[13]);   /* the header length word, frame offset 12 */
        s->count++;
    }
}

/* ---- the far end of part 1: a bare libxmsg node, system 901, one session ---- */
static XmsgNode peer;
static Pipe to_a, to_peer;
static XmsgSession peer_session;
static uint8_t peer_got[64];
static size_t peer_got_len;
static int peer_got_count;

static void peer_datagram(XmsgSession *s, const XmsgDatagram *dg, uint32_t now_ms)
{
    (void)s;
    (void)now_ms;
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

/* A letter from the task's port to XROUT; XROUT serves it. Returns mon_xrout_serve's answer. */
static int letter(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *b, uint32_t n, uint32_t options,
                  const char **why)
{
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k, task, 64u, &msg) == 1);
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

/* A message of n bytes from the task's port to magic with options. */
static int send_bytes(MonXmsg *k, MonXmsgTask task, uint16_t port, uint32_t magic, uint32_t options,
                      const char *text)
{
    uint16_t msg = 0;
    uint32_t written = 0;
    CHECK(mon_xmsg_get(k, task, 64u, &msg) == 1);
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

    /* DEF-REMOTE,,D901 901 */
    const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '1', 0x02, 0x02, 0x03, 0x85};
    CHECK(letter(k_a, CLIENT, port, drn, sizeof drn, MON_XF_OPT_SEC, &why) == 1);
    const uint8_t drn_reply[] = {0x01, 0x00, 0x00, 0x00};
    CHECK(answer_is(k_a, CLIENT, port, drn_reply, sizeof drn_reply));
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

    /* XSDSY is not measured: stops by name. */
    const uint8_t dsy[] = {0x01, 0x4A, 0x00, 0x00};
    CHECK(letter(k_a, CLIENT, port, dsy, sizeof dsy, MON_XF_OPT_SEC, &why) == MON_XMSG_NOT_BUILT);
    CHECK(strstr(why, "XSDSY") != NULL);
    {   /* take the letter back out of XROUT's hands for the rest of the test */
        CHECK(mon_xmsg_route_discard(k_a) == 1);
    }

    /* The far end's session, its port word minted by libxmsg (00DDh in the MONYQ run). */
    memset(&peer_session, 0, sizeof peer_session);
    peer_session.ops = &peer_ops;
    peer_session.peer_node = 100u;
    CHECK(xmsg_node_attach(&peer, &peer_session) == XMSG_OK);
    const uint16_t far_port = peer_session.local_port;
    const uint32_t far = (901u << 16) | far_port;

    /* Before the other side's reachability request: stops by name. */
    CHECK(send_bytes(k_a, CLIENT, port, far, 0u, "SND000") == MON_XMSG_NOT_BUILT);
    CHECK(strstr(mon_xmsg_why(k_a), "reachability") != NULL);
    CHECK(mon_xmsg_release(k_a, CLIENT) == 1);

    CHECK(xmsg_node_send_reach(&peer, 100u, now_ms) == XMSG_OK);
    pump_peer();
    pass_time_peer(200u);

    /* The four XFSND forms (MONYQ section 3): 82 and the role per option, XMCSM the length. */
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
    }
    CHECK(net_status == 0);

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

    /* A frame to a port that is not open here: stops by name. */
    CHECK(xmsg_node_send_begin(&peer, &body, &cap) == XMSG_OK);
    memcpy(body, "NOPORT", 6u);
    XmsgSubhdr sub2 = {0x82u, 0x00u, 100u, 0x7F01u, 901u, far_port, 6u};
    CHECK(xmsg_node_send_commit(&peer, 100u, &sub2, 6u, now_ms, NULL) == XMSG_OK);
    pump_peer();
    CHECK(net_status == MON_XMSG_NOT_BUILT);
    CHECK(net_why != NULL && strstr(net_why, "not open") != NULL);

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

    /* Each host sends the reachability request the other side needs (the capture node's part in
     * the MONYQ run). */
    CHECK(mon_xmsg_net_send_reach(na, LU, t) == 1);
    CHECK(mon_xmsg_net_send_reach(nb, LU, t) == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 200u, &bad);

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

    /* The answer, to the last sender (A D = -1). */
    CHECK(send_bytes(kb, SERVER, pb, 0xFFFFFFFFu, 0u, "WORLD!") == 1);
    pump_two(na, nb, t, &bad);
    pass_two(na, nb, &t, 100u, &bad);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, pa, &r) == MON_XM_TNO);
    CHECK(r.sender_magic == mb && r.length == 6u);
    CHECK(mon_xmsg_read(ka, CLIENT, got, sizeof got, 0, &nread) == 1 && nread == 6u && memcmp(got, "WORLD!", 6u) == 0);
    CHECK(bad == 0);

    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

int main(void)
{
    test_against_capture_node();
    test_two_kernels();
    printf("test_xmsg_net: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
