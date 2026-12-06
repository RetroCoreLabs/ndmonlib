/*
 * mon_xmsg_net.c - links from the XMSG kernel to other systems over libxmsg (mon_xmsg_net.h).
 *
 * Each link is one libxmsg node (framing, LAPB, datagram numbers, acknowledgements). The node is
 * set up so that ndmonlib's kernel, not libxmsg, decides about every datagram:
 *  - reject_closed_ports off: every data frame comes to the unhandled callback (and is
 *    acknowledged); the kernel says whether the port is open. A frame for a port that is not open
 *    stops by name: what a real SINTRAN III sends back for one was not seen in the MONYQ run (the
 *    XEIMA frame there came from libxmsg).
 *  - answer_routing and answer_names off: XSGSY and XSGNI questions to port 0 come to on_letter,
 *    which stops by name - ndmonlib's XROUT has no remote side yet.
 * One session per link (attached once the link is ready) only hears the acknowledgements and the
 * error frames of that peer; a data frame that happens to match its minted port word is given to
 * the kernel like any other.
 *
 * Measured on lane 2, nd-lang docs/measurements/xmsg-remote-hdlc-2026-12-06.md (probe MONYQ).
 */
#include "mon_xmsg_net.h"
#include "libxmsg/xmsg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Messages sent and not yet acknowledged, per link: a refusal names one by its Flags1. */
#define PENDING_MAX 16u

typedef struct NetPending {
    int      used;
    uint16_t flags1;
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
    XmsgNode node;
    NetSession session;
    int      reached;               /* the peer's reachability request came */
    NetPending pending[PENDING_MAX];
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

static int link_peer(const NetLink *l)
{
    return (int)lapb_peer_node(&l->node.lapb);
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
        if (l->session.s.attached) (void)xmsg_node_detach(&l->node, &l->session.s);
        return;
    }
    if (ready && !l->session.s.attached && link_peer(l) > 0) {
        l->session.s.peer_node = (uint16_t)link_peer(l);
        (void)xmsg_node_attach(&l->node, &l->session.s);
    }
}

static void on_peer_reach(void *ctx, uint16_t peer_node)
{
    NetLink *l = ctx;
    (void)peer_node;
    l->reached = 1;   /* the node has queued the reply (MONYQ section 2) */
}

static void on_letter(void *ctx, const XmsgDatagram *dg, uint32_t now_ms)
{
    NetLink *l = ctx;
    char text[200];
    (void)now_ms;
    if (dg->repeat) return;
    (void)snprintf(text, sizeof text,
                   "XMSG: a datagram for XROUT (port word 0) from system %u came in on unit %06oB: receiving "
                   "letters and routing questions from another system is not measured (BUGS.md M79)",
                   dg->has_subhdr ? (unsigned)dg->sub.src_system : 0u, (unsigned)l->lu);
    stop_by_name(l->net, text);
}

/* A data frame for one of our ports: to the kernel. A repeat (the same Flags1 again: the other
 * side did not see our acknowledgement) was acknowledged by the node and is not given twice. */
static void to_kernel(NetLink *l, const XmsgDatagram *dg)
{
    char text[200];
    if (dg->repeat) return;
    if (!dg->has_subhdr) {
        stop_by_name(l->net, "XMSG: a data frame without a sub-header came in: not measured");
        return;
    }
    MonXmsgNetSend in;
    memset(&in, 0, sizeof in);
    in.dst_system = dg->sub.dst_system;
    in.dst_port = dg->sub.dst_port;
    in.src_system = dg->sub.src_system;
    in.src_port = dg->sub.src_port;
    in.frame_flags = dg->sub.frame_flags;
    in.role = dg->sub.role;
    in.xmcsm = dg->sub.xmcsm;
    in.body = dg->body;
    in.length = (uint32_t)dg->body_len;
    if (in.xmcsm != in.length) {
        /* MONYQ section 5: every frame sent to the probe carried XMCSM = the body length */
        (void)snprintf(text, sizeof text,
                       "XMSG: a message from %u:%04X with XMCSM %04X and %u body bytes: only XMCSM = the length is measured",
                       (unsigned)in.src_system, (unsigned)in.src_port, (unsigned)in.xmcsm, (unsigned)in.length);
        stop_by_name(l->net, text);
        return;
    }
    if (mon_xmsg_net_deliver(l->net->k, &in) != 1) stop_by_name(l->net, mon_xmsg_why(l->net->k));
}

static void on_unhandled(void *ctx, const XmsgDatagram *dg)
{
    to_kernel(ctx, dg);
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
    NetPending *p = pending_of(((NetSession *)s)->link, flags1);
    if (p) p->used = 0;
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

static const XmsgSessionOps session_ops = {
    session_datagram, NULL, NULL, session_delivered, session_error, NULL
};

/* ---- the kernel's network table ---- */

static NetLink *link_to(MonXmsgNet *n, uint16_t system)
{
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++) {
        NetLink *l = &n->links[i];
        if (l->used && l->reached && xmsg_node_is_ready(&l->node) && link_peer(l) == (int)system) return l;
    }
    return NULL;
}

static int net_reachable(void *ctx, uint16_t system)
{
    return link_to(ctx, system) ? 1 : 0;
}

static int net_send(void *ctx, const MonXmsgNetSend *s, const char **why)
{
    MonXmsgNet *n = ctx;
    static char text[200];
    NetLink *l = link_to(n, s->dst_system);
    if (!l) {
        (void)snprintf(text, sizeof text, "XMSG: no ready link to system %u with its reachability request received",
                       (unsigned)s->dst_system);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    if (s->length == 0u || s->length > XMSG_DG_FIRST_FRAG_BODY) {
        /* one data frame is what was measured; two fragments (a longer message) were not */
        (void)snprintf(text, sizeof text, "XMSG: a message of %u bytes to system %u: only one data frame (1..%u bytes) is measured",
                       (unsigned)s->length, (unsigned)s->dst_system, (unsigned)XMSG_DG_FIRST_FRAG_BODY);
        *why = text;
        return MON_XMSG_NOT_BUILT;
    }
    NetPending *slot = NULL;
    for (uint32_t i = 0; i < PENDING_MAX && !slot; i++)
        if (!l->pending[i].used) slot = &l->pending[i];
    if (!slot) {
        *why = "XMSG: more messages to another system waiting for their acknowledgement than this side keeps: not built";
        return MON_XMSG_NOT_BUILT;
    }
    uint8_t *body = NULL;
    size_t cap = 0;
    if (xmsg_node_send_begin(&l->node, &body, &cap) != XMSG_OK || cap < s->length) {
        (void)snprintf(text, sizeof text,
                       "XMSG: the link to system %u has no room for a message now (window full): waiting for it is not built",
                       (unsigned)s->dst_system);
        *why = text;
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
    if (xmsg_node_send_commit(&l->node, s->dst_system, &sub, s->length, n->now_ms, &flags1) != XMSG_OK) {
        xmsg_node_send_cancel(&l->node);
        *why = "XMSG: libxmsg did not take the message (send_commit): not built";
        return MON_XMSG_NOT_BUILT;
    }
    slot->used = 1;
    slot->flags1 = flags1;
    slot->sent = *s;
    memcpy(slot->data, s->body, s->length);
    slot->sent.body = slot->data;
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
    mon_xmsg_set_net(k, &ops);
    return n;
}

void mon_xmsg_net_destroy(MonXmsgNet *n)
{
    if (!n) return;
    const MonXmsgNetOps *ops = mon_xmsg_net(n->k);
    if (ops && ops->ctx == n) mon_xmsg_set_net(n->k, NULL);
    free(n);
}

int mon_xmsg_net_link_add(MonXmsgNet *n, uint16_t lu, const MonXmsgLinkIo *io)
{
    if (!n || !io || !io->write || link_of(n, lu)) return 0;
    NetLink *l = NULL;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS && !l; i++)
        if (!n->links[i].used) l = &n->links[i];
    if (!l) return 0;
    memset(l, 0, sizeof *l);
    l->used = 1;
    l->lu = lu;
    l->net = n;
    l->io = *io;
    const uint16_t system = mon_xmsg_system_number_of(n->k);
    XmsgNodeConfig cfg;
    xmsg_node_config_default(&cfg, system);
    cfg.own_system = system;
    cfg.reject_closed_ports = false;
    cfg.answer_routing = false;
    cfg.answer_names = false;
    XmsgPorts ports;
    memset(&ports, 0, sizeof ports);   /* no Flags1 store: counts start at 0, as in the MONYQ run */
    ports.transport.ctx = l;
    ports.transport.write = transport_write;
    XmsgNodeCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.ctx = l;
    cb.link_state = on_link_state;
    cb.peer_reach = on_peer_reach;
    cb.on_letter = on_letter;
    cb.unhandled = on_unhandled;
    if (xmsg_node_init(&l->node, &cfg, &ports, &cb) != XMSG_OK) {
        l->used = 0;
        return 0;
    }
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
    if (!l) return 0;
    n->now_ms = now_ms;
    if (!n->stopped) (void)xmsg_node_feed(&l->node, bytes, len, now_ms);
    return result(n, why);
}

int mon_xmsg_net_tick(MonXmsgNet *n, uint32_t now_ms, const char **why)
{
    if (!n) return 0;
    n->now_ms = now_ms;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS && !n->stopped; i++)
        if (n->links[i].used) (void)xmsg_node_tick(&n->links[i].node, now_ms);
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

int mon_xmsg_net_link_ready(const MonXmsgNet *n, uint16_t lu)
{
    if (!n) return 0;
    for (uint32_t i = 0; i < MON_XMSG_NET_LINKS; i++)
        if (n->links[i].used && n->links[i].lu == lu) return xmsg_node_is_ready(&n->links[i].node) ? 1 : 0;
    return 0;
}
