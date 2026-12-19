/*
 * mon_xmsg_net.c - links from the XMSG kernel to other systems over libxmsg (mon_xmsg_net.h).
 *
 * Each link is one libxmsg node (framing, LAPB, datagram numbers, acknowledgements). The node is
 * set up so that ndmonlib's kernel, not libxmsg, decides about every datagram:
 *  - reject_closed_ports on, with the port_open callback: before a data frame is acknowledged,
 *    the node asks the kernel (mon_xmsg_net_port_open) whether its port word is open here. Open:
 *    acknowledged and given to the kernel. Not open: refused with a 14-byte error frame (subtype
 *    07, Flags1 the refused frame's own, Flags2 FFEDh XEIMA) and no acknowledgement, as real
 *    SINTRAN III systems answer it (NDInsight SINTRAN/XMSG/DOC/captures/TRIO-SEQUENCE-2026-08-11,
 *    four NetErr FFED at the refused frame's Flags1, none acknowledged); the kernel never sees it
 *    (BUGS.md M79 item 6; the frame: D100's TADADM FD poll to a dead TAD port, nd-lang
 *    docs/measurements/d100-copy-connect-to-2026-12-09.md fault 2).
 *  - answer_routing and answer_names off: every datagram for port 0 (letters, XSGSY and XSGNI
 *    questions) comes to on_letter and goes to ndmonlib's XROUT (mon_xmsg_net_letter), which serves
 *    the measured letters and stops by name on the rest.
 *  - the reachability exchange: the first time a message waits for a system, this side sends a
 *    reachability request itself and holds the message until the reply (or the other side's own
 *    request) came; then it goes at Flags1 0000. Measured on lane 2 in two boots
 *    (nd-lang docs/measurements/xmsg-remote-hdlc-2-2026-12-06.md section 5). An idle link sends
 *    nothing (634 s idle in boot 2).
 *  - a full send window: a message the link has no room for waits in the same queue and goes, in
 *    the order sent, when the peer's acknowledgement opens the window; the sending call answers at
 *    once (net_send, flush_waiting).
 * One session per link (attached once the link is ready) only hears the acknowledgements and the
 * error frames of that peer; a data frame that happens to match its minted port word is given to
 * the kernel like any other.
 *
 * Measured on lane 2, nd-lang docs/measurements/xmsg-remote-hdlc-2026-12-06.md (probe MONYQ) and
 * xmsg-remote-hdlc-2-2026-12-06.md (probes MONYR, MONYS, XMSG-COMMAND's DEFINE-SYSTEM-ROUTE).
 */
#include "mon_xmsg_net.h"
#include "libxmsg/xmsg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Messages sent and not yet acknowledged, per link: a refusal names one by its Flags1. */
#define PENDING_MAX 16u
/* Messages waiting for the reachability exchange or for room on the link (a full send window), per link. */
#define WAITING_MAX 16u
/* libxmsg asks again when no reachability reply came in this time (xmsg_node_resync); what
 * SINTRAN does when no reply comes was not measured, so this side stops by name then. */
#define REACH_WAIT_MS 5000u
/* A letter on the link without its acknowledgement when the line is cut comes back to its sender
 * (XMTRE, XERNA) this long after it was sent, and is never sent again: nd-lang
 * docs/measurements/xmsg-link-cut-with-letter-lane2-2026-12-12.md (cut 5 s and 15 s after the letter:
 * both about 25 s after the letter, so the time runs from the letter). Those runs read only upper
 * bounds (24.5 s and 25.4 s); xsdrn-take-away-lane2-2026-12-13.md section 7 run F2 (cut 2 s after the
 * letter for 30 s, the console looked at every 0.1 s) put the error 24.87-24.97 s after the letter. */
#define CUT_RETURN_MS 25000u

/* A letter without its acknowledgement is sent again this long after it was sent: 19.83-19.93 s with
 * the line up (nd-lang xmsg-repeat-resend-2026-12-07.md); with the line cut and given back before the
 * return, 19.90 s and 19.91 s after the first send (xmsg-link-cut-with-letter-lane2-2026-12-12.md boot
 * R twice), so the timer runs on through the cut. */
#define RESEND_MS 19900u
/* Copies of a letter without its acknowledgement, the first send included, on a line that stays up;
 * RESEND_MS after the last one the letter goes back to its port as XMTRE with XERNA, nothing goes on
 * the wire, and the next letter to that system begins with a reachability request (19h FFFF) again:
 * first send plus 3 resends 19.83-19.93 s apart, the return 19.99 s and 20.05 s after the last resend
 * (console poller, about 0.25 s), 79.7 s after the first send (nd-lang xmsg-repeat-resend-2026-12-07.md
 * section 3, runs A, C, D). */
#define SENDS_MAX 4u

typedef struct NetPending {
    int      used;
    uint16_t flags1;
    uint32_t sent_ms;               /* host time it first went on the link */
    uint32_t last_ms;               /* host time of its last copy (the first send or a resend) */
    uint32_t copies;                /* copies sent, the first send included */
    int      cut_back;              /* it was on the line at a cut, and the line came back before its return */
    MonXmsgNetSend sent;            /* body points at data */
    uint8_t  data[XMSG_DG_MAX_BODY];
} NetPending;

typedef struct NetLink NetLink;

typedef struct NetSession {
    XmsgSession s;                  /* first member: the node hands this pointer back */
    NetLink *link;
} NetSession;

struct NetLink {
    int      used;
    uint16_t lu;
    MonXmsgNet *net;
    MonXmsgLinkIo io;
    MonXmsgFrameIo fio;             /* the Ethernet link's transport (mon_xmsg_net_link_add_ndeth) */
    XmsgLinkNdEth *eth;             /* the Ethernet link's storage (about 96 KiB), NULL on HDLC */
    int      reach_on_up;           /* Ethernet: our connection was confirmed, the request goes next */
    XmsgNode node;
    NetSession session;
    int      started;               /* this side started the link (START-LINK, XSLKI) */
    int      reached;               /* the reachability exchange was made (either side asked) */
    int      asking;                /* our reachability request is out, no reply yet */
    int      cut;                   /* the transport is gone (mon_xmsg_net_link_lost), not back yet */
    uint32_t asked_ms;
    NetPending pending[PENDING_MAX];
    NetPending waiting[WAITING_MAX]; /* in the order sent; used ones first */
    uint32_t waiting_count;
    uint32_t acked_ms;              /* the host time of the last acknowledgement from the peer */
};

struct MonXmsgNet {
    MonXmsg *k;
    uint32_t now_ms;                /* the time of the last input or tick */
    int      stopped;
    char     why[240];
    NetLink  links[MON_XMSG_NET_LINKS];
};

static void stop_by_name(MonXmsgNet *n, const char *text)
{
    if (n->stopped) return;   /* the first one names the cause */
    n->stopped = 1;
    (void)snprintf(n->why, sizeof n->why, "%s", text);
}

static NetLink *link_of(MonXmsgNet *n, uint16_t lu)
{
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++)
        if (n->links[i].used && n->links[i].lu == lu) return &n->links[i];
    return NULL;
}

/* The peer's node number, asked of the link (libxmsg link/xmsg_link.h): on HDLC the node number
 * its UA carried (lapb_peer_node), on Ethernet the system the connection is with. */
static int link_peer(const NetLink *l)
{
    return (int)l->node.link.ops->peer_node(l->node.link.self);
}

/* ---- the node's callbacks ---- */

static int transport_write(void *ctx, const uint8_t *bytes, size_t len)
{
    NetLink *l = ctx;
    return l->io.write(l->io.ctx, bytes, len);
}

static void on_link_state(void *ctx, LapbState state, bool up, bool ready, const char *reason)
{
    NetLink *l = ctx;
    (void)state;
    (void)reason;
    if (!up) {
        l->reached = 0;
        l->asking = 0;
        if (l->session.s.attached) (void)xmsg_node_detach(&l->node, &l->session.s);
        return;
    }
    if (ready && !l->session.s.attached && link_peer(l) > 0) {
        l->session.s.peer_node = (uint16_t)link_peer(l);
        (void)xmsg_node_attach(&l->node, &l->session.s);
    }
    /* Ethernet, a connection this side opened (START-LINK, or the line back): the reachability
     * request follows the confirm at once, with no message waiting. Not sent from inside libxmsg's
     * callback; reach_after_input sends it. MEASURED on a private hub, 2026-12-19, one run: a SINTRAN K
     * that opened a connection sent its request 2 ms after our confirm; one that confirmed ours
     * repeated its confirm (kind 1F) eleven times in 2 s while nothing followed, and answered our first
     * data 9 s later with kind 6F, after which the link was down. On HDLC an idle link sends nothing
     * (the MONYQ measurement above), so this is for Ethernet only. */
    if (ready && l->eth && l->started && !l->reached && !l->asking) l->reach_on_up = 1;
}

/* The reachability request of an Ethernet connection this side opened (on_link_state). 1, or 0
 * when libxmsg could not send it (the network stops by name). */
static int reach_after_input(MonXmsgNet *n, NetLink *l)
{
    if (!l->reach_on_up) return 1;
    l->reach_on_up = 0;
    if (l->reached || l->asking) return 1;
    if (xmsg_node_resync(&l->node, (uint16_t)link_peer(l), n->now_ms) != XMSG_OK) {
        stop_by_name(n, "XMSG: libxmsg could not send the reachability request after the Ethernet connection was confirmed");
        return 0;
    }
    l->asking = 1;
    l->asked_ms = n->now_ms;
    return 1;
}

static void on_peer_reach(void *ctx, uint16_t peer_node)
{
    NetLink *l = ctx;
    (void)peer_node;
    l->reached = 1;   /* the node has queued the reply (MONYQ section 2) */
    l->asking = 0;
    /* The other side's reachability request while letters wait for their acknowledgement: lane 2
     * answered 13h and gave the waiting letter back to its port at once, XMTRE with XERNA, and never
     * sent it again; its next datagram carried Flags1 0000 with no request of its own in front
     * (nd-lang xmsg-repeat-resend-2026-12-07.md section 4, runs B and E, one letter on a line that
     * stayed up). Two letters sent and resent together got the same: lane 2 answered 13h and both
     * programs printed "Remote system is not accessible", nothing resent (nd-lang
     * docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 5, run B). A letter of a cut line given
     * back gets the same: run D of the same file (section 6), the 19h 5 s after the line was up
     * again, answered 13h, the letter not sent again, "Remote system is not accessible". */
    for (uint32_t j = 0; j < PENDING_MAX && !l->net->stopped; j++) {
        NetPending *p = &l->pending[j];
        if (!p->used) continue;
        p->used = 0;
        if (mon_xmsg_net_returned(l->net->k, &p->sent, MON_XE_RNA) != 1) stop_by_name(l->net, mon_xmsg_why(l->net->k));
    }
}

/* XMCSM is the buffer size of the message (mon_xmsg.h, the network); X stays the body length
 * (xmsg-remote-hdlc-2 section 3: 0400h with a 6-byte body gave X 6; section 1: XROUT's answer from
 * 901 carried 0100h with a 4-byte body, X 4). A buffer smaller than its body was never seen. */
static int xmcsm_measured(uint16_t xmcsm, uint32_t length)
{
    return xmcsm >= length;
}

static int sub_in(NetLink *l, const XmsgDatagram *dg, MonXmsgNetSend *in)
{
    char text[200];
    if (!dg->has_subhdr) {
        stop_by_name(l->net, "XMSG: a data frame without a sub-header came in: not measured");
        return 0;
    }
    memset(in, 0, sizeof *in);
    in->dst_system = dg->sub.dst_system;
    in->dst_port = dg->sub.dst_port;
    in->src_system = dg->sub.src_system;
    in->src_port = dg->sub.src_port;
    in->frame_flags = dg->sub.frame_flags;
    in->role = dg->sub.role;
    in->xmcsm = dg->sub.xmcsm;
    in->body = dg->body;
    in->length = (uint32_t)dg->body_len;
    if (!xmcsm_measured(in->xmcsm, in->length)) {
        (void)snprintf(text, sizeof text,
                       "XMSG: a message from %u:%04X with XMCSM %04X and %u body bytes: a buffer smaller than its body "
                       "is not measured",
                       (unsigned)in->src_system, (unsigned)in->src_port, (unsigned)in->xmcsm, (unsigned)in->length);
        stop_by_name(l->net, text);
        return 0;
    }
    return 1;
}

/* A datagram for port word 0: a letter for the local XROUT (xmsg-remote-hdlc-2 section 2). A
 * repeat was acknowledged by the node and is not given twice. */
static void on_letter(void *ctx, const XmsgDatagram *dg, uint32_t now_ms)
{
    NetLink *l = ctx;
    MonXmsgNetSend in;
    const char *why = "";
    (void)now_ms;
    if (dg->repeat || l->net->stopped) return;
    if (!sub_in(l, dg, &in)) return;
    if (mon_xmsg_net_letter(l->net->k, &in) != 1) {
        stop_by_name(l->net, mon_xmsg_why(l->net->k));
        return;
    }
    if (mon_xrout_serve(l->net->k, &why) != 1) stop_by_name(l->net, why);
}

/* A data frame for one of our ports: to the kernel. A repeat (the same Flags1 again: the other
 * side did not see our acknowledgement) was acknowledged by the node and is not given twice. */
static void to_kernel(NetLink *l, const XmsgDatagram *dg)
{
    MonXmsgNetSend in;
    if (dg->repeat || l->net->stopped) return;
    if (!sub_in(l, dg, &in)) return;
    if (mon_xmsg_net_deliver(l->net->k, &in) != 1) stop_by_name(l->net, mon_xmsg_why(l->net->k));
}

/* The node asks, inside its receive path, before it acknowledges a data frame for a port word no
 * session of it owns. Answered from the kernel's port table at once; nothing calls the node back. */
static bool on_port_open(void *ctx, uint16_t port)
{
    const NetLink *l = ctx;
    return mon_xmsg_net_port_open(l->net->k, port) == 1;
}

static void on_unhandled(void *ctx, const XmsgDatagram *dg)
{
    NetLink *l = ctx;
    /* The node also gives a frame it refused with XEIMA (port not open: on_port_open said no) to
     * this callback after the refusal went out. It is not for the kernel: SINTRAN drops it. */
    if (dg->has_subhdr && dg->sub.dst_port != 0u && !mon_xmsg_net_port_open(l->net->k, dg->sub.dst_port)) return;
    to_kernel(l, dg);
}

static void session_datagram(XmsgSession *s, const XmsgDatagram *dg, uint32_t now_ms)
{
    (void)now_ms;
    to_kernel(((NetSession *)s)->link, dg);
}

static NetPending *pending_of(NetLink *l, uint16_t flags1)
{
    for (uint32_t i = 0; i < PENDING_MAX; i++)
        if (l->pending[i].used && l->pending[i].flags1 == flags1) return &l->pending[i];
    return NULL;
}

static void session_delivered(XmsgSession *s, uint16_t flags1)
{
    NetLink *l = ((NetSession *)s)->link;
    NetPending *p = pending_of(l, flags1);
    if (p) p->used = 0;
    l->acked_ms = l->net->now_ms;
}

static void session_error(XmsgSession *s, int16_t code, uint16_t flags1)
{
    NetLink *l = ((NetSession *)s)->link;
    char text[200];
    NetPending *p = pending_of(l, flags1);
    if (!p) {
        (void)snprintf(text, sizeof text, "XMSG: error %d from system %u for Flags1 %04X, which this side did not send",
                       (int)code, (unsigned)s->peer_node, (unsigned)flags1);
        stop_by_name(l->net, text);
        return;
    }
    p->used = 0;
    if (mon_xmsg_net_returned(l->net->k, &p->sent, (int)code) != 1) stop_by_name(l->net, mon_xmsg_why(l->net->k));
}

/* The reachability exchange was made: our request's reply came (libxmsg reset our count to 0), or
 * the peer's own request came (answered by the node). */
static void session_restart(XmsgSession *s)
{
    NetLink *l = ((NetSession *)s)->link;
    l->reached = 1;
    l->asking = 0;
}

static const XmsgSessionOps session_ops = {
    session_datagram, NULL, NULL, session_delivered, session_error, session_restart
};

/* ---- the kernel's network table ---- */

static NetLink *link_to(MonXmsgNet *n, uint16_t system)
{
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++) {
        NetLink *l = &n->links[i];
        if (l->used && xmsg_node_is_ready(&l->node) && l->session.s.attached && link_peer(l) == (int)system) return l;
    }
    return NULL;
}

struct XmsgNode *mon_xmsg_net_node(MonXmsgNet *n, uint16_t system)
{
    NetLink *l = n ? link_to(n, system) : NULL;
    return l ? &l->node : NULL;
}

int mon_xmsg_net_node_reach(MonXmsgNet *n, uint16_t system, struct XmsgNode **node)
{
    NetLink *l = n ? link_to(n, system) : NULL;
    if (node) *node = NULL;
    if (!l || !node) return -1;
    if (l->reached) {
        *node = &l->node;
        return 1;
    }
    /* The same request mon_xmsg_net's own first message makes (net_send); the tick stops by name
     * when its reply does not come in REACH_WAIT_MS. */
    if (!l->asking) {
        if (xmsg_node_resync(&l->node, (uint16_t)link_peer(l), n->now_ms) != XMSG_OK) return -1;
        l->asking = 1;
        l->asked_ms = n->now_ms;
    }
    return 0;
}

static int net_reachable(void *ctx, uint16_t system)
{
    return link_to(ctx, system) ? 1 : 0;
}

/* Messages to system not yet acknowledged: on its link, or waiting there for the reachability exchange. */
static int net_unacknowledged(void *ctx, uint16_t system, uint32_t *acked_ms)
{
    MonXmsgNet *n = ctx;
    int count = 0;
    *acked_ms = 0u;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++) {
        NetLink *l = &n->links[i];
        if (!l->used || link_peer(l) != (int)system) continue;
        for (uint32_t j = 0; j < PENDING_MAX; j++)
            if (l->pending[j].used) count++;
        count += (int)l->waiting_count;
        *acked_ms = l->acked_ms;
    }
    return count;
}

/* The LAPB frames a message takes: one, or a first fragment and a continuation (libxmsg commit_at). */
static uint32_t frames_of(const MonXmsgNetSend *s)
{
    return s->length > XMSG_DG_FIRST_FRAG_BODY ? 2u : 1u;
}

/* The most unacknowledged I-frames the link may have out: the smaller of our window and the one the
 * peer announces in its frame addresses (libxmsg lapb.c send_window). */
static uint32_t send_window_of(const NetLink *l)
{
    /* The Ethernet link takes datagrams into a queue behind its window rather than refusing them
     * (libxmsg xmsg_link_ndeth.c link_free_slots), so what can be committed at once is the queue. */
    if (l->eth) return NDETH_MAX_QUEUED;
    const uint32_t ours = l->node.lapb.cfg.window;
    const uint32_t peers = l->node.lapb.peer_window;
    return peers < ours ? peers : ours;
}

/* A message that waits for room on the link can only ever go if the window can hold all its frames
 * at once: libxmsg puts both fragments of a long message in the window together (send_commit asks
 * for two free slots). 1 when it can; else 0 with the reason. */
static int can_ever_fit(const NetLink *l, const MonXmsgNetSend *s, const char **why)
{
    static char text[220];
    if (send_window_of(l) >= frames_of(s)) return 1;
    (void)snprintf(text, sizeof text,
                   "XMSG: a %u-byte message (%u frames) to system %u, whose send window is %u: libxmsg sends both "
                   "fragments together, sending them one by one is not built",
                   (unsigned)s->length, (unsigned)frames_of(s), (unsigned)s->dst_system, (unsigned)send_window_of(l));
    *why = text;
    return 0;
}

/* One message on the link now (the reachability exchange has been made). 1 when it went; 0 when
 * the link has no room for it now - the send window is full (libxmsg XMSG_EAGAIN), the staging
 * buffer is held by another session, or every pending slot waits for its acknowledgement - and it
 * must wait (flush_waiting sends it when an acknowledgement opened room); MON_XMSG_NOT_BUILT with
 * why on anything else. */
static int put_on_link(MonXmsgNet *n, NetLink *l, const MonXmsgNetSend *s, const char **why)
{
    NetPending *slot = NULL;
    for (uint32_t i = 0; i < PENDING_MAX && !slot; i++)
        if (!l->pending[i].used) slot = &l->pending[i];
    if (!slot) return 0;   /* a slot frees when the peer acknowledges or refuses a message */
    uint8_t *body = NULL;
    size_t cap = 0;
    const int begun = xmsg_node_send_begin(&l->node, &body, &cap);
    if (begun == XMSG_EAGAIN) return 0;
    if (begun != XMSG_OK || cap < s->length) {
        *why = "XMSG: libxmsg did not open a send on a ready link (send_begin): not built";
        return MON_XMSG_NOT_BUILT;
    }
    memcpy(body, s->body, s->length);
    XmsgSubhdr sub;
    sub.frame_flags = s->frame_flags;
    sub.role = s->role;
    sub.dst_system = s->dst_system;
    sub.dst_port = s->dst_port;
    sub.src_system = s->src_system;
    sub.src_port = s->src_port;
    sub.xmcsm = s->xmcsm;
    uint16_t flags1 = 0;
    /* A letter sent back or forwarded keeps its first sender as source (forward variant, libxmsg
     * ca85f9e); every other frame names this system (net_send refuses another source for those). */
    const int foreign_source = s->src_system != mon_xmsg_system_number_of(n->k);
    const int sent = foreign_source
                         ? xmsg_node_send_commit_forward(&l->node, s->dst_system, &sub, s->length, n->now_ms, &flags1)
                         : xmsg_node_send_commit(&l->node, s->dst_system, &sub, s->length, n->now_ms, &flags1);
    if (sent != XMSG_OK) {
        xmsg_node_send_cancel(&l->node);
        /* A long message needs two free slots and the window had one: no number was spent
         * (libxmsg send_commit checks the slots first), so it waits like a full window. */
        if (sent == XMSG_EAGAIN) return 0;
        *why = "XMSG: libxmsg did not take the message (send_commit): not built";
        return MON_XMSG_NOT_BUILT;
    }
    slot->used = 1;
    slot->flags1 = flags1;
    slot->sent_ms = n->now_ms;
    slot->last_ms = n->now_ms;
    slot->copies = 1u;
    slot->cut_back = 0;
    slot->sent = *s;
    memcpy(slot->data, s->body, s->length);
    slot->sent.body = slot->data;
    return 1;
}

/* The messages that waited - for the reachability exchange, or for room on the link - go now, in
 * the order sent, as far as the link has room; the rest wait for the next acknowledgement. Called
 * after every input (an acknowledgement opens the window) and every tick. */
static void flush_waiting(MonXmsgNet *n)
{
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS && !n->stopped; i++) {
        NetLink *l = &n->links[i];
        if (!l->used || !l->reached || l->waiting_count == 0u) continue;
        uint32_t done = 0;
        while (done < l->waiting_count && !n->stopped) {
            const char *why = "";
            const int put = put_on_link(n, l, &l->waiting[done].sent, &why);
            if (put == 0) {
                if (!can_ever_fit(l, &l->waiting[done].sent, &why)) stop_by_name(n, why);
                break;   /* no room now: the order is kept, the rest wait behind it */
            }
            if (put != 1) {
                stop_by_name(n, why);
                break;
            }
            done++;
        }
        for (uint32_t j = done; j < l->waiting_count; j++) {
            l->waiting[j - done] = l->waiting[j];
            l->waiting[j - done].sent.body = l->waiting[j - done].data;
        }
        l->waiting_count -= done;
    }
}

static int net_send(void *ctx, const MonXmsgNetSend *s, const char **why)
{
    MonXmsgNet *n = ctx;
    static char text[200];
    NetLink *l = link_to(n, s->dst_system);
    if (!l) {
        (void)snprintf(text, sizeof text, "XMSG: no ready link to system %u", (unsigned)s->dst_system);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (s->length == 0u || s->length > XMSG_DG_MAX_BODY) {
        /* One data frame, or a first fragment and a continuation (libxmsg commit_at), is what was
         * measured; no capture shows a third frame. */
        (void)snprintf(text, sizeof text, "XMSG: a message of %u bytes to system %u: one or two frames (1..%u bytes) are measured",
                       (unsigned)s->length, (unsigned)s->dst_system, (unsigned)XMSG_DG_MAX_BODY);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (s->length > XMSG_DG_FIRST_FRAG_BODY && s->xmcsm != s->length) {
        /* A message longer than one frame goes as a first fragment (0Ah) and a continuation (0Ch).
         * The first fragment's XMCSM and Flags2 are the total length (D102's file server, RetroIO
         * DOC/captures/FA-READ-WRITE-2026-08-04/capture-read.txt lines 88-89: 0408h for 1032 bytes,
         * sent from a buffer of that length); libxmsg writes the length there. What SINTRAN puts in
         * XMCSM for a long message in a larger buffer was not captured. */
        (void)snprintf(text, sizeof text,
                       "XMSG: a message of %u bytes to system %u from a buffer of %u: XMCSM of a two-frame message "
                       "from a larger buffer is not measured",
                       (unsigned)s->length, (unsigned)s->dst_system, (unsigned)s->xmcsm);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (s->src_system != mon_xmsg_system_number_of(n->k) && !s->forwarded) {
        /* Another system as source is measured only for a letter XROUT sends back or forwards: lane 2
         * returned a letter for a name nobody held with BOTH sub-header addresses the sender's
         * (nd-lang connect-to-remote-lane2-2026-12-08.md section 6, frame 1094.141; earlier a broken
         * letter, xmsg-remote-hdlc-2 section 2). Any other frame with a foreign source: not measured. */
        (void)snprintf(text, sizeof text,
                       "XMSG: a frame to system %u with source system %u, not this one, that is not a returned or "
                       "forwarded letter: not measured",
                       (unsigned)s->dst_system, (unsigned)s->src_system);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (l->reached && l->waiting_count == 0u) {
        const int put = put_on_link(n, l, s, why);
        if (put != 0) return put;
        /* No room on the link now: the message waits in this system and goes when the peer's
         * acknowledgement opens the window (flush_waiting), as RetroIO's LAPB layer queues it
         * (RetroIO.Lapb LapbLayer.cs SendInformation: "the frame waits in the pending queue and is
         * sent as the window opens", spec 4.2). The call answers at once, as XFSND does without
         * XFWT: only a secure message with XFWT suspends the sender until delivery (COSMOS
         * Programmer Guide ND-60.164.3, XFSND/XFRTN options), and XFSND to another system with
         * XFWT is not built here (mon_xmsg.c refuses the option). */
        if (!can_ever_fit(l, s, why)) return MON_XMSG_NOT_BUILT;
    }
    /* Before the reachability exchange: SINTRAN sent a request of its own first and the data only
     * after the reply (xmsg-remote-hdlc-2 section 5); the call itself answered at once (T 1). */
    if (l->waiting_count >= WAITING_MAX) {
        *why = "XMSG: more messages waiting for the reachability exchange or for room on the link than this side "
               "keeps: not built";
        return MON_XMSG_NOT_BUILT;
    }
    if (!l->reached && !l->asking) {
        if (xmsg_node_resync(&l->node, (uint16_t)link_peer(l), n->now_ms) != XMSG_OK) {
            *why = "XMSG: libxmsg could not send the reachability request";
            return MON_XMSG_NOT_BUILT;
        }
        l->asking = 1;
        l->asked_ms = n->now_ms;
    }
    NetPending *w = &l->waiting[l->waiting_count++];
    memset(w, 0, sizeof *w);
    w->used = 1;
    w->sent = *s;
    memcpy(w->data, s->body, s->length);
    w->sent.body = w->data;
    return 1;
}

static int net_link_start(void *ctx, uint16_t lu, const char **why)
{
    MonXmsgNet *n = ctx;
    static char text[160];
    NetLink *l = link_of(n, lu);
    if (!l) {
        (void)snprintf(text, sizeof text, "XMSG: START-LINK on unit %06oB, which the host gave no transport", (unsigned)lu);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (xmsg_node_link_start(&l->node, n->now_ms) != XMSG_OK) {
        *why = "XMSG: libxmsg could not start the link (SABM)";
        return MON_XMSG_NOT_BUILT;
    }
    l->started = 1;
    return 1;
}

/* ---- the host's side ---- */

MonXmsgNet *mon_xmsg_net_create(MonXmsg *k)
{
    if (!k) return NULL;
    MonXmsgNet *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->k = k;
    MonXmsgNetOps ops;
    ops.ctx = n;
    ops.send = net_send;
    ops.link_start = net_link_start;
    ops.reachable = net_reachable;
    ops.unacknowledged = net_unacknowledged;
    mon_xmsg_set_net(k, &ops);
    return n;
}

void mon_xmsg_net_destroy(MonXmsgNet *n)
{
    if (!n) return;
    const MonXmsgNetOps *ops = mon_xmsg_net(n->k);
    if (ops && ops->ctx == n) mon_xmsg_set_net(n->k, NULL);
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++) free(n->links[i].eth);
    free(n);
}

/* A free entry of the table for lu, cleared; NULL when lu is taken or the table is full. */
static NetLink *link_new(MonXmsgNet *n, uint16_t lu)
{
    if (link_of(n, lu)) return NULL;
    NetLink *l = NULL;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS && !l; i++)
        if (!n->links[i].used) l = &n->links[i];
    if (!l) return NULL;
    memset(l, 0, sizeof *l);
    l->lu = lu;
    l->net = n;
    return l;
}

/* The node's set-up, the same on both kinds of link. */
static void node_setup(NetLink *l, XmsgNodeConfig *cfg, XmsgPorts *ports, XmsgNodeCallbacks *cb)
{
    const uint16_t system = mon_xmsg_system_number_of(l->net->k);
    xmsg_node_config_default(cfg, system);
    cfg->own_system = system;
    cfg->reject_closed_ports = true;
    cfg->answer_routing = false;
    cfg->answer_names = false;
    memset(ports, 0, sizeof *ports);   /* no Flags1 store: counts start at 0, as in the MONYQ run */
    ports->transport.ctx = l;
    ports->transport.write = transport_write;
    memset(cb, 0, sizeof *cb);
    cb->ctx = l;
    cb->link_state = on_link_state;
    cb->peer_reach = on_peer_reach;
    cb->on_letter = on_letter;
    cb->unhandled = on_unhandled;
    cb->port_open = on_port_open;
}

int mon_xmsg_net_link_add(MonXmsgNet *n, uint16_t lu, const MonXmsgLinkIo *io)
{
    if (!n || !io || !io->write) return 0;
    NetLink *l = link_new(n, lu);
    if (!l) return 0;
    l->io = *io;
    XmsgNodeConfig cfg;
    XmsgPorts ports;
    XmsgNodeCallbacks cb;
    node_setup(l, &cfg, &ports, &cb);
    if (xmsg_node_init(&l->node, &cfg, &ports, &cb) != XMSG_OK) return 0;
    l->used = 1;
    l->session.s.ops = &session_ops;
    l->session.link = l;
    return 1;
}

static int eth_send_frame(void *ctx, const uint8_t *frame, size_t len)
{
    NetLink *l = ctx;
    return l->fio.send_frame(l->fio.ctx, frame, len);
}

int mon_xmsg_net_link_add_ndeth(MonXmsgNet *n, uint16_t lu, uint16_t local_link_id, uint16_t peer_system,
                                const MonXmsgFrameIo *io)
{
    if (!n || !io || !io->send_frame || local_link_id == 0u) return 0;
    NetLink *l = link_new(n, lu);
    if (!l) return 0;
    l->fio = *io;
    l->eth = calloc(1, sizeof *l->eth);
    if (!l->eth) return 0;
    XmsgNodeConfig cfg;
    XmsgPorts ports;
    XmsgNodeCallbacks cb;
    node_setup(l, &cfg, &ports, &cb);
    const NdEthTransport t = {l, eth_send_frame};
    if (xmsg_node_init_ndeth(&l->node, &cfg, &ports, &cb, l->eth, local_link_id, peer_system, &t) != XMSG_OK) {
        free(l->eth);
        l->eth = NULL;
        return 0;
    }
    l->used = 1;
    l->session.s.ops = &session_ops;
    l->session.link = l;
    return 1;
}

static int result(MonXmsgNet *n, const char **why)
{
    static const char *none = "";
    if (!why) why = &none;
    if (!n->stopped) return 1;
    *why = n->why;
    return MON_XMSG_NOT_BUILT;
}

int mon_xmsg_net_input(MonXmsgNet *n, uint16_t lu, const uint8_t *bytes, size_t len, uint32_t now_ms,
                       const char **why)
{
    if (!n) return 0;
    NetLink *l = link_of(n, lu);
    if (!l || l->eth) return 0;
    n->now_ms = now_ms;
    if (!n->stopped) (void)xmsg_node_feed(&l->node, bytes, len, now_ms);
    flush_waiting(n);
    return result(n, why);
}

int mon_xmsg_net_input_frame(MonXmsgNet *n, uint16_t lu, const uint8_t *frame, size_t len, uint32_t now_ms,
                             const char **why)
{
    if (!n || (!frame && len)) return 0;
    NetLink *l = link_of(n, lu);
    if (!l || !l->eth) return 0;
    n->now_ms = now_ms;
    /* A frame the link drops (for another system, broken) comes back as an error from libxmsg and
     * is no error of the network: the link counts it. */
    if (!n->stopped) (void)xmsg_node_feed_frame(&l->node, frame, len, now_ms);
    if (!n->stopped) (void)reach_after_input(n, l);
    flush_waiting(n);
    return result(n, why);
}

/* A letter without its acknowledgement on a line that is up is sent again RESEND_MS after its last
 * copy, the same bytes at the same Flags1, each in a new LAPB I-frame, up to SENDS_MAX copies; RESEND_MS
 * after the last copy it goes back to its port as XMTRE with XERNA and the reachability exchange with
 * that system counts as not made (xmsg-repeat-resend-2026-12-07.md section 3). The letters of a cut
 * line given back before their return go on the same timer, which ran on through the cut: the first
 * resend 19.90 s and 19.91 s after the first send, in the order they were first sent, at their own
 * Flags1 (xmsg-link-cut-with-letter-lane2-2026-12-12.md boots R and S). libxmsg send_repeat sends at a
 * given Flags1 and spends no number (libxmsg b19e1dc test
 * a_letter_of_a_cut_line_can_be_sent_again_at_its_number). The acknowledgement frees the slot as for a
 * first send (session_delivered). */
static void resend_due(MonXmsgNet *n, NetLink *l, uint32_t now_ms)
{
    if (!xmsg_node_is_ready(&l->node)) return;
    /* Once one letter is resent, every other letter waiting on the link goes again in the same pass,
     * whether its own time has come or not: lane 2 run G (nd-lang docs/measurements/
     * xsdrn-take-away-lane2-2026-12-13.md section 8) sent a second letter 9.8 s after the first and
     * resent it with the first at 98.670, 118.616 and 138.511, the first letter then the second. */
    int sweep = 0;
    for (;;) {
        NetPending *p = NULL;
        for (uint32_t j = 0; j < PENDING_MAX; j++) {
            NetPending *q = &l->pending[j];
            if (!q->used) continue;
            if (now_ms - q->last_ms < RESEND_MS && !(sweep && q->last_ms != now_ms && q->copies < SENDS_MAX)) continue;
            /* the earliest first; at the same moment, the lower Flags1 (the one sent first) */
            if (!p || (int32_t)(q->last_ms - p->last_ms) < 0 ||
                (q->last_ms == p->last_ms && (int16_t)(uint16_t)(q->flags1 - p->flags1) < 0))
                p = q;
        }
        if (!p) return;
        if (p->copies >= SENDS_MAX) {
            /* Other letters still waiting that are not giving up at this moment too. Lane 2 run A2 (nd-lang
             * docs/measurements/xsdrn-take-away-lane2-2026-12-13.md section 5, run A2): two letters sent together, resent
             * together, were both given back XERNA; a letter giving up while another is still on an
             * earlier copy was not measured. With the resends in one pass (run G) a later letter has
             * as many copies as the first when the first gives up, so this stays for letters that
             * came in between two resends. */
            uint32_t others = 0;
            for (uint32_t j = 0; j < PENDING_MAX; j++) {
                const NetPending *q = &l->pending[j];
                if (!q->used || q == p) continue;
                if (q->copies >= SENDS_MAX && now_ms - q->last_ms >= RESEND_MS) continue;
                others++;
            }
            /* A letter of a cut line given back ends the same way: run C (section 6 of the same file),
             * resent from the first send's timer at 19.9, 39.7 and 59.7 s, no 19h in front, then
             * "Remote system is not accessible". */
            if (others != 0u) {
                /* Measured with letters giving up together only. */
                stop_by_name(n, "XMSG: a letter gave up its resends while another letter was on an earlier copy: "
                                "only letters giving up together were measured");
                return;
            }
            p->used = 0;
            l->reached = 0;
            l->asking = 0;
            if (mon_xmsg_net_returned(n->k, &p->sent, MON_XE_RNA) != 1) stop_by_name(n, mon_xmsg_why(n->k));
            continue;
        }
        if (p->sent.src_system != mon_xmsg_system_number_of(n->k)) {
            stop_by_name(n, "XMSG: a letter sent on for another system went unacknowledged: its resend is not built "
                            "(libxmsg send_repeat names this system as source)");
            return;
        }
        uint8_t *body = NULL;
        size_t cap = 0;
        const int begun = xmsg_node_send_begin(&l->node, &body, &cap);
        if (begun == XMSG_EAGAIN) return;   /* tried again at the next tick */
        if (begun != XMSG_OK || cap < p->sent.length) {
            stop_by_name(n, "XMSG: libxmsg did not open a send for a resend (send_begin)");
            return;
        }
        memcpy(body, p->data, p->sent.length);
        XmsgSubhdr sub;
        sub.frame_flags = p->sent.frame_flags;
        sub.role = p->sent.role;
        sub.dst_system = p->sent.dst_system;
        sub.dst_port = p->sent.dst_port;
        sub.src_system = p->sent.src_system;
        sub.src_port = p->sent.src_port;
        sub.xmcsm = p->sent.xmcsm;
        const int sent = xmsg_node_send_repeat(&l->node, p->sent.dst_system, &sub, p->sent.length, p->flags1, now_ms);
        if (sent == XMSG_EAGAIN) {
            xmsg_node_send_cancel(&l->node);
            return;
        }
        if (sent != XMSG_OK) {
            xmsg_node_send_cancel(&l->node);
            stop_by_name(n, "XMSG: libxmsg did not take the resend of a letter (send_repeat)");
            return;
        }
        p->last_ms = now_ms;
        p->copies++;
        sweep = 1;
    }
}

int mon_xmsg_net_tick(MonXmsgNet *n, uint32_t now_ms, const char **why)
{
    if (!n) return 0;
    n->now_ms = now_ms;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS && !n->stopped; i++) {
        NetLink *l = &n->links[i];
        if (!l->used) continue;
        (void)xmsg_node_tick(&l->node, now_ms);
        /* A letter left without its acknowledgement when the line was cut: back to its sender with
         * XERNA CUT_RETURN_MS after it was sent; libxmsg dropped it at the cut, so it is never resent. */
        uint32_t due = 0;
        for (uint32_t j = 0; j < PENDING_MAX; j++)
            if (l->pending[j].used && l->cut && now_ms - l->pending[j].sent_ms >= CUT_RETURN_MS) due++;
        if (due > 1u) {
            /* Boot S had two letters at the cut, but the line came back before their return. */
            stop_by_name(n, "XMSG: more than one letter of a cut line due back with XERNA: only one was measured");
            break;
        }
        for (uint32_t j = 0; j < PENDING_MAX && !n->stopped; j++) {
            NetPending *p = &l->pending[j];
            if (!p->used || !l->cut || now_ms - p->sent_ms < CUT_RETURN_MS) continue;
            p->used = 0;
            if (mon_xmsg_net_returned(n->k, &p->sent, MON_XE_RNA) != 1) stop_by_name(n, mon_xmsg_why(n->k));
        }
        if (!l->cut) resend_due(n, l, now_ms);
        if (l->asking && now_ms - l->asked_ms >= REACH_WAIT_MS) {
            char text[160];
            (void)snprintf(text, sizeof text,
                           "XMSG: no reachability reply from system %u in %u ms: what SINTRAN does then is not measured",
                           (unsigned)link_peer(l), (unsigned)REACH_WAIT_MS);
            stop_by_name(n, text);
        }
    }
    flush_waiting(n);
    return result(n, why);
}

int mon_xmsg_net_send_reach(MonXmsgNet *n, uint16_t lu, uint32_t now_ms)
{
    if (!n) return 0;
    NetLink *l = link_of(n, lu);
    if (!l || link_peer(l) <= 0) return 0;
    n->now_ms = now_ms;
    return xmsg_node_send_reach(&l->node, (uint16_t)link_peer(l), now_ms) == XMSG_OK ? 1 : 0;
}

/* The line cut and given back: nd-lang docs/measurements/xmsg-link-drop-lane2-2026-12-12.md (two
 * lane-2 SINTRANs, both had run START-LINK, the TCP line cut for 224 s). During the cut CONNECT-TO
 * printed "Remote system LANEB not available": no link reaches the system, so net_reachable gives 0
 * and XROUT sends the letter back with XRNRO (mon_xrout.c forward_remote). When the line came back
 * each side sent SABM by itself (1.0 s and 1.1 s after the TCP connection), UA both ways, RR, with
 * no START-LINK typed; the next CONNECT-TO began with a 19h FFFF and went through. */
int mon_xmsg_net_link_lost(MonXmsgNet *n, uint16_t lu)
{
    NetLink *l = n ? link_of(n, lu) : NULL;
    if (!l) return 0;
    uint32_t on_link = 0;
    for (uint32_t j = 0; j < PENDING_MAX; j++)
        if (l->pending[j].used) on_link++;
    /* Messages on the link without their acknowledgement: kept here. Each goes back to its sender
     * CUT_RETURN_MS after it was sent (mon_xmsg_net_tick; measured with one letter), or is sent again
     * if the line is back first (mon_xmsg_net_link_back; one letter, boot R, and two, boot S).
     * Messages still waiting for the reachability exchange or for room are not measured. A letter
     * older than RESEND_MS at the cut has been sent again on the line that was up (resend_due); the
     * cuts were measured 2, 5, 8 and 15 s after the letter only, so what follows the cut for it is
     * not known. */
    int old = 0;
    for (uint32_t j = 0; j < PENDING_MAX; j++)
        if (l->pending[j].used && n->now_ms - l->pending[j].sent_ms >= RESEND_MS) old = 1;
    if (old) stop_by_name(n, "XMSG: a letter older than its resend time (19.9 s) was on the line at the cut: "
                             "what follows the cut then is not measured");
    if (l->waiting_count != 0u) {
        char text[200];
        (void)snprintf(text, sizeof text,
                       "XMSG: the line of unit %06oB went with %u messages on it and %u waiting: only one letter on the line was measured",
                       (unsigned)lu, (unsigned)on_link, (unsigned)l->waiting_count);
        stop_by_name(n, text);
    }
    l->cut = 1;
    xmsg_node_transport_lost(&l->node);
    l->reached = 0;
    l->asking = 0;
    return 1;
}

int mon_xmsg_net_link_back(MonXmsgNet *n, uint16_t lu, uint32_t now_ms)
{
    NetLink *l = n ? link_of(n, lu) : NULL;
    if (!l) return 0;
    n->now_ms = now_ms;
    /* A letter of the cut not yet returned when the line is back. Measured (nd-lang
     * xmsg-link-cut-with-letter-lane2-2026-12-12.md boot R, line back 10 s after the letter; boot S, two
     * letters): lane 2 sent the same bytes at the same Flags1 again 19.9 s after the first send, its
     * ordinary resend period, and printed no error. Marked here, sent by resend_due.
     * The line back after the letter's resend time had passed during the cut, before its CUT_RETURN_MS
     * return (xsdrn-take-away-lane2-2026-12-13.md section 7, run E2: back 22.4 s after the letter): the
     * letter went back to its sender with XERNA as the line returned, before lane 2's SABM, and was
     * never sent again; no 19h either. Measured with one letter only: more than one such letter stops
     * by name. */
    uint32_t late = 0;
    for (uint32_t j = 0; j < PENDING_MAX; j++)
        if (l->pending[j].used && now_ms - l->pending[j].sent_ms >= RESEND_MS) late++;
    if (late > 1u) {
        stop_by_name(n, "XMSG: the line came back after the resend time of more than one letter of the cut: "
                        "only one was measured");
        return MON_XMSG_NOT_BUILT;
    }
    for (uint32_t j = 0; j < PENDING_MAX; j++) {
        NetPending *p = &l->pending[j];
        if (!p->used) continue;
        if (now_ms - p->sent_ms >= RESEND_MS) {
            p->used = 0;
            if (mon_xmsg_net_returned(n->k, &p->sent, MON_XE_RNA) != 1) {
                stop_by_name(n, mon_xmsg_why(n->k));
                return MON_XMSG_NOT_BUILT;
            }
            continue;
        }
        p->cut_back = 1;
    }
    l->cut = 0;
    /* Only a side that had started the link sends SABM (both lane-2 sides had); a side that never
     * ran START-LINK waits for the other's SABM, which libxmsg answers, as before the cut. */
    if (l->started && xmsg_node_link_start(&l->node, now_ms) != XMSG_OK) {
        stop_by_name(n, "XMSG: libxmsg could not start the link again (SABM) after the line came back");
        return MON_XMSG_NOT_BUILT;
    }
    return 1;
}

int mon_xmsg_net_link_ready(const MonXmsgNet *n, uint16_t lu)
{
    if (!n) return 0;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++)
        if (n->links[i].used && n->links[i].lu == lu) return xmsg_node_is_ready(&n->links[i].node) ? 1 : 0;
    return 0;
}
