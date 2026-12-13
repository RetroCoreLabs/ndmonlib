/*
 * mon_tadadm_service.c - TADADM as a service on ndmonlib's XMSG kernel (mon_tadadm_service.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * Sources: nd-lang docs/measurements/tad-login-lane2-2026-12-07.md (section 6, the guest MON trace of
 * TADADM and CONNECT-TO on lane 2), nd-lang docs/measurements/xmsg-tadadm-functions-2026-12-06.md, and
 * sintranx src/docs/analysis-tadadm-connect-to.md "Measured on lane 2" (TADADM's start-up in order).
 * Where a choice below was not measured, the comment says so and BUGS.md M80 lists it.
 */
#include "mon_tadadm_service.h"

#include <stdio.h>
#include <string.h>

/* The size of the buffers TADADM and the driver take with XFGET: NOT MEASURED (the trace gives the
 * calls, not A). Large enough for every message measured (the XSGNI answer, the 28-byte answer). */
#define SVC_BUFFER 128u

static int stop_text(const char **why, char *buf, size_t max, const char *what, int st) {
    snprintf(buf, max, "%s gave %d: not measured", what, st); /* BUGS.md M80 */
    *why = buf;
    return MON_TADADM_STOP;
}

int mon_tadadm_service_start(MonTadadmService *s, MonXmsg *k, const char **why) {
    static char text[256];
    if (!k) {
        *why = "START-TADADM: XMSG is not running (TADADM's XFDUM check; the answer then is not measured)";
        return MON_TADADM_STOP;
    }
    if (s->phase != MON_TADADM_SVC_STOPPED || s->port != 0u || s->port2 != 0u) {
        *why = "START-TADADM while TADADM runs, or again after STOP-TADADM: not measured"; /* BUGS.md M80 */
        return MON_TADADM_STOP;
    }
    s->k = k;
    mon_tadadm_start(&s->adm);
    /* 1. XFPRV with A = -1: T 1 on lane 2; the task is privileged from then on, as through the MON 200B
     *    door (mon_xmsg_set_privileged: XFM2P of its ports answers T 2). 2. XFOPN, XFP2M. */
    int st = mon_xmsg_set_privileged(k, MON_TADADM_TASK, 1);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFPRV", st);
    st = mon_xmsg_open(k, MON_TADADM_TASK, &s->port);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFOPN", st);
    st = mon_xmsg_p2m(k, MON_TADADM_TASK, s->port, &s->magic);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFP2M", st);
    /* 3. XFGET and the XSGNI letter `00 45 00 06 01 04 00 64 00 00` (parameter 1 = the system, port
     *    word 0), sent XFSND+XFSEC+XFROU. */
    uint16_t msg = 0;
    st = mon_xmsg_get(k, MON_TADADM_TASK, SVC_BUFFER, &msg);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFGET", st);
    const uint16_t sys = mon_xmsg_system_number_of(k);
    const uint8_t gni[10] = {0x00, 0x45, 0x00, 0x06, 0x01, 0x04, (uint8_t)(sys >> 8), (uint8_t)sys, 0x00, 0x00};
    uint32_t written = 0;
    st = mon_xmsg_write(k, MON_TADADM_TASK, 0u, gni, sizeof gni, 0, &written);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFWRI of the XSGNI letter", st);
    st = mon_xmsg_send_xrout(k, MON_TADADM_TASK, MON_XF_OPT_SEC, s->port);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XSGNI letter to XROUT", st);
    s->phase = MON_TADADM_SVC_WAIT_GNI;
    return MON_TADADM_OK;
}

void mon_tadadm_service_stop(MonTadadmService *s) {
    mon_tadadm_stop(&s->adm);
    /* XFCLS on port 11B (measured). The second port: what STOP-TADADM does with it was not seen. */
    if (s->k && s->port != 0u) (void)mon_xmsg_close(s->k, MON_TADADM_TASK, (int32_t)s->port);
    s->port = 0u;
    s->phase = MON_TADADM_SVC_STOPPED;
}

/* XROUT's answer to one of the start-up letters, on TADADM's port: 1 taken (bytes in b, *n), 0 none
 * yet, or MON_TADADM_STOP. */
static int startup_answer(MonTadadmService *s, uint8_t *b, uint32_t *n, const char **why) {
    static char text[256];
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    /* The XSGNI answer: how TADADM reads it is not in the measurement ("it reads the answer"); the
     * XSNAM answer: XFRRH+XFWTF. Inside ndmonlib both are the same kernel receive. */
    const int type = mon_xmsg_receive(s->k, MON_TADADM_TASK, 0u, s->port, &r);
    if (type == 0) return 0;
    if (type != MON_XM_ROU) return stop_text(why, text, sizeof text, "TADADM's start-up: XROUT's answer (type)", type);
    const int st = mon_xmsg_read(s->k, MON_TADADM_TASK, b, SVC_BUFFER, 0, n);
    (void)mon_xmsg_release(s->k, MON_TADADM_TASK);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's start-up: XFREA of XROUT's answer", st);
    return 1;
}

/* A header-only message `00 00 00 02 <type> 00` to the TAD's partner from TADADM's second port, as
 * section 6 steps 8 and 9: XFM2P, XFGET, XFSCM, XFWHD, XFSND 121014B (XFSEC + XFHIP + XFWTF). The
 * second port is opened the first time it is needed: when TADADM opened 14B on lane 2 was not seen. */
static int to_partner(MonTadadmService *s, const MonTad *tad, uint8_t type, const char **why) {
    static char text[256];
    /* A partner on another system: nd-lang docs/measurements/tad-driver-wire-2026-12-07.md sections 1-5
     * show every frame of the session after ESCAPE, after the log-in and after the log-out, and TADADM
     * sent no FCh or FDh at those places (7POLL came from its port at other times, section 5: when is
     * not measured and is not built). */
    if (tad->partner_system != mon_xmsg_system_number_of(s->k)) return MON_TADADM_OK;
    MonXmsg *k = s->k;
    int st;
    if (s->port2 == 0u) {
        st = mon_xmsg_open(k, MON_TADADM_TASK, &s->port2);
        if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFOPN of its second port", st);
        st = mon_xmsg_p2m(k, MON_TADADM_TASK, s->port2, &s->magic2);
        if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFP2M of its second port", st);
    }
    uint16_t port = 0, system = 0;
    st = mon_xmsg_m2p(k, tad->partner_magic, &port, &system);
    if (st < 1) return stop_text(why, text, sizeof text, "TADADM's XFM2P of the partner", st);
    uint16_t msg = 0;
    /* SVC_BUFFER, not measured. The FDh message crossed to another system on lane 2 with XMCSM 0006h
     * (connect-to-remote-lane2-2026-12-08.md section 5 frame 47), which by the rule in mon_xmsg.h is a
     * 6-byte buffer; with 6 here the real CONNECT-TO's next XFWRI into it gave XMSG error -21 after
     * the log-in on this system (sintranx ctest connect_to_app, 2026-12-08). Unresolved: BUGS.md M80. */
    st = mon_xmsg_get(k, MON_TADADM_TASK, SVC_BUFFER, &msg);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFGET", st);
    st = mon_xmsg_set_current(k, MON_TADADM_TASK, msg, -1);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSCM", st);
    uint8_t h[MON_TADADM_HEADER];
    mon_tadadm_header(type, h);
    st = mon_xmsg_write_header(k, MON_TADADM_TASK, h);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFWHD", st);
    /* XFWTF has nothing to wait for on a local port (as the door, mon_200B XFSND) */
    st = mon_xmsg_send(k, MON_TADADM_TASK, MON_XF_OPT_SEC | MON_XF_OPT_HIP, tad->partner_magic, s->port2);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSND 121014B to the partner", st);
    return MON_TADADM_OK;
}

/* The HOLD loop's constants (segment 036 S3TAD): the HOLD at 111151B-111154B is 3 units of type 2
 * (seconds); the counter's start value at 111150B is 177754B (-20). */
#define POLL_HOLD_MS 3000u
#define POLL_ROUND (-20)
/* TADADM's FD in the walk: XFGET with A 6 (lane 2, the host-timed trace, 105.655 s), so a 6-byte buffer. */
#define POLL_BUFFER 6u

/* One FD of the walk (115144B): XFGET 6 bytes, XFSCM, XFWHD, XFSND 121014B from TADADM's port (X 11B on lane
 * 2; on the wire its source port 04EBh). XFWTF's wait (the other system's acknowledgement) is made by
 * mon_tadadm_service_tick. */
static int poll_fd(MonTadadmService *s, const MonTad *tad, const char **why) {
    static char text[256];
    MonXmsg *k = s->k;
    uint16_t msg = 0;
    int st = mon_xmsg_get(k, MON_TADADM_TASK, POLL_BUFFER, &msg);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFGET for the FD poll", st);
    st = mon_xmsg_set_current(k, MON_TADADM_TASK, msg, -1);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSCM for the FD poll", st);
    uint8_t h[MON_TADADM_HEADER];
    mon_tadadm_header(MON_TADADM_TYPE_ESCAPE, h);
    st = mon_xmsg_write_header(k, MON_TADADM_TASK, h);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFWHD for the FD poll", st);
    st = mon_xmsg_send(k, MON_TADADM_TASK, MON_XF_OPT_SEC | MON_XF_OPT_HIP, tad->partner_magic, s->port);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSND 121014B of the FD poll", st);
    return MON_TADADM_OK;
}

int mon_tadadm_service_tick(MonTadadmService *s, uint32_t now_ms, const char **why) {
    if (s->phase != MON_TADADM_SVC_SERVING || !s->k) return MON_TADADM_OK;
    if (!s->poll_started) {
        /* The first step call: the counter -20 goes to -19 and the first HOLD starts. */
        s->poll_started = true;
        s->poll_counter = POLL_ROUND + 1;
        s->hold_end_ms = now_ms + POLL_HOLD_MS;
        return MON_TADADM_OK;
    }
    for (;;) {
        if (s->fd_wait_system != 0u) {
            /* The FD's XFSND 121014B (XFWTF) to another system returns when that system's acknowledgement
             * of the message arrives: on lane 2 the return came 1 ms after the acknowledgement frame, 0.19 s
             * after the call (nd-lang docs/measurements/tadadm-fd-xfwtf-lane2-2026-12-08.md). The walk goes
             * on from that moment. */
            static char text[200];
            const MonXmsgNetOps *ops = mon_xmsg_net(s->k);
            if (!ops || !ops->unacknowledged) {
                (void)snprintf(text, sizeof text,
                               "TADADM's FD XFSND 121014B (XFWTF) to system %u: the network cannot say when it is acknowledged",
                               (unsigned)s->fd_wait_system);
                *why = text;
                return MON_TADADM_STOP;
            }
            uint32_t acked_ms = 0;
            if (ops->unacknowledged(ops->ctx, s->fd_wait_system, &acked_ms) > 0) return MON_TADADM_OK;
            s->fd_wait_system = 0u;
            s->step_ms = acked_ms;
        }
        if (s->walking && s->walk_pos < s->walk_len) {
            /* One step call of the walk (114735B): one FD. */
            const MonTadLink *l = &s->links[s->walk[s->walk_pos++]];
            if (!l->used || !l->tad || l->tad->portno == 0u) continue;
            if (poll_fd(s, l->tad, why) != MON_TADADM_OK) return MON_TADADM_STOP;
            /* To a partner on this system the XFSND 121014B returned in the same millisecond on lane 2
             * (nd-lang docs/measurements/tadadm-fd-local-lane2-2026-12-08.md): nothing to wait for. */
            if (l->tad->partner_system != mon_xmsg_system_number_of(s->k)) s->fd_wait_system = l->tad->partner_system;
            continue;
        }
        if (s->walking) {
            /* The call after the walk (index = limit) counts the counter again and HOLDs. */
            s->walking = false;
            s->poll_counter++;
            s->hold_end_ms = s->step_ms + POLL_HOLD_MS;
        }
        if ((int32_t)(now_ms - s->hold_end_ms) < 0) return MON_TADADM_OK;
        /* The HOLD ended: the next step call. MIN the counter; at 0 the list is made again. */
        s->step_ms = s->hold_end_ms;
        s->poll_counter++;
        if (s->poll_counter == 0) {
            s->poll_counter = POLL_ROUND;
            s->walk_len = 0u;
            s->walk_pos = 0u;
            for (size_t i = 0; i < MON_TAD_LINKS; i++) {
                const MonTadLink *l = &s->links[i];
                /* Every bound TAD, whatever system its partner is on: the carve's list has no system test,
                 * and lane 2 polled a partner on this system too, every 57.000 s
                 * (nd-lang docs/measurements/tadadm-fd-local-lane2-2026-12-08.md). The list's order (grouped
                 * by the partner's system, 115005B) is not built: one entry per link, in link order. */
                if (!l->used || !l->tad || l->tad->portno == 0u) continue;
                s->walk[s->walk_len++] = (uint8_t)i;
            }
            /* With TADs in the list the rebuild call returns into the walk and does not HOLD (115005B's
             * MIN of its return address). */
            if (s->walk_len > 0u) {
                s->walking = true;
                continue;
            }
        }
        s->hold_end_ms += POLL_HOLD_MS;
    }
}

int mon_tadadm_service_wake(const MonTadadmService *s, uint32_t now_ms, uint32_t *due_ms) {
    *due_ms = now_ms;
    if (s->phase != MON_TADADM_SVC_SERVING || !s->k) return MON_TADADM_WAKE_NONE;
    /* The first tick starts the first HOLD: due at once. */
    if (!s->poll_started) return MON_TADADM_WAKE_AT;
    /* The FD's XFSND 121014B (XFWTF) to another system returns at the acknowledgement: no time is due. */
    if (s->fd_wait_system != 0u) return MON_TADADM_WAKE_ON_ACK;
    /* A walk not ended yet: the next step is due at once. */
    if (s->walking) return MON_TADADM_WAKE_AT;
    *due_ms = s->hold_end_ms;
    return MON_TADADM_WAKE_AT;
}

/* The routed connect letter (type XMROU): the free/busy count, written over the letter with XFWRI+XFRES
 * and sent plain to the sender (section 6 step 4). */
static int serve_letter(MonTadadmService *s, uint32_t sender, const char **why) {
    static char text[256];
    MonXmsg *k = s->k;
    uint8_t out[MON_TADADM_COUNT_ANSWER];
    int st = 1;
    if ((sender >> 16) != mon_xmsg_system_number_of(k)) {
        /* From another system: not read (mon_tadadm_remote_letter). */
        if (mon_tadadm_remote_letter(&s->adm, out, why) != MON_TADADM_OK) return MON_TADADM_STOP;
    } else {
        uint8_t b[SVC_BUFFER];
        uint32_t n = 0;
        st = mon_xmsg_read(k, MON_TADADM_TASK, b, sizeof b, 0, &n);
        if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFREA of the routed letter", st);
        if (mon_tadadm_connect_letter(&s->adm, b, n, out, why) != MON_TADADM_OK) return MON_TADADM_STOP;
    }
    uint32_t written = 0;
    st = mon_xmsg_write(k, MON_TADADM_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if (st != 1 || written != sizeof out)
        return stop_text(why, text, sizeof text, "TADADM's XFWRI+XFRES of the free/busy answer", st);
    st = mon_xmsg_send(k, MON_TADADM_TASK, 0u, sender, s->port);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSND of the free/busy answer", st);
    return MON_TADADM_OK;
}

/* The connect request (type XMTNO): section 6 steps 6 and 7. */
static int serve_request(MonTadadmService *s, uint32_t sender, const char **why) {
    static char text[256];
    MonXmsg *k = s->k;
    uint8_t b[SVC_BUFFER];
    uint32_t n = 0;
    int st = mon_xmsg_read(k, MON_TADADM_TASK, b, sizeof b, 0, &n);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFREA of the connect request", st);
    /* The TAD's port. On lane 2 TADADM's XFP2M named port 13B, which no level-1 program had opened:
     * the driver's (INIBDR opens one when PORTNO is 0, NPL source J; on L not traced). Here the driver
     * task opens it. Both lane-2 connections got 13B, so the port is closed again at DISCONN. */
    uint16_t tport = 0;
    st = mon_xmsg_open(k, MON_TAD_DRIVER_TASK, &tport);
    if (st != 1) return stop_text(why, text, sizeof text, "the TAD driver's XFOPN", st);
    MonTadadmPorts p;
    memset(&p, 0, sizeof p);
    p.tad_port = tport;
    st = mon_xmsg_p2m(k, MON_TAD_DRIVER_TASK, tport, &p.tad_magic);
    if (st == 1) {
        uint16_t pport = 0, psys = 0;
        st = mon_xmsg_m2p(k, sender, &pport, &psys);
        p.partner_system = psys;
        p.partner_magic = sender;
        p.partner_port = pport;
    }
    if (st < 1) {
        (void)mon_xmsg_close(k, MON_TAD_DRIVER_TASK, (int32_t)tport);
        return stop_text(why, text, sizeof text, "XFP2M/XFM2P for the connect", st);
    }
    uint8_t out[MON_TADADM_CONNECT_ANSWER];
    MonTad *tad = NULL;
    if (mon_tadadm_connect_request(&s->adm, b, n, &p, out, &tad, why) != MON_TADADM_OK) {
        (void)mon_xmsg_close(k, MON_TAD_DRIVER_TASK, (int32_t)tport);
        return MON_TADADM_STOP;
    }
    /* The driver's side of the bound TAD (mon_tad_driver.h), from the bind on. */
    if (!mon_tad_link_open(s->links, MON_TAD_LINKS, tad, k, MON_TAD_DRIVER_TASK)) {
        *why = "the TAD driver: more TADs bound at once than links (MON_TAD_LINKS)";
        return MON_TADADM_STOP;
    }
    /* XFWRI and XFSND of the answer, no XFGET between: written over the request. Which XFSND form
     * (TADADM has plain, XFROU+XFSEC, XFSEC+XFHIP+XFWTF, XFROU+XFHIP) was not told apart in the trace;
     * plain, as its free/busy answer. */
    uint32_t written = 0;
    st = mon_xmsg_write(k, MON_TADADM_TASK, MON_XF_OPT_RES, out, sizeof out, 0, &written);
    if ((st != 1 || written != sizeof out) && (sender >> 16) != mon_xmsg_system_number_of(k)) {
        /* The request came from another system: the kernel keeps such a message in a buffer of its own
         * length (mon_xmsg_net_deliver), and what size SINTRAN III gives it was not measured. */
        snprintf(text, sizeof text,
                 "TADADM: the 28-byte answer written over a %u-byte connect request from another system "
                 "(system %u) does not fit: the size of that buffer in SINTRAN III is not measured", /* BUGS.md M80 */
                 (unsigned)n, (unsigned)(sender >> 16));
        *why = text;
        return MON_TADADM_STOP;
    }
    if (st != 1 || written != sizeof out)
        return stop_text(why, text, sizeof text, "TADADM's XFWRI of the 28-byte answer (over the request)", st);
    st = mon_xmsg_send(k, MON_TADADM_TASK, 0u, sender, s->port);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFSND of the 28-byte answer", st);
    /* The driver's first letter `00 00 00 02 18 00` from the TAD's port (section 6 step 7, as CONNECT-TO
     * read it). The driver's own XMSG calls are not traced: its send options are not known; plain. */
    uint16_t msg = 0;
    static const uint8_t first[6] = {0x00, 0x00, 0x00, 0x02, 0x18, 0x00};
    /* 264 bytes: this letter crossed to another system with XMCSM 0108h, the buffer size
     * (connect-to-remote-lane2-2026-12-08.md section 5 frame 8; mon_xmsg.h). */
    st = mon_xmsg_get(k, MON_TAD_DRIVER_TASK, MON_TAD_LETTER_MAX, &msg);
    if (st == 1) st = mon_xmsg_write(k, MON_TAD_DRIVER_TASK, 0u, first, sizeof first, 0, &written);
    if (st == 1) st = mon_xmsg_send(k, MON_TAD_DRIVER_TASK, 0u, sender, tport);
    if (st != 1) return stop_text(why, text, sizeof text, "the TAD driver's first letter (18h)", st);
    return MON_TADADM_OK;
}

/* What the host and the service do after one partner letter (MonTadLink.event). */
static int driver_event(MonTadadmService *s, MonTadLink *l, uint16_t port, const char **why) {
    static char text[256];
    const int ev = l->event;
    if (ev == MON_TAD_EV_NONE) return MON_TADADM_OK;
    MonSession *session = NULL;
    MonLogIn *login = NULL;
    if (!s->host_fn) {
        *why = "the TAD driver: an event with no host function (MonTadadmService.host_fn)";
        return MON_TADADM_STOP;
    }
    if (ev == MON_TAD_EV_DISCONNECTED) {
        /* The TAD is free: the port is closed (both lane-2 connections got 13B again). */
        (void)mon_xmsg_close(s->k, MON_TAD_DRIVER_TASK, (int32_t)port);
        const int ok = s->host_fn(s->host, l, ev, &session, &login);
        mon_tad_link_close(l);
        if (!ok) {
            *why = "the host refused the TAD's disconnect";
            return MON_TADADM_STOP;
        }
        return MON_TADADM_OK;
    }
    if (!s->host_fn(s->host, l, ev, &session, &login)) {
        snprintf(text, sizeof text, "the host stopped at TAD event %d", ev);
        *why = text;
        return MON_TADADM_STOP;
    }
    if (ev != MON_TAD_EV_ENTER) return MON_TADADM_OK;
    if (!session || !login) {
        *why = "ESCAPE at ENTER on a TAD: the host gave no session or log-in record";
        return MON_TADADM_STOP;
    }
    char add_why[120];
    if (mon_session_add_why(session, l->tad->lu, add_why, sizeof add_why) != l->tad->lu) {
        snprintf(text, sizeof text, "ESCAPE on TAD %u: its session could not be put on the list: %s",
                 (unsigned)l->tad->lu, add_why);
        *why = text;
        return MON_TADADM_STOP;
    }
    MonSession *before = mon_session_serve(session);
    const int ok = mon_tad_link_enter(l, session, login, why);
    (void)mon_session_serve(before);
    if (!ok) return MON_TADADM_STOP;
    /* FDh to a partner on this system after the ESCAPE (tad-login-lane2-2026-12-07.md section 6). It is
     * sent XFSEC+XFHIP, so the kernel puts it first on the partner's port, ahead of the banner letter
     * sent above. That order on one system is NOT MEASURED: the lane-2 trace shows FDh was sent, not
     * where the partner found it among the driver's letters (BUGS.md M80). The same holds for FCh after
     * the log-in. */
    return to_partner(s, l->tad, MON_TADADM_TYPE_ESCAPE, why);
}

/* The 28h record on the second port: XFRCV+XFWTF, XFREA, XFREL, XFM2P (section 6 step 8). The TAD is
 * the one whose partner sent it. */
static int serve_record(MonTadadmService *s, uint32_t sender, const char **why) {
    static char text[256];
    MonXmsg *k = s->k;
    uint8_t b[SVC_BUFFER];
    uint32_t n = 0;
    int st = mon_xmsg_read(k, MON_TADADM_TASK, b, sizeof b, 0, &n);
    (void)mon_xmsg_release(k, MON_TADADM_TASK);
    if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XFREA of the 28h record", st);
    MonSystem *sys = mon_system();
    for (size_t i = 0; i < sys->tad_count; i++) {
        MonTad *tad = &sys->tads[i];
        if (tad->portno != 0u && tad->partner_magic == sender) return mon_tadadm_user_record(tad, b, n, why);
    }
    *why = "TADADM: a message on its second port from a port that is no TAD's partner: not measured"; /* BUGS.md M80 */
    return MON_TADADM_STOP;
}

int mon_tadadm_service_run(MonTadadmService *s, const char **why) {
    static char text[256];
    if (s->phase == MON_TADADM_SVC_STOPPED || !s->k) return MON_TADADM_OK;
    MonXmsg *k = s->k;
    uint8_t b[SVC_BUFFER];
    uint32_t n = 0;
    if (s->phase == MON_TADADM_SVC_WAIT_GNI) {
        const int got = startup_answer(s, b, &n, why);
        if (got <= 0) return got == 0 ? MON_TADADM_OK : MON_TADADM_STOP;
        /* Lane 2: system 100, *XM-FIDO. What TADADM does with the name is not known; only the XRSOK
         * status (byte 1 = 0) was seen. */
        if (n < 4u || b[1] != 0u) {
            *why = "TADADM: an XSGNI answer that is not XRSOK: not measured"; /* BUGS.md M80 */
            return MON_TADADM_STOP;
        }
        /* 4. XSNAM *TADADM: the letter `00 42 00 08 FF 07 "*TADADM"`, sent XFSND+XFROU. */
        static const uint8_t nam[13] = {0x00, 0x42, 0x00, 0x08, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A', 'D', 'M'};
        uint16_t msg = 0;
        uint32_t written = 0;
        int st = mon_xmsg_get(k, MON_TADADM_TASK, SVC_BUFFER, &msg);
        if (st == 1) st = mon_xmsg_write(k, MON_TADADM_TASK, 0u, nam, sizeof nam, 0, &written);
        if (st == 1) st = mon_xmsg_send_xrout(k, MON_TADADM_TASK, 0u, s->port);
        if (st != 1) return stop_text(why, text, sizeof text, "TADADM's XSNAM letter", st);
        s->phase = MON_TADADM_SVC_WAIT_NAME;
        return MON_TADADM_OK;
    }
    if (s->phase == MON_TADADM_SVC_WAIT_NAME) {
        const int got = startup_answer(s, b, &n, why);
        if (got <= 0) return got == 0 ? MON_TADADM_OK : MON_TADADM_STOP;
        static const uint8_t ok[4] = {0x00, 0x00, 0x00, 0x00}; /* MONYG V: four bytes of 0 */
        if (n != 4u || memcmp(b, ok, 4u) != 0) {
            *why = "TADADM: an XSNAM answer other than XRSOK: not measured"; /* BUGS.md M80 */
            return MON_TADADM_STOP;
        }
        /* 5. XFREL (done), XFDUM, MON 123B: nothing for the kernel. */
        s->phase = MON_TADADM_SVC_SERVING;
        return MON_TADADM_OK;
    }
    /* Serving. TADADM's port: routed letters and connect requests. */
    for (;;) {
        MonXmsgReceived r;
        memset(&r, 0, sizeof r);
        const int type = mon_xmsg_receive(k, MON_TADADM_TASK, 0u, s->port, &r);
        if (type == 0) break;
        if (type < 0) return stop_text(why, text, sizeof text, "TADADM's XFRCV", type);
        int st;
        if (type == MON_XM_ROU) st = serve_letter(s, r.sender_magic, why);
        else if (type == MON_XM_TNO) st = serve_request(s, r.sender_magic, why);
        else {
            snprintf(text, sizeof text, "TADADM: a message of type %d on its port: not measured", type); /* BUGS.md M80 */
            *why = text;
            st = MON_TADADM_STOP;
        }
        if (st != MON_TADADM_OK) return st;
    }
    if (s->port2 != 0u) {
        for (;;) {
            MonXmsgReceived r;
            memset(&r, 0, sizeof r);
            const int type = mon_xmsg_receive(k, MON_TADADM_TASK, 0u, s->port2, &r);
            if (type == 0) break;
            if (type < 0) return stop_text(why, text, sizeof text, "TADADM's XFRCV on its second port", type);
            if (serve_record(s, r.sender_magic, why) != MON_TADADM_OK) return MON_TADADM_STOP;
        }
    }
    /* The TAD driver's ports: the partner's letters (mon_tad_driver.h), one at a time. */
    MonSystem *sys = mon_system();
    for (size_t i = 0; i < sys->tad_count; i++) {
        MonTad *tad = &sys->tads[i];
        for (;;) {
            const uint16_t port = tad->portno;
            if (port == 0u || mon_xmsg_port_owner(k, port) != MON_TAD_DRIVER_TASK) break;
            MonXmsgReceived r;
            memset(&r, 0, sizeof r);
            const int type = mon_xmsg_receive(k, MON_TAD_DRIVER_TASK, 0u, port, &r);
            if (type == 0) break;
            if (type < 0) return stop_text(why, text, sizeof text, "the TAD driver's receive", type);
            uint8_t lb[MON_TAD_LETTER_MAX];
            const int st = mon_xmsg_read(k, MON_TAD_DRIVER_TASK, lb, sizeof lb, 0, &n);
            (void)mon_xmsg_release(k, MON_TAD_DRIVER_TASK);
            if (st != 1) return stop_text(why, text, sizeof text, "the TAD driver's read", st);
            MonTadLink *l = mon_tad_link_find(s->links, MON_TAD_LINKS, tad);
            if (!l) {
                *why = "the TAD driver: a letter on a TAD port with no link";
                return MON_TADADM_STOP;
            }
            if (!mon_tad_link_partner(l, lb, n, why)) return MON_TADADM_STOP;
            if (driver_event(s, l, port, why) != MON_TADADM_OK) return MON_TADADM_STOP;
        }
    }
    return MON_TADADM_OK;
}

int mon_tadadm_service_login_done(MonTadadmService *s, MonTad *tad, bool right, const char **why) {
    MonTadLink *l = mon_tad_link_find(s->links, MON_TAD_LINKS, tad);
    if (!l || !l->session || !l->login) {
        *why = "the log-in's answer on a TAD with no log-in";
        return MON_TADADM_STOP;
    }
    if (!right) {
        *why = "a wrong name or password on a TAD: what the driver sends then is not measured on the wire"; /* BUGS.md M80 */
        return MON_TADADM_STOP;
    }
    MonSession *before = mon_session_serve(l->session);
    const int r = mon_login_done(l->login, true);
    (void)mon_session_serve(before);
    if (l->stop) {
        *why = l->stop;
        return MON_TADADM_STOP;
    }
    if (r != MON_LOGIN_IN) {
        *why = "the log-in on a TAD did not go through (the user could not be set)";
        return MON_TADADM_STOP;
    }
    mon_tad_logged_in(tad);
    return to_partner(s, tad, MON_TADADM_TYPE_LOGGED_IN, why);
}

int mon_tadadm_service_prompt(MonTadadmService *s, MonTad *tad, const char *prompt, const char **why) {
    MonTadLink *l = mon_tad_link_find(s->links, MON_TAD_LINKS, tad);
    if (!l || !l->session) {
        *why = "a prompt on a TAD with no session";
        return MON_TADADM_STOP;
    }
    l->term.sync(l, 0x000Au);
    for (; *prompt != '\0'; prompt++) l->console.write_char(l, (unsigned char)*prompt);
    return mon_tad_link_want_input(l, why) ? MON_TADADM_OK : MON_TADADM_STOP;
}

int mon_tadadm_service_logged_out(MonTadadmService *s, MonTad *tad, const char **why) {
    mon_tad_logged_out(tad);
    return to_partner(s, tad, MON_TADADM_TYPE_ESCAPE, why);
}

int mon_tadadm_service_list(const MonTadadmService *s, uint16_t lu, char *line, size_t max, const char **why) {
    if (!s->adm.running) {
        snprintf(line, max, "%s", mon_tadadm_not_started[0]);
        return MON_TADADM_OK;
    }
    const MonTad *tad = mon_tad_find(lu);
    if (!tad) {
        *why = "@TADADM: no such TAD";
        return MON_TADADM_STOP;
    }
    return mon_tadadm_list_line(tad, line, max, why);
}
