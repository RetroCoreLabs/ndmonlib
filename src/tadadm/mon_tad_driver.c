/*
 * mon_tad_driver.c - the TAD driver's messages to and from the partner (mon_tad_driver.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * Source: nd-lang docs/measurements/tad-driver-wire-2026-12-07.md (sections are named below). Where the
 * measurement does not show a case, the code stops and names it (BUGS.md M80).
 */
#include "mon_tad_driver.h"

#include <stdio.h>
#include <string.h>

#include "mon_tad.h"
#include "mon_wait.h"

static int fail(MonTadLink *l, const char *what) {
    snprintf(l->stop_text, sizeof l->stop_text, "TAD %u driver: %s", l->tad ? (unsigned)l->tad->lu : 0u, /* BUGS.md M80 */
             what);
    l->stop = l->stop_text;
    mon_wait_wake(); /* a program waiting on the console sees that no byte can come */
    return 0;
}

/* One letter to the partner from the TAD's port: XFGET, XFWRI, XFSND. The driver's own XMSG calls are
 * not traced (level 10): the send options are not known; plain. The frame flags on the wire differed
 * (86h, 92h, 96h): what they carry is NOT VALIDATED. */
static int send_letter(MonTadLink *l, const uint8_t *b, size_t n) {
    uint16_t msg = 0;
    uint32_t written = 0;
    int st = mon_xmsg_get(l->k, l->task, MON_TAD_LETTER_MAX, &msg);
    if (st == 1) st = mon_xmsg_write(l->k, l->task, 0u, b, (uint32_t)n, 0, &written);
    if (st == 1 && written != n) st = -1;
    if (st == 1) st = mon_xmsg_send(l->k, l->task, 0u, l->tad->partner_magic, l->tad->portno);
    if (st != 1) return fail(l, "XFGET/XFWRI/XFSND of a letter to the partner failed");
    return 1;
}

/* A letter of one message with no data: `00 00 00 02 <type> 00` (7ESRS, 7RESE, 7EDRS, section 2). */
static int send_short(MonTadLink *l, uint8_t type) {
    const uint8_t b[6] = {0x00, 0x00, 0x00, 0x02, type, 0x00};
    return send_letter(l, b, sizeof b);
}

/* The letters made while no 7CERS is awaited go; a letter ending in 7CESC makes the next wait. */
static int pump(MonTadLink *l) {
    while (l->queued > 0u && !l->wait_cers) {
        if (!send_letter(l, l->queue[0], l->queue_n[0])) return 0;
        l->wait_cers = l->queue_cesc[0];
        l->queued--;
        for (size_t i = 0; i < l->queued; i++) {
            memcpy(l->queue[i], l->queue[i + 1u], l->queue_n[i + 1u]);
            l->queue_n[i] = l->queue_n[i + 1u];
            l->queue_cesc[i] = l->queue_cesc[i + 1u];
        }
    }
    return 1;
}

/* The letter being made is complete: its length into the head, then it goes (or waits for 7CERS). */
static int end_letter(MonTadLink *l) {
    if (l->cur_n == 0u) return 1;
    if (l->queued == MON_TAD_QUEUE) return fail(l, "more letters waiting for 7CERS than measured");
    const size_t len = l->cur_n - 4u;
    l->cur[0] = 0x00;
    l->cur[1] = 0x00;
    l->cur[2] = (uint8_t)(len >> 8);
    l->cur[3] = (uint8_t)len;
    memcpy(l->queue[l->queued], l->cur, l->cur_n);
    l->queue_n[l->queued] = l->cur_n;
    l->queue_cesc[l->queued] = l->cur_cesc;
    l->queued++;
    l->cur_n = 0u;
    l->bdat = 0u;
    l->cur_cesc = false;
    return pump(l);
}

/* Where a message may start in the letter (offsets counted from the letter's first byte, head
 * included). Measured (section 2, 3, 5): 7ECKM and 7BMMX always at an odd offset, a 00 put before
 * them when the offset was even; 7SYCN always at an even offset, a 00 before it when it was odd (after
 * the 67-byte WHO-IS-ON text); 7BDAT, 7CESC and 7RFI were only ever at an even offset - at an odd one
 * whether a 00 comes first was not seen, and that stops. */
enum { AT_ODD, AT_EVEN, AT_EVEN_SEEN };

static int open_message(MonTadLink *l, uint8_t type, uint8_t count, int where) {
    if (l->cur_n == 0u) l->cur_n = 4u;
    l->bdat = 0u;
    const bool odd = (l->cur_n & 1u) != 0u;
    const bool fill = (where == AT_ODD && !odd) || (where == AT_EVEN && odd);
    if (where == AT_EVEN_SEEN && odd) return fail(l, "7BDAT, 7CESC or 7RFI at an odd place in a letter: not measured");
    if (l->cur_n + (fill ? 1u : 0u) + 2u + count > MON_TAD_LETTER_MAX)
        return fail(l, "a letter longer than 7FBSI (264 bytes): how the driver splits it is not measured");
    if (fill) l->cur[l->cur_n++] = 0x00;
    l->cur[l->cur_n++] = type;
    l->cur[l->cur_n++] = count;
    return 1;
}

static void text_byte(void *ctx, int ch) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    /* A program writing in a loop (nd-lang docs/measurements/tad-output-loop-lane2-2026-12-13.md, run
     * tl4): a letter goes when it is full at 7FBSI, 264 bytes (the first, 7BDAT F4h after CR LF, 7BMMX
     * and 7ECKM), or when its 7BDAT is full at FFh (the next ones, 261 bytes); the next byte opens a new
     * letter. */
    if (l->cur_n >= MON_TAD_LETTER_MAX || (l->bdat != 0u && l->cur[l->bdat + 1u] == 0xFFu)) {
        if (!end_letter(l)) return;
    }
    if (l->bdat != 0u && l->cur[l->bdat + 1u] < 0xFFu) {
        if (l->cur_n + 1u > MON_TAD_LETTER_MAX) {
            (void)fail(l, "a letter longer than 7FBSI (264 bytes): how the driver splits it is not measured");
            return;
        }
        l->cur[l->bdat + 1u]++;
        l->cur[l->cur_n++] = (uint8_t)ch;
        return;
    }
    if (!open_message(l, MON_TAD_BDAT, 0u, AT_EVEN_SEEN)) return;
    l->bdat = l->cur_n - 2u;
    if (l->cur_n + 1u > MON_TAD_LETTER_MAX) {
        (void)fail(l, "a letter longer than 7FBSI (264 bytes): how the driver splits it is not measured");
        return;
    }
    l->cur[l->bdat + 1u] = 1u;
    l->cur[l->cur_n++] = (uint8_t)ch;
}

/* 7SYCN: the values of section 3 only (0002, 0003, 0006, 000A, 000B, 000C); what they mean is NOT
 * VALIDATED, and any other value stops. */
static void link_sync(void *ctx, uint16_t word) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    if (word != 0x0002u && word != 0x0003u && word != 0x0006u && word != 0x000Au && word != 0x000Bu &&
        word != 0x000Cu) {
        (void)fail(l, "a 7SYCN value that was not seen on the wire");
        return;
    }
    if (!open_message(l, MON_TAD_SYCN, 2u, AT_EVEN)) return;
    l->cur[l->cur_n++] = (uint8_t)(word >> 8);
    l->cur[l->cur_n++] = (uint8_t)word;
}

/* 7CESC (RP 911 CCESC/CMESC): 00 when escape is off, 01 otherwise; the letter ends with it and the
 * next waits for the partner's 7CERS (section 3: every 7CESC was the last message of its letter). */
static void link_escape(void *ctx, bool on) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    if (!open_message(l, MON_TAD_CESC, 1u, AT_EVEN_SEEN)) return;
    l->cur[l->cur_n++] = on ? 0x01u : 0x00u;
    l->escape_off = !on;
    l->cur_cesc = true;
    (void)end_letter(l);
}

/* 7ECKM (RP 750 BDECHO): the byte is the echo strategy. Seen: 01 (the partner echoes, libxmsg did), FFh
 * (the password), 00 (log-out). */
static void link_echo(void *ctx, uint8_t strategy) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    if (!open_message(l, MON_TAD_ECKM, 1u, AT_ODD)) return;
    l->cur[l->cur_n++] = strategy;
    l->echo = strategy;
    l->term.partner_echoes = strategy == 0x01u;
}

/* 7BMMX (RP 783 BDBREA): the break strategy byte and the word BRKMAX. */
static void link_brk(void *ctx, uint8_t strategy, uint16_t brkmax) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    if (!open_message(l, MON_TAD_BMMX, 3u, AT_ODD)) return;
    l->cur[l->cur_n++] = strategy;
    l->cur[l->cur_n++] = (uint8_t)(brkmax >> 8);
    l->cur[l->cur_n++] = (uint8_t)brkmax;
}

static void link_flush(void *ctx) {
    MonTadLink *l = ctx;
    if (l->stop) return;
    (void)end_letter(l);
}

int mon_tad_link_want_input(MonTadLink *l, const char **why) {
    if (l->stop) {
        *why = l->stop;
        return 0;
    }
    /* A new read after the ESCAPE in a program: the stopped program's break is over (G14). */
    __atomic_store_n(&l->escape_break, false, __ATOMIC_RELEASE);
    if (l->rfi_out) return 1;
    /* SNDRFI (RP 1120-1195): 7RFI ends the letter (section 2, 3: always the last message). After a
     * 7BDAT that ends at an odd place a 00 comes first: `01 01 5E 00 02 00` and `01 07 "O-IS-ON" 00 02
     * 00` (nd-lang tad-del-keys-2026-12-07.md sections 2 and 6). */
    if (open_message(l, MON_TAD_RFI, 0u, l->bdat != 0u ? AT_EVEN : AT_EVEN_SEEN) && end_letter(l)) {
        l->rfi_out = true;
        return 1;
    }
    *why = l->stop;
    return 0;
}

static int read_byte(void *ctx) {
    MonTadLink *l = ctx;
    if (l->in_at < l->in_n) return l->in[l->in_at++];
    const char *why = "";
    (void)mon_tad_link_want_input(l, &why);
    return -1;
}

static bool byte_available(void *ctx) {
    const MonTadLink *l = ctx;
    return l->in_at < l->in_n;
}

/* The console's waits (sintranx PLAN G14): a program reading its terminal on a TAD waits on the
 * program's thread while the link is served on another, which takes the partner's line
 * (mon_tad_link_partner) and wakes it. What the waits look at: the bytes of the line not read yet,
 * and whether any can still come (the link closed by 7DCON, or stopped by name). */
static size_t bytes_waiting(const MonTadLink *l) {
    const size_t n = __atomic_load_n(&l->in_n, __ATOMIC_ACQUIRE);
    const size_t at = __atomic_load_n(&l->in_at, __ATOMIC_ACQUIRE);
    return n > at ? n - at : 0u;
}

static bool link_gone(const MonTadLink *l) {
    return !__atomic_load_n(&l->used, __ATOMIC_ACQUIRE) || l->stop != NULL ||
           __atomic_load_n(&l->escape_break, __ATOMIC_ACQUIRE);
}

static int any_waiting(void *ctx) {
    const MonTadLink *l = ctx;
    if (bytes_waiting(l) > 0u) return 1;
    return link_gone(l) ? -1 : 0;
}

/* ConsoleIO.wait_for_input: 1 once a byte of the partner's line is waiting, 0 when none can come. */
static int wait_any(void *ctx) {
    return mon_wait_for(any_waiting, ctx, -1) == 1 ? 1 : 0;
}

typedef struct MoreThan {
    const MonTadLink *l;
    size_t seen;
} MoreThan;

static int more_than(void *ctx) {
    const MoreThan *m = ctx;
    if (bytes_waiting(m->l) > m->seen) return 1;
    return link_gone(m->l) ? -1 : 0;
}

/* ConsoleIO.wait_for_input_until: 1 more than seen bytes waiting, 0 the time is up, -1 none can come. */
static int wait_more_until(void *ctx, size_t seen, int64_t timeout_ms) {
    MoreThan m = {ctx, seen};
    return mon_wait_for(more_than, &m, timeout_ms < 0 ? 0 : timeout_ms);
}

MonTadLink *mon_tad_link_open(MonTadLink *pool, size_t n, MonTad *tad, MonXmsg *k, uint32_t task) {
    for (size_t i = 0; i < n; i++) {
        MonTadLink *l = &pool[i];
        if (l->used) continue;
        memset(l, 0, sizeof *l);
        l->used = true;
        l->tad = tad;
        l->k = k;
        l->task = task;
        l->term.ctx = l;
        l->term.sync = link_sync;
        l->term.escape_enable = link_escape;
        l->term.echo = link_echo;
        l->term.brk = link_brk;
        l->term.flush = link_flush;
        l->console.context = l;
        l->console.write_char = text_byte;
        l->console.read_char = read_byte;
        l->console.char_available = byte_available;
        l->console.wait_for_input = wait_any;
        l->console.wait_for_input_until = wait_more_until;
        return l;
    }
    return NULL;
}

MonTadLink *mon_tad_link_find(MonTadLink *pool, size_t n, const MonTad *tad) {
    for (size_t i = 0; i < n; i++) {
        if (pool[i].used && pool[i].tad == tad) return &pool[i];
    }
    return NULL;
}

void mon_tad_link_close(MonTadLink *l) {
    if (l->session) {
        if (l->session->console == &l->console) l->session->console = NULL;
        if (l->session->link == &l->term) l->session->link = NULL;
    }
    __atomic_store_n(&l->used, false, __ATOMIC_RELEASE);
    mon_wait_wake(); /* a program waiting on the console sees that no byte can come */
}

int mon_tad_link_enter(MonTadLink *l, MonSession *session, MonLogIn *login, const char **why) {
    l->session = session;
    l->login = login;
    session->console = &l->console;
    session->link = &l->term;
    /* Section 2: the banner letter starts 7BMMX 01 0000, 7ECKM 01, then the banner (7BDAT), 7SYCN 0002,
     * 7BDAT CR LF "ENTER ", 7RFI. */
    link_brk(l, 0x01u, 0x0000u);
    link_echo(l, 0x01u);
    mon_login_begin(login, session);
    return mon_tad_link_want_input(l, why);
}

/* The partner's 7BDAT (section 3). While logging in: one whole line ending in CR. Logged in: the keys
 * of a line, edited as SINTRAN III's terminal driver edits them over a TAD session at @ (nd-lang
 * docs/measurements/tad-del-keys-2026-12-07.md, lane 2):
 * - DEL and CTRL-A remove the last key of the line and get 7BDAT "^" (sections 2 and 6, case 2);
 * - BS copies the rest of the previous line, from the column the line has reached, and gets 7BDAT with
 *   that text (section 6, cases 1 and 3);
 * - other keys get no echo;
 * then 7RFI in the same letter; at CR the line goes to the session's read. Not measured, so stopped by
 * name: DEL or CTRL-A on an empty line, BS with nothing to copy, edit keys while logging in, and readers
 * other than @ for BS and CTRL-A (the driver cannot tell the reader; DEL was the same at @, X-C: and
 * TERMINAL-STATUS, section 2). */
static int partner_text(MonTadLink *l, const uint8_t *b, size_t count) {
    if (!l->rfi_out) return fail(l, "7BDAT from the partner with no 7RFI out: not measured");
    if (!l->session) return fail(l, "7BDAT before the ESCAPE at ENTER: not measured");
    /* Input was measured under 7ECKM 01 (the name, commands) and FFh (the password). */
    if (l->echo != 0x01u && l->echo != 0xFFu)
        return fail(l, "7BDAT under an echo strategy other than 01 or FFh: not measured");
    if (count == 0u) return fail(l, "an empty 7BDAT: not measured");
    for (size_t i = 0; i + 1u < count; i++) {
        if ((b[i] & 0x7Fu) == 0x0Du) return fail(l, "bytes after CR in one 7BDAT: not measured");
    }
    const bool line_end = (b[count - 1u] & 0x7Fu) == 0x0Du;
    if (l->session->logging_in && l->login) {
        if (!line_end || l->part_n != 0u)
            return fail(l, "keys without CR while logging in (the name or the password): not measured");
        for (size_t i = 0; i < count; i++) {
            const uint8_t c = (uint8_t)(b[i] & 0x7Fu);
            if (c == 0x7Fu || c == 0x01u || c == 0x08u)
                return fail(l, "DEL, CTRL-A or BS while logging in: not measured");
        }
        l->rfi_out = false;
        int r = MON_LOGIN_MORE;
        for (size_t i = 0; i < count; i++) r = mon_login_byte(l->login, b[i]);
        if (l->stop) return 0;
        if (r == MON_LOGIN_CHECK) {
            l->event = MON_TAD_EV_CHECK;
            return 1;
        }
        const char *why = "";
        return mon_tad_link_want_input(l, &why);
    }
    l->rfi_out = false;
    for (size_t i = 0; i < count && (b[i] & 0x7Fu) != 0x0Du; i++) {
        const uint8_t c = (uint8_t)(b[i] & 0x7Fu);
        if (c == 0x7Fu || c == 0x01u) {
            if (l->part_n == 0u)
                return fail(l, c == 0x7Fu ? "DEL on an empty line: not measured" : "CTRL-A on an empty line: not measured");
            l->part_n--;
            text_byte(l, '^');
        } else if (c == 0x08u) {
            if (!l->prev_set || l->part_n >= l->prev_n)
                return fail(l, "BS with nothing left to copy from the previous line: not measured (BEL on the console)");
            while (l->part_n < l->prev_n) {
                const uint8_t k = l->prev[l->part_n];
                l->part[l->part_n++] = k;
                text_byte(l, k);
            }
        } else {
            if (l->part_n + 1u >= sizeof l->part) return fail(l, "a line longer than one letter: not measured");
            /* Parity bit 7 as the partner sent it (libxmsg: even parity); the session's console strips it. */
            l->part[l->part_n++] = b[i];
        }
        if (l->stop) return 0;
    }
    if (!line_end) {
        const char *why = "";
        return mon_tad_link_want_input(l, &why);
    }
    /* Logged in: the line is for the session's read; it is also the line the next BS copies from. */
    memcpy(l->in, l->part, l->part_n);
    l->in[l->part_n] = b[count - 1u];
    __atomic_store_n(&l->in_at, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&l->in_n, l->part_n + 1u, __ATOMIC_RELEASE);
    mon_wait_wake(); /* the program waiting on the console (wait_any, wait_more_until) */
    for (size_t i = 0; i < l->part_n; i++) l->prev[i] = (uint8_t)(l->part[i] & 0x7Fu);
    l->prev_n = l->part_n;
    l->prev_set = true;
    l->part_n = 0u;
    l->event = MON_TAD_EV_INPUT;
    return 1;
}

/* The partner's 7ESCA (MP 329, ESCDIS 602; section 2 and 4). */
static int partner_escape(MonTadLink *l) {
    if (l->wait_reco) return fail(l, "7ESCA while a 7RECO is awaited: not measured");
    if (l->escape_off) {
        /* Section 4: escape off (7CESC 00 in force) - 7EDRS, nothing else. */
        return send_short(l, MON_TAD_EDRS);
    }
    const bool logged_in = (l->tad->flagb & MON_TAD_FLAGB_LOGGED_IN) != 0u;
    if (!logged_in) {
        const char *why = "";
        const int e = mon_tad_escape(l->tad, &why);
        if (e == MON_TAD_UNAVAILABLE)
            return fail(l, "7ESCA with UNAFL set: what the driver sends the partner (SYSTEM UNAVAILABLE) is not "
                           "measured on the wire");
        if (e != MON_TAD_ENTER) return fail(l, why);
        l->escape_kind = 1u;
        l->wait_reco = 2u; /* section 2: two 7RESE at ENTER */
    } else {
        if (l->session == NULL || l->session->logging_in) return fail(l, "7ESCA in this state: not measured");
        l->escape_kind = 2u;
        l->wait_reco = 1u; /* section 4: one 7RESE in a program */
    }
    l->rfi_out = false;
    l->in_n = l->in_at = 0u;
    if (!send_short(l, MON_TAD_ESRS)) return 0;
    if (l->escape_kind == 2u && l->cur_n != 0u) {
        /* Text of the program not sent yet: it goes with the 7RESE at the end of its letter, after the
         * 7ESRS (run tl4: `00 00 00 4E 01 4A` 74 X `16 00`). 7RESE was at an even place there; at an
         * odd one whether a 00 comes first was not seen (open_message stops). */
        if (!open_message(l, MON_TAD_RESE, 0u, AT_EVEN_SEEN)) return 0;
        return end_letter(l);
    }
    return send_short(l, MON_TAD_RESE);
}

static int partner_reco(MonTadLink *l) {
    if (l->wait_reco == 0u) return fail(l, "7RECO with no 7RESE out: not measured");
    if (--l->wait_reco > 0u) return send_short(l, MON_TAD_RESE);
    l->event = l->escape_kind == 1u ? MON_TAD_EV_ENTER : MON_TAD_EV_ESCAPE_PROGRAM;
    if (l->escape_kind == 2u) {
        /* G14: a program waiting in a read on this console must not block again once the host stops it. */
        __atomic_store_n(&l->escape_break, true, __ATOMIC_RELEASE);
        mon_wait_wake();
    }
    return 1;
}

int mon_tad_link_partner(MonTadLink *l, const uint8_t *msg, size_t n, const char **why) {
    l->event = MON_TAD_EV_NONE;
    if (l->stop) {
        *why = l->stop;
        return 0;
    }
    if (n < 4u || msg[0] != 0u || msg[1] != 0u || (size_t)((msg[2] << 8) | msg[3]) + 4u != n) {
        (void)fail(l, "a letter from the partner whose head is not `00 00 <length>`: not measured");
        *why = l->stop;
        return 0;
    }
    int ok = 1;
    size_t i = 4u;
    while (ok && i < n) {
        const uint8_t type = msg[i];
        if (type == 0u) { /* fill */
            i++;
            continue;
        }
        if (i + 2u > n || i + 2u + msg[i + 1u] > n) {
            ok = fail(l, "a message from the partner longer than its letter");
            break;
        }
        const uint8_t count = msg[i + 1u];
        const uint8_t *d = &msg[i + 2u];
        switch (type) {
        case MON_TAD_BDAT: ok = partner_text(l, d, count); break;
        case MON_TAD_ESCA: ok = count == 0u ? partner_escape(l) : fail(l, "7ESCA with data"); break;
        case MON_TAD_RECO: ok = count == 0u ? partner_reco(l) : fail(l, "7RECO with data"); break;
        case MON_TAD_CERS:
            if (count != 0u || !l->wait_cers) {
                ok = fail(l, "7CERS with no 7CESC out: not measured");
                break;
            }
            l->wait_cers = false;
            ok = pump(l);
            break;
        case MON_TAD_DUMM:
            /* Section 4 and 5: the partner sent 7DUMM after 7EDRS and after the last 7CESC; nothing came
             * back. A 7CERS still awaited stays awaited. */
            ok = count == 0u ? 1 : fail(l, "7DUMM with data");
            break;
        case MON_TAD_DCON:
            if (count != 0u) {
                ok = fail(l, "7DCON with data");
                break;
            }
            mon_tad_disconnected(l->tad);
            l->event = MON_TAD_EV_DISCONNECTED;
            break;
        case MON_TAD_TMOD:
            if (count != 1u) ok = fail(l, "7TMOD with other than one byte: not measured");
            else l->tmod = d[0];
            break;
        case MON_TAD_TTYP:
            if (count != 2u) ok = fail(l, "7TTYP with other than one word: not measured");
            else l->ttyp = (uint16_t)((d[0] << 8) | d[1]);
            break;
        case MON_TAD_DESC:
            if (count != 1u) ok = fail(l, "7DESC with other than one byte: not measured");
            else l->desc = d[0];
            break;
        case MON_TAD_OPSV:
            if (count != 3u) ok = fail(l, "7OPSV with other than three bytes: not measured");
            else memcpy(l->opsv, d, 3u);
            break;
        case MON_TAD_NWRE:
            ok = fail(l, "7NWRE (26h) from the partner: not measured on the wire");
            break;
        default:
            ok = fail(l, "a message type from the partner that was not measured");
            break;
        }
        i += 2u + count;
    }
    if (!ok || l->stop) {
        *why = l->stop;
        return 0;
    }
    return 1;
}
