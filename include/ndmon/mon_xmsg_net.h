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
 *  - SINTRAN sent no reachability request itself and answered the other side's with a reply; only
 *    after that did messages go out. So this module answers a request (libxmsg does) and sends
 *    nothing before one came. mon_xmsg_net_send_reach is the HOST's action, as the capture node's
 *    was in that run - not something SINTRAN was seen to do;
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

/* Bytes the host read from the transport of link lu. 1, or MON_XMSG_NOT_BUILT and *why (a case
 * not measured came in), or 0 for an unknown lu. */
int mon_xmsg_net_input(MonXmsgNet *n, uint16_t lu, const uint8_t *bytes, size_t len, uint32_t now_ms,
                       const char **why);
/* Timers (LAPB retries, the settle time after link-up). Call at least every 100 ms. 1, or
 * MON_XMSG_NOT_BUILT and *why. */
int mon_xmsg_net_tick(MonXmsgNet *n, uint32_t now_ms, const char **why);

/* The host sends a reachability request on link lu (what the capture node did in the MONYQ run).
 * 1, or 0 when the link is not up. */
int mon_xmsg_net_send_reach(MonXmsgNet *n, uint16_t lu, uint32_t now_ms);

/* 1 when link lu is up and settled (data may flow), 0 when not. */
int mon_xmsg_net_link_ready(const MonXmsgNet *n, uint16_t lu);

#ifdef __cplusplus
}
#endif

#endif /* MON_XMSG_NET_H */
