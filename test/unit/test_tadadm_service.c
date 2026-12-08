/*
 * test_tadadm_service.c - TADADM as a service on ndmonlib's XMSG kernel (src/tadadm/mon_tadadm_service.h;
 * BUGS.md M80), against nd-lang docs/measurements/tad-login-lane2-2026-12-07.md.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * Part 1: one system, 100 named LANE2, as on lane 2: TADADM's start-up through XROUT, then
 * CONNECT-TO's messages of section 6 from a task of the same system - every byte TADADM sends compared
 * with the trace. Eight ports are opened first by another task so the port numbers come out as on lane 2
 * (TADADM 11B, CONNECT-TO 12B = 10, the TAD 13B, TADADM's second port 14B): then the @TADADM line can be
 * compared as printed. The random part of a magic number cannot be: it comes from ATIM2.
 * Part 2: two systems over mon_xmsg_net and an in-memory byte pipe: CONNECT-TO on system 100, TADADM on
 * system 901.
 */
#include "mon_command.h"
#include "mon_config.h"
#include "mon_session.h"
#include "mon_tad.h"
#include "mon_tadadm.h"
#include "mon_tadadm_service.h"
#include "mon_xmsg.h"
#include "mon_xmsg_net.h"
#include "test_utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CONN = 21, FILLER = 22, LU = 01360 };

static uint16_t test_atim2(void) {
    return 4711u;
}

/* CONNECT-TO's messages (section 6). */
static const uint8_t k_letter_lane2[] = {0x00, 0x41, 0x00, 0x11, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A',
                                         'D',  'M',  0x00, 0xFE, 0x05, 'L', 'A', 'N', 'E', '2'};
static const uint8_t k_count0[] = {0x00, 0x41, 0x00, 0x08, 0x01, 0x02, 0x00, 0x00, 0x02, 0x02, 0x00, 0x0A};
static const uint8_t k_request[] = {0x00, 0x00, 0x00, 0x09, 0x06, 0x00, 0x1B, 0x00, 0x1C, 0x01, 0x00, 0xFF, 0x00};
static const uint8_t k_answer769[] = {0x00, 0x00, 0x00, 0x18, 0x00, 0x07, 0x05, 0x00, 0x00, 0x64,
                                      0x05, 0xE2, 0x1F, 0x03, 0x4C, 0x00, 0x00, 0x00, 0x0B, 0x02,
                                      0x03, 0x01, 0x15, 0x02, 0x01, 0x08, 0xFF, 0x00};
static const uint8_t k_first[] = {0x00, 0x00, 0x00, 0x02, 0x18, 0x00};
static const uint8_t k_disconn[] = {0x00, 0x00, 0x00, 0x02, 0x09, 0x00};
static const uint8_t k_fc[] = {0x00, 0x00, 0x00, 0x02, 0xFC, 0x00};
static const uint8_t k_fd[] = {0x00, 0x00, 0x00, 0x02, 0xFD, 0x00};

/* A message from the task's port to magic (options), or to XROUT (to_xrout). */
static int put(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *b, uint32_t n, uint32_t magic,
               uint32_t options, int to_xrout) {
    uint16_t msg = 0;
    uint32_t written = 0;
    if (mon_xmsg_get(k, task, 128u, &msg) != 1) return -100;
    if (mon_xmsg_write(k, task, 0u, b, n, 0, &written) != 1 || written != n) return -101;
    return to_xrout ? mon_xmsg_send_xrout(k, task, options, port) : mon_xmsg_send(k, task, options, magic, port);
}

/* The next message on the port: its bytes, type and sender; then released. */
static int take(MonXmsg *k, MonXmsgTask task, uint16_t port, uint8_t *b, uint32_t *n, uint32_t *sender) {
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    const int type = mon_xmsg_receive(k, task, 0u, port, &r);
    if (type <= 0) return type;
    if (mon_xmsg_read(k, task, b, 128u, 0, n) != 1) return -102;
    (void)mon_xmsg_release(k, task);
    if (sender) *sender = r.sender_magic;
    return type;
}

/* XROUT, then TADADM, until neither has anything left. */
static int settle(MonXmsg *k, MonTadadmService *s, const char **why) {
    for (int i = 0; i < 8; i++) {
        if (mon_xrout_serve(k, why) != 1) {
            printf("  XROUT: %s\n", *why);
            return -1;
        }
        if (mon_tadadm_service_run(s, why) != MON_TADADM_OK) {
            printf("  TADADM: %s\n", *why);
            return -2;
        }
    }
    return 0;
}

static const uint8_t k_esca[] = {0x00, 0x00, 0x00, 0x02, 0x08, 0x00};
static const uint8_t k_reco[] = {0x00, 0x00, 0x00, 0x02, 0x17, 0x00};
static const uint8_t k_cers[] = {0x00, 0x00, 0x00, 0x02, 0x21, 0x00};

/* The host's part: one session at ENTER (ctx), the log-in record, the last event. */
static MonLogIn *host_login;
static int host_event;

static int host_fn(void *ctx, MonTadLink *l, int event, MonSession **session, MonLogIn **login) {
    (void)l;
    host_event = event;
    if (event == MON_TAD_EV_ENTER) {
        *session = ctx;
        *login = host_login;
    }
    return 1;
}

/* The next message on CONNECT-TO's port that is not from the TAD's port (the driver's letters are
 * passed over). */
static int next_tadadm(MonXmsg *k, uint16_t cport, uint32_t tad_magic, uint8_t *b, uint32_t *n, uint32_t *from) {
    for (int i = 0; i < 32; i++) {
        if (take(k, CONN, cport, b, n, from) <= 0) return 0;
        if (*from != tad_magic) return 1;
    }
    return 0;
}

/* The 28-byte answer equals the trace but for the random part of the TAD's port magic (byte 11), whose
 * port number must still be 13B. */
static int answer_like_trace(const uint8_t *got, uint32_t n, const uint8_t *want) {
    if (n != 28u) return 0;
    for (uint32_t i = 0; i < 28u; i++) {
        if (i == 11u) continue;
        if (i == 10u) {
            if ((((uint32_t)got[10] << 8 | got[11]) >> 7) != 013u) return 0;
            continue;
        }
        if (got[i] != want[i]) return 0;
    }
    return 1;
}

static void part_one_system(void) {
    char why_buf[128];
    const char *why = "";
    check(mon_system_set_terminals(NULL, 0u, why_buf, sizeof why_buf) == 0, "the lane-2 terminal list");
    mon_xmsg_system_set_number(0144u);
    mon_xmsg_system_set_name("LANE2");
    MonXmsg *k = mon_xmsg_start(0144u, test_atim2);
    check(k != NULL, "XMSG started, system 100");
    for (int i = 0; i < 8; i++) {
        uint16_t p = 0;
        (void)mon_xmsg_open(k, FILLER, &p);
    }

    static MonTadadmService s;
    memset(&s, 0, sizeof s);
    char line[128];
    check(mon_tadadm_service_list(&s, 01401u, line, sizeof line, &why) == MON_TADADM_OK &&
              strcmp(line, mon_tadadm_not_started[0]) == 0,
          "@TADADM before START-TADADM: NOT POSSIBLE");
    check(mon_tadadm_service_start(&s, k, &why) == MON_TADADM_OK, "START-TADADM: the start-up runs");
    check(s.port == 011u, "TADADM's port is 11B, as on lane 2");
    check(s.phase == MON_TADADM_SVC_WAIT_GNI, "the XSGNI letter is with XROUT");
    check(settle(k, &s, &why) == 0, "XROUT and TADADM settle");
    if (s.phase != MON_TADADM_SVC_SERVING) printf("  stop: %s\n", why);
    check(s.phase == MON_TADADM_SVC_SERVING, "*TADADM is named");

    uint16_t cport = 0;
    check(mon_xmsg_open(k, CONN, &cport) == 1 && cport == 10u, "CONNECT-TO's port 12B (10)");
    uint32_t cmagic = 0;
    check(mon_xmsg_p2m(k, CONN, cport, &cmagic) == 1, "CONNECT-TO's magic");

    mon_system_set_unavailable(true);
    uint8_t b[128];
    uint32_t n = 0, from = 0;
    MonTad *t768 = mon_tad_find(01400u);
    MonTad *t769 = mon_tad_find(01401u);

    /* Connection 1: the letter, XFSND 003014B (XFROU + XFSEC), routed by its -2 LANE2 = this system. */
    check(put(k, CONN, cport, k_letter_lane2, sizeof k_letter_lane2, 0u, MON_XF_OPT_SEC, 1) == 1, "XSLET sent");
    check(settle(k, &s, &why) == 0, "XROUT routes it to *TADADM, TADADM answers");
    check(take(k, CONN, cport, b, &n, &from) > 0 && n == sizeof k_count0 && memcmp(b, k_count0, n) == 0,
          "the free/busy answer, the 12 measured bytes (busy 0, free 10)");
    check(from == s.magic, "from TADADM's port");
    check(put(k, CONN, cport, k_request, sizeof k_request, from, MON_XF_OPT_SEC, 0) == 1,
          "the connect request, XFSND 001014B");
    check(settle(k, &s, &why) == 0, "TADADM binds a TAD");
    check(t768->portno == 013u && (t768->flagb & MON_TAD_FLAGB_BOUND), "768 bound to port 13B (column B)");
    check(take(k, CONN, cport, b, &n, &from) > 0 && n == 28u && b[21] == 0x00 && b[20] == 0x03,
          "the 28-byte answer names 768");
    uint32_t tad_magic = ((uint32_t)b[8] << 24) | ((uint32_t)b[9] << 16) | ((uint32_t)b[10] << 8) | b[11];
    check(take(k, CONN, cport, b, &n, &from) > 0 && n == 6u && memcmp(b, k_first, 6u) == 0 && from == tad_magic,
          "the driver's first letter 18h, from the TAD's port");
    /* The host's part (mon_tadadm_service.h MonTadHostFn): the session and log-in records at ENTER. */
    static MonSession sess;
    static MonLogIn login;
    mon_session_init(&sess);
    s.host_fn = host_fn;
    s.host = &sess;
    host_login = &login;
    /* ESCAPE with UNAFL set, as in the measured sequence: the datafield step the driver makes on 7ESCA
     * (column C). What the driver then sends the partner was not measured: that stops (below). */
    check(mon_tad_escape(t768, &why) == MON_TAD_UNAVAILABLE, "ESCAPE with UNAFL set: SYSTEM UNAVAILABLE");
    check(put(k, CONN, cport, k_disconn, sizeof k_disconn, tad_magic, 0u, 0) == 1, "DISCONN sent");
    check(settle(k, &s, &why) == 0, "the driver takes DISCONN");
    check(t768->portno == 0u && t768->flagb == 0100040u && t768->dbprog == 023365u, "768 column C");

    /* Connection 2, after SET-AVAILABLE: 769. */
    mon_system_set_unavailable(false);
    check(put(k, CONN, cport, k_letter_lane2, sizeof k_letter_lane2, 0u, MON_XF_OPT_SEC, 1) == 1, "XSLET again");
    check(settle(k, &s, &why) == 0, "routed again");
    check(take(k, CONN, cport, b, &n, &from) > 0 && n == sizeof k_count0 && memcmp(b, k_count0, n) == 0,
          "free/busy again: busy 0, free 10");
    check(put(k, CONN, cport, k_request, sizeof k_request, from, MON_XF_OPT_SEC, 0) == 1, "connect request");
    check(settle(k, &s, &why) == 0, "TADADM binds 769");
    check(t769->portno == 013u, "769 on port 13B again, as both lane-2 connections");
    check(take(k, CONN, cport, b, &n, &from) > 0 && answer_like_trace(b, n, k_answer769),
          "the 28-byte answer, as in the trace (the random part aside)");
    tad_magic = ((uint32_t)b[8] << 24) | ((uint32_t)b[9] << 16) | ((uint32_t)b[10] << 8) | b[11];
    check(take(k, CONN, cport, b, &n, &from) > 0 && memcmp(b, k_first, 6u) == 0, "the driver's first letter");

    /* ESCAPE from the partner (7ESCA, two 7RECO; mon_tad_driver.h): ENTER and a session on 769, FDh to
     * CONNECT-TO. The driver's own letters are tested in tad_driver; here they are passed over. */
    check(put(k, CONN, cport, k_esca, sizeof k_esca, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0, "7ESCA");
    check(put(k, CONN, cport, k_reco, sizeof k_reco, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0, "7RECO");
    check(put(k, CONN, cport, k_reco, sizeof k_reco, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0,
          "7RECO: ENTER");
    if (sess.terminal_no != 01401u) printf("  terminal %u: %s\n", (unsigned)sess.terminal_no, why);
    check(sess.terminal_no == 01401u, "the log-in session is terminal 769");
    check(t769->dflag == 040u && t769->bstate == 011u && t769->dbprog == 023413u, "769 column D (BAK03)");
    check(next_tadadm(k, cport, tad_magic, b, &n, &from) && n == 6u && memcmp(b, k_fd, 6u) == 0, "FDh after ESCAPE");
    static const uint8_t k_name[] = {0x00, 0x00, 0x00, 0x09, 0x01, 0x07, 0x53, 0x59, 0x53, 0xD4, 0xC5, 0x4D, 0x8D};
    static const uint8_t k_cr[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x8D};
    check(put(k, CONN, cport, k_name, sizeof k_name, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0, "SYSTEM CR");
    check(put(k, CONN, cport, k_cers, sizeof k_cers, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0, "7CERS");
    check(put(k, CONN, cport, k_cr, sizeof k_cr, tad_magic, 0u, 0) == 1 && settle(k, &s, &why) == 0 &&
              host_event == MON_TAD_EV_CHECK,
          "CR: the host checks");
    check(mon_tadadm_service_login_done(&s, t769, true, &why) == MON_TADADM_OK, "logged in");
    check(s.port2 == 014u, "TADADM's second port 14B");
    check(next_tadadm(k, cport, tad_magic, b, &n, &from) && n == 6u && memcmp(b, k_fc, 6u) == 0 && from == s.magic2,
          "FCh after the log-in, from the second port");
    uint8_t rec[67] = {0x00, 0x00, 0x00, 0x3F, 0x28, 0x00, 0x0A, 0x21, 'L', 'A', 'N', 'E', '2', '\''};
    size_t i = 8u + 0x21u;
    rec[i++] = 0x00;
    rec[i++] = 0x0B;
    rec[i++] = 0x02;
    rec[i++] = 0x00;
    rec[i++] = 0x01;
    rec[i++] = 0x10;
    rec[i++] = 0x11;
    memcpy(&rec[i], "SYSTEM'", 7);
    i += 0x11u;
    rec[i++] = 0xFF;
    rec[i++] = 0x00;
    check(i == sizeof rec, "the record is 67 bytes");
    check(put(k, CONN, cport, rec, sizeof rec, from, 0u, 0) == 1, "the 28h record to the second port");
    check(settle(k, &s, &why) == 0, "TADADM reads it");
    check(mon_tadadm_service_list(&s, 01401u, line, sizeof line, &why) == MON_TADADM_OK &&
              strcmp(line, "769/  0  BAK03 Enab      11 -     10      1 SYSTEM           <local>") == 0,
          "@TADADM: the measured line");
    /* TADADM's FD poll to a TAD whose partner is on THIS system (nd-lang
     * docs/measurements/tadadm-fd-local-lane2-2026-12-08.md): lane 2 sent it too, every 57.000 s, from
     * TADADM's port (X 11B), XFSND 121014B returning in the same millisecond (nothing to wait for on this
     * system), CONNECT-TO receiving it as high priority (XFRCV T 3). */
    {
        const uint32_t t0 = 5000u;
        check(mon_tadadm_service_tick(&s, t0, &why) == MON_TADADM_OK, "local: the first tick starts the HOLD loop");
        int fds = 0, other = 0;
        uint32_t at[3] = {0u, 0u, 0u};
        for (uint32_t ms = t0; ms <= t0 + 120000u; ms += 100u) {
            check(mon_tadadm_service_tick(&s, ms, &why) == MON_TADADM_OK, "local: tick");
            int type;
            while ((type = take(k, CONN, cport, b, &n, &from)) > 0) {
                if (type == MON_XM_THI && n == 6u && memcmp(b, k_fd, 6u) == 0 && from == s.magic) {
                    if (fds < 3) at[fds] = ms;
                    fds++;
                } else if (from == s.magic || from == s.magic2) {
                    other++;
                }
            }
        }
        check(other == 0, "local: nothing from TADADM's ports but the FD poll");
        check(fds == 2 && at[0] == t0 + 57000u && at[1] == t0 + 114000u,
              "local: FD at 57 s and 114 s (19 HOLDs of 3 s, no wait for an acknowledgement)");
        if (fds != 2) printf("  local FDs: %d (%u %u)\n", fds, (unsigned)at[0], (unsigned)at[1]);
    }
    /* The host wakes the service at the time the next HOLD ends (mon_tadadm_service_wake), not on a
     * fixed poll: every tick lands on a whole 3 s from the last FD (114000 + 5000 above), and the FDs come
     * exactly 57.000 s apart, as lane 2 (tadadm-fd-local-lane2-2026-12-08.md). */
    {
        uint32_t now = 125000u, due = 0u;
        int fds = 0, ticks = 0, off_grid = 0;
        uint32_t at[3] = {0u, 0u, 0u};
        while (fds < 3 && ticks < 200) {
            check(mon_tadadm_service_wake(&s, now, &due) == MON_TADADM_WAKE_AT, "local: the next wake is a time");
            if ((int32_t)(due - now) > 0) now = due;
            if ((now - 119000u) % 3000u != 0u) off_grid++;
            check(mon_tadadm_service_tick(&s, now, &why) == MON_TADADM_OK, "local: tick at the wake time");
            ticks++;
            int type;
            while ((type = take(k, CONN, cport, b, &n, &from)) > 0) {
                if (type == MON_XM_THI && n == 6u && memcmp(b, k_fd, 6u) == 0 && from == s.magic && fds < 3)
                    at[fds++] = now;
            }
        }
        check(off_grid == 0, "local: every wake on a whole 3 s HOLD end");
        check(fds == 3 && at[0] == 176000u && at[1] == 233000u && at[2] == 290000u,
              "local: woken at the HOLD ends, the FDs exactly 57.000 s apart");
        check(ticks == 55, "local: one wake per HOLD end (17 to the first FD, then 19 per round)");
        if (fds != 3 || ticks != 55)
            printf("  wake FDs: %d (%u %u %u) ticks %d\n", fds, (unsigned)at[0], (unsigned)at[1], (unsigned)at[2], ticks);
    }
    char cwhy[120];
    MonSession *before = mon_session_serve(&sess);
    check(mon_command_logout("", cwhy, sizeof cwhy) == MON_COMMAND_DONE, "LOGOUT on the TAD's session");
    (void)mon_session_serve(before);
    check(mon_tadadm_service_logged_out(&s, t769, &why) == MON_TADADM_OK, "LOGOUT");
    check(next_tadadm(k, cport, tad_magic, b, &n, &from) && memcmp(b, k_fd, 6u) == 0, "FDh after the log-out");
    check(put(k, CONN, cport, k_disconn, sizeof k_disconn, tad_magic, 0u, 0) == 1, "DISCONN");
    check(settle(k, &s, &why) == 0, "the driver takes it");
    check(t769->portno == 0u && t769->flagb == 0100040u, "769 column G");
    while (take(k, CONN, cport, b, &n, &from) > 0) {
    }

    /* ESCAPE with UNAFL set: the TAD gets its background program (column C), and what the driver sends
     * the partner then was not measured on the wire: stops by name. */
    mon_system_set_unavailable(true);
    check(put(k, CONN, cport, k_letter_lane2, sizeof k_letter_lane2, 0u, MON_XF_OPT_SEC, 1) == 1, "XSLET");
    check(settle(k, &s, &why) == 0, "routed");
    check(take(k, CONN, cport, b, &n, &from) > 0, "free/busy");
    check(put(k, CONN, cport, k_request, sizeof k_request, from, MON_XF_OPT_SEC, 0) == 1, "request");
    check(settle(k, &s, &why) == 0, "bound");
    check(take(k, CONN, cport, b, &n, &from) > 0, "answer");
    tad_magic = ((uint32_t)b[8] << 24) | ((uint32_t)b[9] << 16) | ((uint32_t)b[10] << 8) | b[11];
    const uint16_t lu = (uint16_t)((b[20] << 8) | b[21]);
    check(take(k, CONN, cport, b, &n, &from) > 0, "first letter");
    check(put(k, CONN, cport, k_esca, sizeof k_esca, tad_magic, 0u, 0) == 1, "7ESCA with UNAFL set");
    check(settle(k, &s, &why) == -2 && strstr(why, "UNAFL") != NULL && strstr(why, "M80") != NULL,
          "7ESCA with UNAFL set stops by name");
    const MonTad *tu = mon_tad_find(lu);
    check(tu != NULL && tu->dbprog != 0u && tu->dflag == 0u, "the background program was given, nothing else");
    mon_system_set_unavailable(false);

    mon_tadadm_service_stop(&s);
    check(mon_tadadm_service_list(&s, 01401u, line, sizeof line, &why) == MON_TADADM_OK &&
              strcmp(line, mon_tadadm_not_started[0]) == 0,
          "@TADADM after STOP-TADADM: NOT POSSIBLE");
    mon_session_end(&sess);
    mon_xmsg_stop(k);
}

/* ---- part 2: two systems ---- */
typedef struct Pipe {
    uint8_t buf[1u << 16];
    size_t len;
} Pipe;

static Pipe ab, ba;

static int pipe_write(void *ctx, const uint8_t *bytes, size_t len) {
    Pipe *p = ctx;
    if (p->len + len > sizeof p->buf) return 0;
    memcpy(p->buf + p->len, bytes, len);
    p->len += len;
    return (int)len;
}

static uint8_t tmp[1u << 16];

static void pump(MonXmsgNet *na, MonXmsgNet *nb, uint32_t t, int *bad) {
    const char *why = "";
    for (int round = 0; round < 50 && (ab.len || ba.len); round++) {
        if (ab.len) {
            const size_t n = ab.len;
            memcpy(tmp, ab.buf, n);
            ab.len = 0;
            if (mon_xmsg_net_input(nb, LU, tmp, n, t, &why) != 1) *bad = 1;
        }
        if (ba.len) {
            const size_t n = ba.len;
            memcpy(tmp, ba.buf, n);
            ba.len = 0;
            if (mon_xmsg_net_input(na, LU, tmp, n, t, &why) != 1) *bad = 1;
        }
    }
    if (*bad) printf("  net stop: %s\n", why);
}

static void pass(MonXmsgNet *na, MonXmsgNet *nb, uint32_t *t, uint32_t ms, int *bad) {
    const char *why = "";
    const uint32_t end = *t + ms;
    while (*t < end) {
        *t += 50u;
        if (mon_xmsg_net_tick(na, *t, &why) != 1 || mon_xmsg_net_tick(nb, *t, &why) != 1) *bad = 1;
        pump(na, nb, *t, bad);
    }
}

/* The magic number of CONNECT-TO's port on system 100. */
static uint32_t from_request_port(MonXmsg *ka, uint16_t cport) {
    uint32_t m = 0;
    (void)mon_xmsg_p2m(ka, CONN, cport, &m);
    return m;
}

/* System 100's XROUT. MonSystem is the one record of system 901 in this process, and XROUT reads the
 * local system name from it: while 100's XROUT serves, the name is taken away, so 100 has no name
 * (as the lane-2 pack before DEFINE-LOCAL-SYSTEM). */
static int serve_a(MonXmsg *ka, const char **why) {
    mon_xmsg_system_set_name("");
    const int st = mon_xrout_serve(ka, why);
    mon_xmsg_system_set_name("D901");
    return st;
}

static void part_two_systems(void) {
    char why_buf[128];
    const char *why = "";
    int bad = 0;
    uint32_t t = 0;
    /* MonSystem is the record of system 901, where TADADM runs; 100 only runs CONNECT-TO. */
    check(mon_system_set_terminals(NULL, 0u, why_buf, sizeof why_buf) == 0, "901's terminal list");
    mon_xmsg_system_set_number(901u);
    mon_xmsg_system_set_name("D901");
    mon_system_set_unavailable(false);
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(901u, test_atim2);
    MonXmsgNet *na = mon_xmsg_net_create(ka);
    MonXmsgNet *nb = mon_xmsg_net_create(kb);
    const MonXmsgLinkIo ioa = {&ab, pipe_write};
    const MonXmsgLinkIo iob = {&ba, pipe_write};
    check(mon_xmsg_net_link_add(na, LU, &ioa) == 1 && mon_xmsg_net_link_add(nb, LU, &iob) == 1, "links");

    uint16_t cport = 0;
    check(mon_xmsg_open(ka, CONN, &cport) == 1, "CONNECT-TO's port on 100");
    uint8_t b[128];
    uint32_t n = 0, from = 0;
    /* DEF-REMOTE,,D901 901 and START-LINK on 100, the letters of nd-lang probe MONYQ. */
    static const uint8_t drn[] = {0x01, 0x49, 0x00, 0x0A, 0xFF, 0x04, 'D', '9', '0', '1', 0x02, 0x02, 0x03, 0x85};
    check(put(ka, CONN, cport, drn, sizeof drn, 0u, MON_XF_OPT_SEC, 1) == 1 && serve_a(ka, &why) == 1,
          "XSDRN D901");
    check(take(ka, CONN, cport, b, &n, NULL) == MON_XM_ROU, "XSDRN answered");
    static const uint8_t lki[] = {0x01, 0x4C, 0x00, 0x0A, 0x01, 0x02, 0x02, 0xF0, 0x04, 0x04, 0x00, 0x00, 0xFF, 0xFF};
    check(put(ka, CONN, cport, lki, sizeof lki, 0u, MON_XF_OPT_SEC, 1) == 1 && serve_a(ka, &why) == 1,
          "XSLKI");
    check(take(ka, CONN, cport, b, &n, NULL) == MON_XM_ROU, "XSLKI answered");
    pump(na, nb, t, &bad);
    pass(na, nb, &t, 1000u, &bad);
    check(mon_xmsg_net_link_ready(na, LU) == 1 && mon_xmsg_net_link_ready(nb, LU) == 1, "the link is up");

    static MonTadadmService s;
    memset(&s, 0, sizeof s);
    s.host_fn = host_fn; /* only the disconnect reaches the host here */
    check(mon_tadadm_service_start(&s, kb, &why) == MON_TADADM_OK && settle(kb, &s, &why) == 0 &&
              s.phase == MON_TADADM_SVC_SERVING,
          "TADADM started on 901");

    /* The letter with -2 D901 sent XFROU alone: the form nd-lang probe MONYQ measured going to another
     * system. CONNECT-TO's own form, XFROU + XFSEC, goes the same way (below; nd-lang
     * docs/measurements/connect-to-remote-lane2-2026-12-08.md section 5). */
    static const uint8_t letter901[] = {0x00, 0x41, 0x00, 0x10, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A',
                                        'D',  'M',  0x00, 0xFE, 0x04, 'D', '9', '0', '1'};
    MonTad *t768 = mon_tad_find(01400u);
    MonTad *t769 = mon_tad_find(01401u);
    for (int conn = 0; conn < 2; conn++) {
        MonTad *want = conn ? t769 : t768;
        check(put(ka, CONN, cport, letter901, sizeof letter901, 0u, 0u, 1) == 1 && serve_a(ka, &why) == 1,
              "XSLET to *TADADM on D901 goes on the link");
        pump(na, nb, t, &bad);
        pass(na, nb, &t, 1000u, &bad);
        check(settle(kb, &s, &why) == 0, "901's XROUT gives it to *TADADM; TADADM answers");
        pump(na, nb, t, &bad);
        pass(na, nb, &t, 1000u, &bad);
        check(take(ka, CONN, cport, b, &n, &from) == MON_XM_TNO && n == sizeof k_count0 &&
                  memcmp(b, k_count0, n) == 0 && from == s.magic,
              "100 gets the free/busy answer from 901's TADADM: busy 0, free 10");
        check(put(ka, CONN, cport, k_request, sizeof k_request, from, MON_XF_OPT_SEC, 0) == 1,
              "the connect request to 901");
        pump(na, nb, t, &bad);
        pass(na, nb, &t, 1000u, &bad);
        /* TADADM binds the TAD, then writes its 28-byte answer over the request (XFWRI, no XFGET, as on
         * lane 2). The request came in a buffer of the size its XMCSM named (put: 128 bytes), so the
         * answer fits, as it did on lane 2 (frame 7, over a 13-byte request with XMCSM 0400h). */
        check(settle(kb, &s, &why) == 0, "TADADM answers a request from another system");
        pump(na, nb, t, &bad);
        pass(na, nb, &t, 1000u, &bad);
        check(want->portno != 0u && want->partner_system == 100u && want->partner_magic == from_request_port(ka, cport),
              conn ? "901 binds 769 to CONNECT-TO on 100" : "901 binds 768 to CONNECT-TO on 100");
        uint32_t tad_magic = 0;
        check(mon_xmsg_p2m(kb, MON_TAD_DRIVER_TASK, want->portno, &tad_magic) == 1, "the TAD's port magic on 901");
        check(take(ka, CONN, cport, b, &n, &from) == MON_XM_TNO && n == 28u && from == s.magic &&
                  (((uint32_t)b[8] << 24) | ((uint32_t)b[9] << 16) | ((uint32_t)b[10] << 8) | b[11]) == tad_magic,
              "100 gets the 28-byte answer naming the TAD's port");
        static const uint8_t k_dumm[] = {0x00, 0x00, 0x00, 0x02, 0x18, 0x00};
        check(take(ka, CONN, cport, b, &n, &from) == MON_XM_TNO && n == sizeof k_dumm && memcmp(b, k_dumm, n) == 0 &&
                  from == tad_magic,
              "100 gets the TAD's first letter (18h) from the TAD's port");
        if (conn) {
            char line[128];
            check(mon_tadadm_service_list(&s, 01401u, line, sizeof line, &why) == MON_TADADM_STOP &&
                      strstr(why, "M80") != NULL,
                  "@TADADM on 901: 769's line (no user yet, a partner on another system) stops by name");
        }
        if (!conn) {
            /* TADADM's FD poll (nd-lang docs/measurements/tadadm-fd-step-lane2-2026-12-08.md): HOLDs of
             * 3 s; with a partner on another system the FD walk comes every 19 HOLDs (57 s), from
             * TADADM's own port, a 6-byte buffer. The first tick starts the first HOLD. */
            /* The service runs on the link's clock t, as the host gives both the same milliseconds. */
            const uint32_t t0 = t;
            check(mon_tadadm_service_tick(&s, t0, &why) == MON_TADADM_OK, "the first tick starts the HOLD loop");
            int fds = 0;
            uint32_t first = 0, second = 0, hold_after_ack = 0;
            int wake_bad = 0, wake_ack = 0;
            while (t <= t0 + 120000u) {
                const uint32_t ms = t;
                check(mon_tadadm_service_tick(&s, ms, &why) == MON_TADADM_OK, "tick");
                if (fds == 1 && hold_after_ack == 0u && s.fd_wait_system == 0u) hold_after_ack = s.hold_end_ms;
                {
                    uint32_t due = 0u;
                    const int w = mon_tadadm_service_wake(&s, ms, &due);
                    if (s.fd_wait_system != 0u) {
                        if (w != MON_TADADM_WAKE_ON_ACK) wake_bad++;
                        else wake_ack++;
                    } else if (w != MON_TADADM_WAKE_AT || due != s.hold_end_ms) {
                        wake_bad++;
                    }
                }
                pass(na, nb, &t, 100u, &bad);
                int type;
                while ((type = take(ka, CONN, cport, b, &n, &from)) > 0) {
                    /* XFSEC + XFHIP: received as high priority (T 3, as role 54h on lane 2). */
                    static const uint8_t k_fd[] = {0x00, 0x00, 0x00, 0x02, 0xFD, 0x00};
                    check(type == MON_XM_THI && n == sizeof k_fd && memcmp(b, k_fd, n) == 0 && from == s.magic,
                          "FD from TADADM's port to CONNECT-TO on 100");
                    if (fds == 0) first = ms; else if (fds == 1) second = ms;
                    fds++;
                }
            }
            /* 20th tick of the 3 s loop is the rebuild: 19 HOLDs from start, then the walk. The FD's XFSND
             * (XFWTF) returns when 100's acknowledgement arrives (lane 2: tadadm-fd-xfwtf-lane2-2026-12-08.md),
             * here at t0 + 57050 (the first 50 ms step of the link after the FD), and the next HOLD starts then:
             * it ends at t0 + 60050, and the second FD is due at t0 + 114050, sent by the tick at t0 + 114100. */
            check(fds == 2 && first == t0 + 57000u, "the first FD at 57 s: 19 HOLDs of 3 s, the rebuild call walks at once");
            check(hold_after_ack == t0 + 60050u, "the HOLD after the FD starts when the acknowledgement came");
            check(second == t0 + 114100u, "the second FD 19 HOLDs after the acknowledgement, not 19 x 3 s after the first");
            check(wake_bad == 0 && wake_ack > 0,
                  "the wake: the acknowledgement while the FD waits for it, else the HOLD's end");
        }
        check(put(ka, CONN, cport, k_disconn, sizeof k_disconn, tad_magic, 0u, 0) == 1, "DISCONN from 100");
        pump(na, nb, t, &bad);
        pass(na, nb, &t, 1000u, &bad);
        check(settle(kb, &s, &why) == 0 && want->portno == 0u && want->flagb == 0100040u,
              "DISCONN over the link frees the TAD (column G)");
    }
    check(bad == 0, "the link stayed clean");

    /* CONNECT-TO's own letter form, XFSND 003014B (XFROU + XFSEC), to another system: forwarded as
     * the non-secure one, and TADADM answers it (connect-to-remote-lane2-2026-12-08.md frames 1, 3). */
    check(put(ka, CONN, cport, letter901, sizeof letter901, 0u, MON_XF_OPT_SEC, 1) == 1 && serve_a(ka, &why) == 1,
          "a secure XSLET to another system goes on the link");
    pump(na, nb, t, &bad);
    pass(na, nb, &t, 1000u, &bad);
    check(settle(kb, &s, &why) == 0, "901's TADADM answers the secure letter");
    pump(na, nb, t, &bad);
    pass(na, nb, &t, 1000u, &bad);
    check(take(ka, CONN, cport, b, &n, &from) == MON_XM_TNO && n == sizeof k_count0 && memcmp(b, k_count0, n) == 0 &&
              from == s.magic,
          "100 gets the free/busy answer to the secure letter");
    check(bad == 0, "the link stayed clean after the secure letter");

    mon_tadadm_service_stop(&s);
    mon_xmsg_net_destroy(na);
    mon_xmsg_net_destroy(nb);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

int main(void) {
    /* A SINTRAN root with the user SYSTEM, for the log-in on the TAD. */
    char root[64];
    (void)snprintf(root, sizeof root, "/tmp/ndmon_tadsvc_XXXXXX");
    if (mkdtemp(root) == NULL) return 2;
    char path[128];
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "w");
    if (!f) return 2;
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\"}]}", f);
    (void)fclose(f);
    mon_config_set_sintran_root(root);
    part_one_system();
    part_two_systems();
    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    if (system(cmd) != 0) printf("  could not remove %s\n", root);
    return test_finish("tadadm_service");
}
