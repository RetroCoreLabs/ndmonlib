/*
 * mon_xmsg_net.h - the network side of the XMSG kernel: links to other systems, built on libxmsg
 * (external/libxmsg: HDLC byte framing, the ND dialect of LAPB, datagrams, Flags1, the node).
 * docs/plan-xmsg.md step 7; BUGS.md M79.
 *
 * ndmonlib keeps no sockets. The host owns each transport (a TCP stream, a serial port) and gives
 * this module the bytes it reads (mon_xmsg_net_input) and a write function for the bytes to send
 * (MonXmsgLinkIo). Time comes from the host too (now_ms, any monotonic milliseconds). Like the
 * kernel, everything here runs on the central SINTRAN thread.
 *
 * A link is named by the logical unit the host gave it; XROUT's XSLKI (START-LINK) starts it.
 * The other system is known by the node number its UA carries (lane 2: SABM info 100, UA info
 * 901), taken to be its XMSG system number, as libxmsg does.
 *
 * What is built is what nd-lang probe MONYQ measured on lane 2
 * (docs/measurements/xmsg-remote-hdlc-2026-12-06.md there):
 *  - the link start: SABM from the side that ran START-LINK, UA and RR back (libxmsg LAPB);
 *  - the reachability exchange (second slice, docs/measurements/xmsg-remote-hdlc-2-2026-12-06.md
 *    section 5): an idle link sends nothing; the first time a message waits for a system, SINTRAN
 *    sent a reachability request of its own (Flags1 FFFF), and the data followed the reply at
 *    Flags1 0000. This module does the same: the message is held until the reply (or the other
 *    side's own request, which libxmsg answers). No reply in 5 s stops by name (not measured).
 *    mon_xmsg_net_send_reach stays for a host that wants to send one itself;
 *  - letters from the other system to XROUT (port word 0) go to ndmonlib's XROUT;
 *  - data frames out (mon_xmsg.h MonXmsgNetSend), data frames in (to the kernel), a secure message
 *    refused XEIMA (back to the sender as XMTRE).
 * Everything else stops by name: mon_xmsg_net_input and mon_xmsg_net_tick give MON_XMSG_NOT_BUILT
 * and *why, and the host stops the system as for any MON call that stops by name.
 */
#ifndef MON_XMSG_NET_H
#define MON_XMSG_NET_H

#include <stddef.h>
#include <stdint.h>
#include "mon_xmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The host's transport for one link: write takes encoded bytes and gives how many it accepted
 * (0 or negative: none). */
typedef struct MonXmsgLinkIo {
    void *ctx;
    int (*write)(void *ctx, const uint8_t *bytes, size_t len);
} MonXmsgLinkIo;

#define MON_XMSG_NET_LINKS 4u

typedef struct MonXmsgNet MonXmsgNet;

/* The network of kernel k; it attaches itself (mon_xmsg_set_net). NULL when out of memory. */
MonXmsgNet *mon_xmsg_net_create(MonXmsg *k);
/* Detach from the kernel and free everything. NULL is allowed. */
void mon_xmsg_net_destroy(MonXmsgNet *n);

/* A link on logical unit lu over io. 1, or 0 when lu is taken, io is incomplete or the table
 * (MON_XMSG_NET_LINKS) is full. Nothing is sent until XSLKI starts it. */
int mon_xmsg_net_link_add(MonXmsgNet *n, uint16_t lu, const MonXmsgLinkIo *io);

/* The host's transport for one link on the ND Ethernet link: send_frame takes one whole Ethernet
 * frame (destination MAC onward, no FCS) and gives its length, or a negative value when it could not
 * be sent. */
typedef struct MonXmsgFrameIo {
    void *ctx;
    int (*send_frame)(void *ctx, const uint8_t *frame, size_t len);
} MonXmsgFrameIo;

/* A link on logical unit lu on the ND Ethernet link (libxmsg xmsg_node_init_ndeth, the link layer
 * SINTRAN and COSMOS use on Ethernet; a port of RetroIO NdLinkLayer) in place of LAPB over HDLC.
 * Frames come in with mon_xmsg_net_input_frame. peer_system is the system the connection is
 * opened to when XSLKI (START-LINK) starts the link or the line comes back; local_link_id is this
 * side's link id, never 0. Everything above the link (XROUT, the reachability exchange, resends,
 * link_lost / link_back) is the same as on HDLC. START-LINK opens the connection: libxmsg's request
 * (kind 0F), repeated as a SINTRAN K repeats its own. MEASURED on a private hub, 2026-12-19 (libxmsg
 * link/README.md "How a SINTRAN K opens a connection on Ethernet"): the K opened to a known system by
 * itself, nobody typed START-LINK, with requests of the same shape as ours, eleven per burst, bursts
 * 15 s apart and doubling, its link id one up per burst; its first id differs per boot and where it
 * comes from is NOT known, so local_link_id is the host's. 1, or 0 when lu is taken, local_link_id is 0, io is
 * incomplete, the table (MON_XMSG_NET_LINKS) is full or memory ran out. */
int mon_xmsg_net_link_add_ndeth(MonXmsgNet *n, uint16_t lu, uint16_t local_link_id, uint16_t peer_system,
                                const MonXmsgFrameIo *io);

/* One whole Ethernet frame the host read for the Ethernet link lu. 1, or MON_XMSG_NOT_BUILT and *why,
 * or 0 for an unknown lu or a link that is not an Ethernet link. A frame the link drops (not for this
 * system, broken) is not an error. */
int mon_xmsg_net_input_frame(MonXmsgNet *n, uint16_t lu, const uint8_t *frame, size_t len, uint32_t now_ms,
                             const char **why);

/* Bytes the host read from the transport of link lu. 1, or MON_XMSG_NOT_BUILT and *why (a case
 * not measured came in), or 0 for an unknown lu or an Ethernet link (mon_xmsg_net_input_frame). */
int mon_xmsg_net_input(MonXmsgNet *n, uint16_t lu, const uint8_t *bytes, size_t len, uint32_t now_ms,
                       const char **why);
/* Timers (LAPB retries, the settle time after link-up). Call at least every 100 ms. 1, or
 * MON_XMSG_NOT_BUILT and *why. */
int mon_xmsg_net_tick(MonXmsgNet *n, uint32_t now_ms, const char **why);

/* The host sends a reachability request on link lu (what the capture node did in the MONYQ run).
 * 1, or 0 when the link is not up. */
int mon_xmsg_net_send_reach(MonXmsgNet *n, uint16_t lu, uint32_t now_ms);

/* The host's transport of link lu closed (the TCP line was cut). The link goes down without a frame,
 * the reachability exchange with the other system is forgotten, and until the line is back XROUT sends
 * a letter for that system back with XRNRO (CONNECT-TO: "Remote system <name> not available"), as
 * measured on lane 2 (nd-lang docs/measurements/xmsg-link-drop-lane2-2026-12-12.md). One letter on the
 * link without its acknowledgement goes back to its sender (XMTRE, XERNA) 25 s after it was sent and is
 * never sent again (xmsg-link-cut-with-letter-lane2-2026-12-12.md); more than one, or messages still
 * waiting, are not measured and stop by name (the next input or tick gives MON_XMSG_NOT_BUILT).
 * 1, or 0 for an unknown lu. */
int mon_xmsg_net_link_lost(MonXmsgNet *n, uint16_t lu);

/* The host's transport of link lu is back (a new TCP connection). A side that started the link
 * (START-LINK) sends SABM again by itself, as both lane-2 SINTRANs did; a side that did not waits for
 * the other's SABM. 1, 0 for an unknown lu, or MON_XMSG_NOT_BUILT when libxmsg could not send SABM. */
int mon_xmsg_net_link_back(MonXmsgNet *n, uint16_t lu, uint32_t now_ms);

/* 1 when link lu is up and settled (data may flow), 0 when not. */
int mon_xmsg_net_link_ready(const MonXmsgNet *n, uint16_t lu);

/* The libxmsg node of the ready link to `system` (its peer node number), or NULL when there is no
 * such link or it is not ready. For a session of the host's own beside the link's, such as the
 * COSMOS file-access client (src/cosmos/mon_fa_client.h, BUGS.md M91): the node gives that session
 * the frames for its own port, before the kernel is asked about any port (reject_closed_ports). The
 * node belongs to the link: valid until mon_xmsg_net_destroy; call on the thread that feeds the
 * link. */
struct XmsgNode *mon_xmsg_net_node(MonXmsgNet *n, uint16_t system);

/* The node of the ready link to `system` for a session of the host's own, as mon_xmsg_net_node, but
 * only after the reachability exchange with that system was made: SINTRAN sends a request of its own
 * before its first data and the data only after the reply (xmsg-remote-hdlc-2-2026-12-06.md section
 * 5), as this layer's own messages do. When the exchange was not made, this call starts it (once) and
 * answers 0; call again while the link runs (mon_xmsg_net_input, mon_xmsg_net_tick) until it answers
 * 1. A tick stops by name when no reply comes in 5 s. A session that sends on the node before the
 * exchange spends Flags1 numbers the exchange then starts again at 0: the peer, which remembers the
 * numbers it took, takes the next frames for repeats and drops them (sintranx fa_link_app, 2026-12-09:
 * the first COPY-FILE request after the link came up went at Flags1 0000 a second time and was never
 * answered).
 * 1 and *node set; 0 the exchange is under way (*node NULL); -1 no ready link to that system or the
 * request could not be sent (*node NULL). */
int mon_xmsg_net_node_reach(MonXmsgNet *n, uint16_t system, struct XmsgNode **node);

#ifdef __cplusplus
}
#endif

#endif /* MON_XMSG_NET_H */
