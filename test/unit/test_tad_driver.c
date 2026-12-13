/*
 * test_tad_driver.c - the TAD driver's messages to and from the partner (src/tadadm/mon_tad_driver.h;
 * BUGS.md M80), replayed from nd-lang docs/measurements/tad-driver-wire-2026-12-07.md on one system.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The partner is a task of system 100 (LANE2) that sends libxmsg's letters of the measurement, byte for
 * byte; every letter the driver sends is compared with the measured one. Where the measurement shows a
 * text the host prints (the date, the WHO-IS-ON lines), the host's own text is in its place and the
 * rest of the letter is compared. The host's part (session records, the password check, the
 * command line) is played by this test, as sintranx is to do it.
 */
#include "mon_clock.h"
#include "mon_command.h"
#include "mon_config.h"
#include "mon_session.h"
#include "mon_tad.h"
#include "mon_tad_driver.h"
#include "mon_tadadm.h"
#include "mon_tadadm_service.h"
#include "mon_xmsg.h"
#include "test_utils.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CONN = 21 };

/* 1990-12-07 12:00:00 UTC: a DECEMBER date line, 32 bytes without its CR LF, as in the measurement. */
#define DECEMBER_EPOCH ((time_t)660571200)
#define DATE " 12.00.00      7 DECEMBER   1990"

static uint16_t test_atim2(void) {
    return 4711u;
}

static MonXmsg *s_k;
static MonTadadmService s_svc;
static uint16_t s_cport;
static uint32_t s_tad_magic;
static MonSession s_sess;
static MonLogIn s_login;
static int s_event;

static int host(void *ctx, MonTadLink *l, int event, MonSession **session, MonLogIn **login) {
    (void)ctx;
    (void)l;
    s_event = event;
    if (event == MON_TAD_EV_ENTER) {
        mon_session_init(&s_sess);
        *session = &s_sess;
        *login = &s_login;
    }
    if (event == MON_TAD_EV_DISCONNECTED) mon_session_end(&s_sess);
    return 1;
}

/* A letter from the partner to the TAD's port. */
static int put(const uint8_t *b, uint32_t n) {
    uint16_t msg = 0;
    uint32_t written = 0;
    if (mon_xmsg_get(s_k, CONN, 300u, &msg) != 1) return -100;
    if (mon_xmsg_write(s_k, CONN, 0u, b, n, 0, &written) != 1 || written != n) return -101;
    return mon_xmsg_send(s_k, CONN, 0u, s_tad_magic, s_cport);
}

static int take(uint8_t *b, uint32_t *n, uint32_t *sender) {
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    const int type = mon_xmsg_receive(s_k, CONN, 0u, s_cport, &r);
    if (type <= 0) return type;
    if (mon_xmsg_read(s_k, CONN, b, 300u, 0, n) != 1) return -102;
    (void)mon_xmsg_release(s_k, CONN);
    if (sender) *sender = r.sender_magic;
    return type;
}

static int settle(const char **why) {
    for (int i = 0; i < 6; i++) {
        if (mon_xrout_serve(s_k, why) != 1) return -1;
        if (mon_tadadm_service_run(&s_svc, why) != MON_TADADM_OK) return -2;
    }
    return 0;
}

/* Sends the partner's letter, lets the service run, and returns 0 or the stop. */
static int partner(const uint8_t *b, uint32_t n, const char **why) {
    s_event = MON_TAD_EV_NONE;
    if (put(b, n) != 1) return -3;
    return settle(why);
}

static void dump(const char *what, const uint8_t *b, uint32_t n) {
    printf("  %s (%u):", what, (unsigned)n);
    for (uint32_t i = 0; i < n; i++) printf(" %02X", b[i]);
    printf("\n");
}

/* The next letter from the TAD's port equals want. */
static int next_is(const uint8_t *want, uint32_t wn) {
    uint8_t b[300];
    uint32_t n = 0, from = 0;
    if (take(b, &n, &from) <= 0) {
        printf("  no letter\n");
        return 0;
    }
    if (from != s_tad_magic || n != wn || memcmp(b, want, wn) != 0) {
        dump("got", b, n);
        dump("want", want, wn);
        return 0;
    }
    return 1;
}

static int nothing_more(void) {
    uint8_t b[300];
    uint32_t n = 0;
    const int t = take(b, &n, NULL);
    if (t > 0) dump("more", b, n);
    return t == 0;
}

/* A letter from TADADM's second port (FCh/FDh) is next. */
static int tadadm_next(uint8_t type) {
    uint8_t b[300];
    uint32_t n = 0, from = 0;
    return take(b, &n, &from) > 0 && n == 6u && b[4] == type && from == s_svc.magic2;
}

/* The host reads the line from the session's console, as sintranx's command loop is to do: bytes until
 * CR, parity stripped, then its CR LF after the line (the WHO-IS-ON letter starts CR LF CR LF where the
 * command prints one). */
static int host_line(char *line, size_t max) {
    size_t i = 0;
    for (;;) {
        const int c = s_sess.console->read_char(s_sess.console->context);
        if (c < 0) return 0;
        if ((c & 0x7F) == '\r') break;
        if (i + 1u < max) line[i++] = (char)(c & 0x7F);
    }
    line[i] = '\0';
    s_sess.console->write_char(s_sess.console->context, '\r');
    s_sess.console->write_char(s_sess.console->context, '\n');
    return 1;
}

static const uint8_t k_letter[] = {0x00, 0x41, 0x00, 0x11, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A',
                                   'D',  'M',  0x00, 0xFE, 0x05, 'L', 'A', 'N', 'E', '2'};
static const uint8_t k_request[] = {0x00, 0x00, 0x00, 0x09, 0x06, 0x00, 0x1B, 0x00, 0x1C, 0x01, 0x00, 0xFF, 0x00};
/* Section 1: the partner's set-up chain; section 2: the escape messages. */
static const uint8_t k_setup[] = {0x00, 0x00, 0x00, 0x0F, 0x0C, 0x01, 0x08, 0x0D, 0x02, 0x00,
                                  0x00, 0x0F, 0x01, 0x1B, 0x1F, 0x03, 0x4C, 0x01, 0x04};
static const uint8_t k_dumm[] = {0x00, 0x00, 0x00, 0x02, 0x18, 0x00};
static const uint8_t k_esca[] = {0x00, 0x00, 0x00, 0x02, 0x08, 0x00};
static const uint8_t k_esrs[] = {0x00, 0x00, 0x00, 0x02, 0x20, 0x00};
static const uint8_t k_rese[] = {0x00, 0x00, 0x00, 0x02, 0x16, 0x00};
static const uint8_t k_reco[] = {0x00, 0x00, 0x00, 0x02, 0x17, 0x00};
static const uint8_t k_edrs[] = {0x00, 0x00, 0x00, 0x02, 0x29, 0x00};
static const uint8_t k_cers[] = {0x00, 0x00, 0x00, 0x02, 0x21, 0x00};
static const uint8_t k_dcon[] = {0x00, 0x00, 0x00, 0x02, 0x09, 0x00};
/* Section 3 */
static const uint8_t k_in_system[] = {0x00, 0x00, 0x00, 0x09, 0x01, 0x07, 0x53, 0x59, 0x53, 0xD4, 0xC5, 0x4D, 0x8D};
static const uint8_t k_out_name[] = {0x00, 0x00, 0x00, 0x0B, 0x01, 0x02, 0x0D, 0x0A,
                                     0x13, 0x02, 0x00, 0x03, 0x0E, 0x01, 0x00};
static const uint8_t k_out_password[] = {0x00, 0x00, 0x00, 0x12, 0x01, 0x0A, 'P', 'A', 'S',  'S',  'W',
                                         'O',  'R',  'D',  ':',  ' ',  0x00, 0x03, 0x01, 0xFF, 0x02, 0x00};
static const uint8_t k_in_cr[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x8D};
static const uint8_t k_out_ok[] = {0x00, 0x00, 0x00, 0x13, 0x01, 0x02, 0x0D, 0x0A, 0x00, 0x03, 0x01, 0x01, 0x01,
                                   0x02, 'O',  'K',  0x13, 0x02, 0x00, 0x06, 0x0E, 0x01, 0x01};
static const uint8_t k_out_prompt[] = {0x00, 0x00, 0x00, 0x0E, 0x01, 0x02, 0x0D, 0x0A, 0x13,
                                       0x02, 0x00, 0x0A, 0x01, 0x02, 'R',  '@',  0x02, 0x00};
static const uint8_t k_in_who[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x0A, 0xD7, 0x48,
                                   0xCF, 0x2D, 0xC9, 0x53, 0x2D, 0xCF, 0x4E, 0x8D};
/* Section 5 */
static const uint8_t k_in_logout[] = {0x00, 0x00, 0x00, 0x09, 0x01, 0x07, 0xCC, 0xCF, 0x47, 0xCF, 0x55, 0xD4, 0x8D};
static const uint8_t k_out_reset[] = {0x00, 0x00, 0x00, 0x0D, 0x00, 0x04, 0x03, 0x00, 0x00,
                                      0x00, 0x00, 0x03, 0x01, 0x00, 0x0E, 0x01, 0x00};
static const uint8_t k_out_exit[] = {0x00, 0x00, 0x00, 0x12, 0x01, 0x0C, 0x0D, 0x0A, '-',  '-',  'E', 'X',
                                     'I',  'T',  '-',  '-',  0x0D, 0x0A, 0x13, 0x02, 0x00, 0x0B};
static const uint8_t k_out_cesc1[] = {0x00, 0x00, 0x00, 0x03, 0x0E, 0x01, 0x01};

/* Connect: letter, free/busy, request, 28-byte answer, 7DUMM. Returns the TAD. */
static MonTad *connect(const char **why) {
    uint8_t b[300];
    uint32_t n = 0, from = 0;
    uint16_t msg = 0;
    uint32_t written = 0;
    (void)mon_xmsg_get(s_k, CONN, 128u, &msg);
    (void)mon_xmsg_write(s_k, CONN, 0u, k_letter, sizeof k_letter, 0, &written);
    (void)mon_xmsg_send_xrout(s_k, CONN, MON_XF_OPT_SEC, s_cport);
    check(settle(why) == 0 && take(b, &n, &from) > 0 && n == 12u, "free/busy");
    (void)mon_xmsg_get(s_k, CONN, 128u, &msg);
    (void)mon_xmsg_write(s_k, CONN, 0u, k_request, sizeof k_request, 0, &written);
    (void)mon_xmsg_send(s_k, CONN, MON_XF_OPT_SEC, from, s_cport);
    check(settle(why) == 0 && take(b, &n, &from) > 0 && n == 28u, "7CORS, 28 bytes");
    s_tad_magic = ((uint32_t)b[8] << 24) | ((uint32_t)b[9] << 16) | ((uint32_t)b[10] << 8) | b[11];
    const uint16_t lu = (uint16_t)((b[20] << 8) | b[21]);
    check(next_is(k_dumm, sizeof k_dumm), "section 1: the driver's 7DUMM after 7CORS");
    return mon_tad_find(lu);
}

/* ESCAPE at ENTER and the banner letter (section 2). */
static void enter(const char **why) {
    check(partner(k_setup, sizeof k_setup, why) == 0 && nothing_more(), "section 1: the set-up chain, no answer");
    check(partner(k_esca, sizeof k_esca, why) == 0, "7ESCA taken");
    check(next_is(k_esrs, sizeof k_esrs), "section 2: 7ESRS");
    check(next_is(k_rese, sizeof k_rese), "section 2: 7RESE");
    check(nothing_more(), "nothing until 7RECO");
    check(partner(k_reco, sizeof k_reco, why) == 0 && next_is(k_rese, sizeof k_rese), "7RECO: the second 7RESE");
    check(partner(k_reco, sizeof k_reco, why) == 0, "the second 7RECO");
    check(s_event == MON_TAD_EV_ENTER, "the host is asked for the session at ENTER");
    /* FDh is sent XFSEC+XFHIP: the kernel puts a high-priority message first on the partner's port.
     * This checks ndmonlib's kernel; the order on lane 2 is NOT MEASURED (BUGS.md M80). */
    check(tadadm_next(0xFD), "FDh from TADADM's second port (partner on this system)");
    /* The banner: head, fill, 7BMMX 01 0000, fill, 7ECKM 01, 7BDAT 92 bytes, 7SYCN 0002, 7BDAT CR LF
     * "ENTER ", 7RFI: byte for byte with this run's date in its place. */
    uint8_t want[124];
    size_t i = 0;
    static const uint8_t head[] = {0x00, 0x00, 0x00, 0x78, 0x00, 0x04, 0x03, 0x01, 0x00, 0x00,
                                   0x00, 0x03, 0x01, 0x01, 0x01, 0x5C};
    memcpy(want, head, sizeof head);
    i = sizeof head;
    static const char text[] = "\r\n" DATE "\r\n SINTRAN III - VSX/500 L\r\n--- RETROCORE EMULATED L ---\r\n";
    check(sizeof text - 1u == 92u, "the banner text is 92 bytes, as measured");
    memcpy(&want[i], text, 92u);
    i += 92u;
    static const uint8_t tail[] = {0x13, 0x02, 0x00, 0x02, 0x01, 0x08, '\r', '\n', 'E', 'N', 'T', 'E', 'R', ' ', 0x02, 0x00};
    memcpy(&want[i], tail, sizeof tail);
    i += sizeof tail;
    check(i == sizeof want && next_is(want, sizeof want), "section 2: the banner letter, byte for byte");
}

static void log_in(const char **why) {
    check(partner(k_in_system, sizeof k_in_system, why) == 0, "7BDAT SYSTEM CR");
    check(next_is(k_out_name, sizeof k_out_name), "section 3: CR LF; 7SYCN 0003; 7CESC 00 (no echo)");
    check(nothing_more(), "nothing until 7CERS");
    check(partner(k_cers, sizeof k_cers, why) == 0 && next_is(k_out_password, sizeof k_out_password),
          "section 3: 7CERS; PASSWORD: ; 7ECKM FFh; 7RFI");
    check(partner(k_in_cr, sizeof k_in_cr, why) == 0 && s_event == MON_TAD_EV_CHECK, "7BDAT CR: the check");
}

static void logged_in(MonTad *tad, const char **why) {
    check(mon_tadadm_service_login_done(&s_svc, tad, true, why) == MON_TADADM_OK, "the log-in went through");
    check(tadadm_next(0xFC), "FCh from TADADM's second port (partner on this system, high priority: first)");
    check(next_is(k_out_ok, sizeof k_out_ok), "section 3: CR LF; 7ECKM 01; OK; 7SYCN 0006; 7CESC 01");
    check(mon_tadadm_service_prompt(&s_svc, tad, "R@", why) == MON_TADADM_OK && nothing_more(),
          "the prompt waits for 7CERS");
    check(partner(k_cers, sizeof k_cers, why) == 0 && next_is(k_out_prompt, sizeof k_out_prompt),
          "section 3: 7CERS; CR LF; 7SYCN 000Ah; R@; 7RFI");
}

/* The session reads one line; the host answers with CR LF and the prompt (section 4's letter). */
static const uint8_t k_after_line[] = {0x00, 0x00, 0x00, 0x0E, 0x01, 0x02, 0x0D, 0x0A, 0x13,
                                       0x02, 0x00, 0x0A, 0x01, 0x02, 'R',  '@',  0x02, 0x00};
static int line_then_prompt(MonTad *tad, const char *want) {
    char line[64];
    const char *why = "";
    MonSession *before = mon_session_serve(&s_sess);
    const int ok = host_line(line, sizeof line) && strcmp(line, want) == 0;
    (void)mon_session_serve(before);
    if (!ok) printf("  line: \"%s\", want \"%s\"\n", line, want);
    return ok && mon_tadadm_service_prompt(&s_svc, tad, "R@", &why) == MON_TADADM_OK &&
           next_is(k_after_line, sizeof k_after_line);
}

/* The input editing keys over a TAD session at @, replayed letter by letter from nd-lang
 * docs/measurements/tad-del-keys-2026-12-07.md (lane 2; the partner's bytes with even parity in bit 7,
 * as libxmsg sent them). The previous line is WHO-IS-ON (session_one typed it just before). */
static void edit_keys(MonTad *tad) {
    const char *why = "";
    static const uint8_t k_a[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0xE1};
    static const uint8_t k_b[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0xE2};
    static const uint8_t k_c[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x63};
    static const uint8_t k_bs[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x88};
    static const uint8_t k_ctla[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x81};
    static const uint8_t k_cr[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0x8D};
    static const uint8_t k_rfi[] = {0x00, 0x00, 0x00, 0x02, 0x02, 0x00};
    static const uint8_t k_hat[] = {0x00, 0x00, 0x00, 0x06, 0x01, 0x01, 0x5E, 0x00, 0x02, 0x00};
    static const uint8_t k_copied[] = {0x00, 0x00, 0x00, 0x0C, 0x01, 0x07, 'O', '-', 'I', 'S',
                                       '-',  'O',  'N',  0x00, 0x02, 0x00};

    /* Section 6 case 1: a, b, BS, c, CR one key a letter: RFI, RFI, "O-IS-ON" + RFI, RFI; the line read */
    check(partner(k_a, sizeof k_a, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.1: a: 7RFI, no data");
    check(partner(k_b, sizeof k_b, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.1: b: 7RFI, no data");
    check(partner(k_bs, sizeof k_bs, &why) == 0 && next_is(k_copied, sizeof k_copied),
          "6.1: BS: 7BDAT O-IS-ON (the previous line from column 3), fill, 7RFI");
    check(partner(k_c, sizeof k_c, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.1: c: 7RFI, no data");
    check(partner(k_cr, sizeof k_cr, &why) == 0 && s_event == MON_TAD_EV_INPUT && line_then_prompt(tad, "abO-IS-ONc"),
          "6.1: CR: the line read is ab, O-IS-ON, c");

    /* Section 6 case 2: a, b, CTRL-A, c, CR: CTRL-A gives 7BDAT ^ + 7RFI and removes b */
    check(partner(k_a, sizeof k_a, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.2: a: 7RFI");
    check(partner(k_b, sizeof k_b, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.2: b: 7RFI");
    check(partner(k_ctla, sizeof k_ctla, &why) == 0 && next_is(k_hat, sizeof k_hat), "6.2: CTRL-A: 7BDAT ^, fill, 7RFI");
    check(partner(k_c, sizeof k_c, &why) == 0 && next_is(k_rfi, sizeof k_rfi), "6.2: c: 7RFI");
    check(partner(k_cr, sizeof k_cr, &why) == 0 && s_event == MON_TAD_EV_INPUT && line_then_prompt(tad, "ac"),
          "6.2: CR: the line read is ac");

    /* Section 2 (case B): a b DEL in one letter: 7BDAT ^ + 7RFI; then c CR: the line is ac */
    static const uint8_t k_abdel[] = {0x00, 0x00, 0x00, 0x05, 0x01, 0x03, 0xE1, 0xE2, 0xFF};
    static const uint8_t k_ccr[] = {0x00, 0x00, 0x00, 0x04, 0x01, 0x02, 0x63, 0x8D};
    check(partner(k_abdel, sizeof k_abdel, &why) == 0 && next_is(k_hat, sizeof k_hat), "2: a b DEL: 7BDAT ^, fill, 7RFI");
    check(partner(k_ccr, sizeof k_ccr, &why) == 0 && s_event == MON_TAD_EV_INPUT && line_then_prompt(tad, "ac"),
          "2: c CR: the line read is ac");
}

/* A program reading its terminal on a TAD waits on the TAD console (sintranx PLAN G14): as a terminal
 * console, wait_for_input_until gives 0 when the time is up with nothing typed and 1 as soon as the
 * partner's line has come (woken from the thread that serves the link), and wait_for_input returns
 * 1 when a line is waiting. */
static ConsoleIO *s_wait_console;
static int s_wait_got;
static void *waiter(void *arg) {
    (void)arg;
    s_wait_got = s_wait_console->wait_for_input_until(s_wait_console->context, 0u, 5000);
    return NULL;
}

static void console_waits(MonTad *tad) {
    const char *why = "";
    static const uint8_t k_ccr[] = {0x00, 0x00, 0x00, 0x04, 0x01, 0x02, 0x63, 0x8D};
    ConsoleIO *c = s_sess.console;
    check(c->wait_for_input_until != NULL && c->wait_for_input != NULL, "G14: the TAD console has its waits");
    if (c->wait_for_input_until == NULL || c->wait_for_input == NULL) return;
    check(c->wait_for_input_until(c->context, 0u, 30) == 0, "G14: nothing typed: the time is up, 0");
    s_wait_console = c;
    s_wait_got = 99;
    pthread_t th;
    check(pthread_create(&th, NULL, waiter, NULL) == 0, "G14: the program thread waits");
    struct timespec pause = {0, 50 * 1000000L};
    (void)nanosleep(&pause, NULL);
    struct timespec t0, t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    check(partner(k_ccr, sizeof k_ccr, &why) == 0 && s_event == MON_TAD_EV_INPUT, "G14: the partner types c CR");
    (void)pthread_join(th, NULL);
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    const long ms = (long)(t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    check(s_wait_got == 1 && ms < 1000L, "G14: the wait ends at once when the line comes, 1");
    check(c->wait_for_input(c->context) == 1, "G14: wait_for_input with a line waiting: 1 at once");
    check(line_then_prompt(tad, "c"), "G14: the line read is c");
}

static void session_one(void) {
    const char *why = "";
    MonTad *tad = connect(&why);
    check(tad != NULL && tad->lu == 01400u, "TAD 768");
    enter(&why);
    log_in(&why);
    logged_in(tad, &why);

    /* WHO-IS-ON: the host's lines, then fill (odd text), 7SYCN 000Ah, R@, 7RFI (section 3) */
    check(partner(k_in_who, sizeof k_in_who, &why) == 0 && s_event == MON_TAD_EV_INPUT, "7BDAT WHO-IS-ON CR");
    char line[64];
    MonSession *before = mon_session_serve(&s_sess);
    char cwhy[160];
    check(host_line(line, sizeof line) && strcmp(line, "WHO-IS-ON") == 0, "the session reads the line");
    const int wr = mon_command_who_is_on("", cwhy, sizeof cwhy);
    if (wr != MON_COMMAND_DONE) printf("  WHO-IS-ON: %d %s\n", wr, cwhy);
    check(wr == MON_COMMAND_DONE, "WHO-IS-ON runs");
    (void)mon_session_serve(before);
    check(mon_tadadm_service_prompt(&s_svc, tad, "R@", &why) == MON_TADADM_OK, "prompt");
    {
        static const char text[] = "\r\n\r\n===>    768  SYSTEM\r\n";
        uint8_t want[64];
        size_t n = sizeof text - 1u;
        want[0] = 0x00;
        want[1] = 0x00;
        want[2] = 0x00;
        want[4] = 0x01;
        want[5] = (uint8_t)n;
        memcpy(&want[6], text, n);
        size_t i = 6u + n;
        check((i & 1u) == 1u, "the text leaves the next message at an odd place");
        static const uint8_t tail[] = {0x00, 0x13, 0x02, 0x00, 0x0A, 0x01, 0x02, 'R', '@', 0x02, 0x00};
        memcpy(&want[i], tail, sizeof tail);
        i += sizeof tail;
        want[3] = (uint8_t)(i - 4u);
        check(next_is(want, (uint32_t)i), "section 3: the WHO-IS-ON letter, fill before 7SYCN");
    }

    edit_keys(tad);
    console_waits(tad);

    /* ESCAPE in a program (section 4): 7ESRS, one 7RESE, then the host's CR LF and prompt. The program
     * waits in a read on the TAD console meanwhile (G14): the wait must end at the 7RECO with -1 (no
     * byte can come for this program), or the host's stop would leave the program thread blocked. */
    s_wait_console = s_sess.console;
    s_wait_got = 99;
    pthread_t esc_th;
    check(pthread_create(&esc_th, NULL, waiter, NULL) == 0, "G14: the program thread waits in a read");
    {
        struct timespec pause = {0, 50 * 1000000L};
        (void)nanosleep(&pause, NULL);
    }
    struct timespec e0, e1;
    (void)clock_gettime(CLOCK_MONOTONIC, &e0);
    check(partner(k_esca, sizeof k_esca, &why) == 0 && next_is(k_esrs, sizeof k_esrs) && next_is(k_rese, sizeof k_rese),
          "section 4: 7ESCA in a program: 7ESRS, 7RESE");
    check(partner(k_reco, sizeof k_reco, &why) == 0 && s_event == MON_TAD_EV_ESCAPE_PROGRAM && nothing_more(),
          "7RECO: only one 7RESE; the host stops the program");
    (void)pthread_join(esc_th, NULL);
    (void)clock_gettime(CLOCK_MONOTONIC, &e1);
    {
        const long ms = (long)(e1.tv_sec - e0.tv_sec) * 1000L + (e1.tv_nsec - e0.tv_nsec) / 1000000L;
        check(s_wait_got == -1 && ms < 1000L, "G14: ESCAPE in a program ends the program's read wait at once, -1");
    }
    s_sess.console->write_char(s_sess.console->context, '\r');
    s_sess.console->write_char(s_sess.console->context, '\n');
    static const uint8_t k_after_escape[] = {0x00, 0x00, 0x00, 0x0E, 0x01, 0x02, 0x0D, 0x0A, 0x13,
                                             0x02, 0x00, 0x0A, 0x01, 0x02, 'R',  '@',  0x02, 0x00};
    check(mon_tadadm_service_prompt(&s_svc, tad, "R@", &why) == MON_TADADM_OK &&
              next_is(k_after_escape, sizeof k_after_escape),
          "section 4: CR LF 7SYCN 000Ah R@ 7RFI");
    check(s_sess.console->wait_for_input_until(s_sess.console->context, 0u, 30) == 0,
          "G14: after the prompt's 7RFI the next read waits again (nothing typed: 0)");

    /* A program writing in a loop (nd-lang docs/measurements/tad-output-loop-lane2-2026-12-13.md, run
     * tl4): CR LF, 7BMMX 00 0000 and 7ECKM 00 as the program starts, then X after X. The first letter is
     * filled to 7FBSI, 264 bytes (7BDAT of F4h); the next letters end with their 7BDAT full at FFh
     * (261 bytes); at the ESCAPE the text not sent yet goes in one letter with 7RESE at its end, after
     * the 7ESRS. */
    {
        ConsoleIO *c = s_sess.console;
        MonTerminalLink *tl = s_sess.link;
        c->write_char(c->context, '\r');
        c->write_char(c->context, '\n');
        tl->brk(tl->ctx, 0x00u, 0x0000u);
        tl->echo(tl->ctx, 0x00u);
        for (int x = 0; x < 244 + 255 + 74; x++) c->write_char(c->context, 'X');
        uint8_t want[270];
        static const uint8_t head1[] = {0x00, 0x00, 0x01, 0x04, 0x01, 0x02, 0x0D, 0x0A, 0x00, 0x04,
                                        0x03, 0x00, 0x00, 0x00, 0x00, 0x03, 0x01, 0x00, 0x01, 0xF4};
        memcpy(want, head1, sizeof head1);
        memset(&want[sizeof head1], 'X', 244u);
        check(next_is(want, 264u), "tl4: the first letter is 264 bytes, 7BDAT F4h");
        static const uint8_t head2[] = {0x00, 0x00, 0x01, 0x01, 0x01, 0xFF};
        memcpy(want, head2, sizeof head2);
        memset(&want[sizeof head2], 'X', 255u);
        check(next_is(want, 261u), "tl4: the next letter ends with its 7BDAT full, 261 bytes");
        check(nothing_more(), "tl4: 74 X not sent yet");
        static const uint8_t head3[] = {0x00, 0x00, 0x00, 0x4E, 0x01, 0x4A};
        memcpy(want, head3, sizeof head3);
        memset(&want[sizeof head3], 'X', 74u);
        want[80] = 0x16;
        want[81] = 0x00;
        check(partner(k_esca, sizeof k_esca, &why) == 0 && next_is(k_esrs, sizeof k_esrs) && next_is(want, 82u),
              "tl4: ESCAPE: 7ESRS, then the 74 X and 7RESE in one letter");
        check(partner(k_reco, sizeof k_reco, &why) == 0 && s_event == MON_TAD_EV_ESCAPE_PROGRAM && nothing_more(),
              "tl4: 7RECO: the host stops the program");
        c->write_char(c->context, '\r');
        c->write_char(c->context, '\n');
        check(mon_tadadm_service_prompt(&s_svc, tad, "R@", &why) == MON_TADADM_OK &&
                  next_is(k_after_escape, sizeof k_after_escape),
              "tl4: CR LF 7SYCN 000Ah R@ 7RFI");
        /* Back to echo strategy 01 for the LOG-OUT part below (lane 2 sent 7BMMX 01 and 7ECKM 01 after the
         * prompt, run tl4); that letter is taken here and not compared. */
        tl->echo(tl->ctx, 0x01u);
        tl->flush(tl->ctx);
        uint8_t skip[300];
        uint32_t skip_n = 0;
        check(take(skip, &skip_n, NULL) > 0, "tl4: the 7ECKM 01 letter");
    }

    /* LOGOUT (section 5) */
    check(partner(k_in_logout, sizeof k_in_logout, &why) == 0 && s_event == MON_TAD_EV_INPUT, "7BDAT LOGOUT CR");
    before = mon_session_serve(&s_sess);
    check(host_line(line, sizeof line) && strcmp(line, "LOGOUT") == 0, "the session reads LOGOUT");
    /* The clock at the instant of the measured letter, 1988-12-16 09:34:47 (SINTRAN's own clock on
     * lane 2), so the whole letter is compared with the captured bytes. */
    mon_clock_set_deterministic((time_t)598268087);
    check(mon_command_logout("", cwhy, sizeof cwhy) == MON_COMMAND_DONE, "LOGOUT runs");
    mon_clock_set_deterministic(DECEMBER_EPOCH);
    (void)mon_session_serve(before);
    {
        /* nd-lang docs/measurements/tad-logout-lane2-2026-12-08.md section 2, letter 1, byte for byte:
         * 7BDAT of 34 bytes = CR LF and the date line with no CR LF of its own, then 7CESC 00. */
        static const uint8_t want[] = {0x00, 0x00, 0x00, 0x27, 0x01, 0x22, 0x0D, 0x0A, 0x20, 0x30, 0x39,
                                       0x2E, 0x33, 0x34, 0x2E, 0x34, 0x37, 0x20, 0x20, 0x20, 0x20, 0x20,
                                       0x31, 0x36, 0x20, 0x44, 0x45, 0x43, 0x45, 0x4D, 0x42, 0x45, 0x52,
                                       0x20, 0x20, 0x20, 0x31, 0x39, 0x38, 0x38, 0x0E, 0x01, 0x00};
        check(next_is(want, (uint32_t)sizeof want), "section 5: the measured letter, CR LF and the date; 7CESC 00");
    }
    check(nothing_more(), "the rest waits for 7CERS");
    check(partner(k_cers, sizeof k_cers, &why) == 0 && next_is(k_out_reset, sizeof k_out_reset),
          "section 5: 7BMMX 00 0000; 7ECKM 00; 7CESC 00");
    check(partner(k_cers, sizeof k_cers, &why) == 0 && next_is(k_out_exit, sizeof k_out_exit) &&
              next_is(k_out_cesc1, sizeof k_out_cesc1),
          "section 5: CR LF --EXIT-- CR LF 7SYCN 000Bh; then 7CESC 01 alone");
    check(mon_tadadm_service_logged_out(&s_svc, tad, &why) == MON_TADADM_OK && tadadm_next(0xFD), "FDh after LOGOUT");
    check(partner(k_dumm, sizeof k_dumm, &why) == 0 && nothing_more(), "the partner's 7DUMM: no answer");
    check(partner(k_dcon, sizeof k_dcon, &why) == 0 && s_event == MON_TAD_EV_DISCONNECTED && nothing_more(),
          "7DCON: no answer, the host ends the session");
    check(tad->portno == 0u && (tad->flagb & MON_TAD_FLAGB_DISCONNECTED), "the TAD is free (column G)");
}

/* ESCAPE at PASSWORD (section 4): 7EDRS, the password prompt stays; CR then logs in. */
static void session_escape_off(void) {
    const char *why = "";
    MonTad *tad = connect(&why);
    enter(&why);
    check(partner(k_in_system, sizeof k_in_system, &why) == 0 && next_is(k_out_name, sizeof k_out_name) &&
              partner(k_cers, sizeof k_cers, &why) == 0 && next_is(k_out_password, sizeof k_out_password),
          "at PASSWORD");
    check(partner(k_esca, sizeof k_esca, &why) == 0 && next_is(k_edrs, sizeof k_edrs) && nothing_more(),
          "section 4: 7ESCA at PASSWORD: 7EDRS only");
    check(partner(k_dumm, sizeof k_dumm, &why) == 0 && nothing_more(), "the partner's 7DUMM: no answer");
    check(partner(k_in_cr, sizeof k_in_cr, &why) == 0 && s_event == MON_TAD_EV_CHECK, "CR: the check");
    logged_in(tad, &why);

    /* What was not measured stops by name. */
    static const uint8_t k_del[] = {0x00, 0x00, 0x00, 0x03, 0x01, 0x01, 0xFF};
    check(partner(k_del, sizeof k_del, &why) == -2 && strstr(why, "DEL") != NULL && strstr(why, "M80") == NULL,
          "DEL on an empty line stops by name (not measured)");
}

static void stops(void) {
    const char *why = "";
    MonTad *tad = connect(&why);
    (void)tad;
    static const uint8_t k_nwre[] = {0x00, 0x00, 0x00, 0x02, 0x26, 0x00};
    check(partner(k_nwre, sizeof k_nwre, &why) == -2 && strstr(why, "7NWRE") != NULL, "7NWRE stops by name");
}

static void stop_sync(void) {
    const char *why = "";
    MonTad *tad = connect(&why);
    enter(&why);
    s_sess.link->sync(s_sess.link->ctx, 0x0007u);
    check(mon_tad_link_want_input(mon_tad_link_find(s_svc.links, MON_TAD_LINKS, tad), &why) == 0 &&
              strstr(why, "7SYCN") != NULL,
          "a 7SYCN value not seen on the wire stops by name");
}

int main(void) {
    char root[64];
    char why_buf[128];
    const char *why = "";
    (void)snprintf(root, sizeof root, "/tmp/ndmon_taddrv_XXXXXX");
    if (mkdtemp(root) == NULL) return 2;
    char path[128];
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "w");
    if (!f) return 2;
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\"}]}", f);
    (void)fclose(f);
    mon_config_set_sintran_root(root);
    mon_clock_set_deterministic(DECEMBER_EPOCH);

    check(mon_system_set_terminals(NULL, 0u, why_buf, sizeof why_buf) == 0, "the lane-2 terminal list");
    snprintf(mon_system()->system_name, sizeof mon_system()->system_name, "--- RETROCORE EMULATED L ---");
    mon_xmsg_system_set_number(0144u);
    mon_xmsg_system_set_name("LANE2");
    s_k = mon_xmsg_start(0144u, test_atim2);
    mon_xmsg_set_name(s_k, "LANE2");
    check(s_k != NULL, "XMSG started");
    memset(&s_svc, 0, sizeof s_svc);
    s_svc.host_fn = host;
    check(mon_tadadm_service_start(&s_svc, s_k, &why) == MON_TADADM_OK && settle(&why) == 0 &&
              s_svc.phase == MON_TADADM_SVC_SERVING,
          "TADADM serving");
    check(mon_xmsg_open(s_k, CONN, &s_cport) == 1, "the partner's port");

    session_one();
    session_escape_off();
    mon_session_end(&s_sess);
    stops();
    stop_sync();

    mon_tadadm_service_stop(&s_svc);
    mon_xmsg_stop(s_k);
    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    if (system(cmd) != 0) printf("  could not remove %s\n", root);
    return test_finish("tad_driver");
}
