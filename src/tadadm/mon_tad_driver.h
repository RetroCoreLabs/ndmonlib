/*
 * mon_tad_driver.h - the messages SINTRAN III's TAD driver exchanges with the partner of a TAD over the
 * TAD's XMSG port, as measured on lane 2 over an HDLC link (nd-lang
 * docs/measurements/tad-driver-wire-2026-12-07.md; NPL MP-P2-TAD.NPL, the input side, and RP-P2-TAD.NPL,
 * the output side). BUGS.md M80.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * One MonTadLink per bound TAD. The session that runs on the TAD gets the link's ConsoleIO and its
 * MonTerminalLink (mon_session.h): what the session writes goes out as data letters, a 4-byte head
 * `00 00 <length:2>` and then messages `type, count, count bytes`, a lone 00 before a message being
 * fill. Input comes from the partner's 7BDAT, one per line, after a 7RFI was sent - and a 7RFI is sent
 * when a read finds nothing (SNDRFI from BDGET, BB4INW and BB8INP, RP-P2-TAD.NPL).
 *
 * Every case that was not measured stops: the link keeps the text naming it (MonTadLink.stop).
 * All calls on the thread that owns the SINTRAN state and the XMSG kernel.
 */
#ifndef MON_TAD_DRIVER_H
#define MON_TAD_DRIVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mon_login.h"
#include "mon_session.h"
#include "mon_xmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The message types (section 6; symbol values from SYMBOL-1-LIST, octal there). */
#define MON_TAD_BDAT 0x01u /* 7BDAT: text, both ways */
#define MON_TAD_RFI 0x02u  /* 7RFI: the host wants input */
#define MON_TAD_ECKM 0x03u /* 7ECKM: echo strategy */
#define MON_TAD_BMMX 0x04u /* 7BMMX: break strategy and BRKMAX */
#define MON_TAD_ESCA 0x08u /* 7ESCA: ESCAPE from the partner */
#define MON_TAD_DCON 0x09u /* 7DCON: the partner disconnects */
#define MON_TAD_TMOD 0x0Cu /* 7TMOD */
#define MON_TAD_TTYP 0x0Du /* 7TTYP */
#define MON_TAD_CESC 0x0Eu /* 7CESC: escape on (01) or off (00) */
#define MON_TAD_DESC 0x0Fu /* 7DESC: the escape character */
#define MON_TAD_SYCN 0x13u /* 7SYCN: a data word */
#define MON_TAD_RESE 0x16u /* 7RESE: reset, waits for 7RECO */
#define MON_TAD_RECO 0x17u /* 7RECO */
#define MON_TAD_DUMM 0x18u /* 7DUMM */
#define MON_TAD_OPSV 0x1Fu /* 7OPSV */
#define MON_TAD_ESRS 0x20u /* 7ESRS: escape response */
#define MON_TAD_CERS 0x21u /* 7CERS: the answer to 7CESC */
#define MON_TAD_NWRE 0x26u /* 7NWRE: not measured on the wire */
#define MON_TAD_EDRS 0x29u /* 7EDRS: escape response, escape disabled */

/* The largest letter: 7FBSI of the 7CORS is 0108h (264). A program writing in a loop filled its first
 * data letter to exactly 264 bytes (nd-lang docs/measurements/tad-output-loop-lane2-2026-12-13.md, run
 * tl4); a message that does not fit still stops. */
#define MON_TAD_LETTER_MAX 264u
/* Letters waiting for a 7CERS (the most measured at once: two). */
#define MON_TAD_QUEUE 4u
/* Links at once (lane 2 has 10 TADs). */
#define MON_TAD_LINKS 16u

/* What the host is to do after mon_tad_link_partner (MonTadLink.event). */
enum {
    MON_TAD_EV_NONE = 0,
    MON_TAD_EV_ENTER = 1,          /* the ESCAPE at ENTER is done: the host gives the session and log-in
                                      record (mon_tad_link_enter) */
    MON_TAD_EV_CHECK = 2,          /* name and password are in: check, then mon_tadadm_service_login_done */
    MON_TAD_EV_INPUT = 3,          /* a line is there for the session's read */
    MON_TAD_EV_ESCAPE_PROGRAM = 4, /* ESCAPE in a program, 7RESE answered: the host stops the program and
                                      prints its prompt (section 4: CR LF, 7SYCN 000Ah, the prompt, 7RFI) */
    MON_TAD_EV_DISCONNECTED = 5    /* 7DCON: the TAD is free (the host ends the session) */
};

typedef struct MonTadLink {
    bool used;
    MonTad *tad;
    MonXmsg *k;
    uint32_t task;
    MonSession *session; /* NULL until the ESCAPE at ENTER */
    MonLogIn *login;
    MonTerminalLink term;
    ConsoleIO console;
    /* The letter being made: cur_n 0 = none; bdat the offset of the open 7BDAT, 0 = none. */
    uint8_t cur[MON_TAD_LETTER_MAX];
    size_t cur_n;
    size_t bdat;
    bool cur_cesc; /* the letter ends with a 7CESC */
    /* Letters made while a 7CERS is awaited (RP 911 CCESC waits for it). */
    uint8_t queue[MON_TAD_QUEUE][MON_TAD_LETTER_MAX];
    size_t queue_n[MON_TAD_QUEUE];
    bool queue_cesc[MON_TAD_QUEUE];
    size_t queued;
    bool wait_cers;
    uint8_t wait_reco;   /* 7RESE sent, 7RECO awaited (RP 558 SNDWT) */
    uint8_t escape_kind; /* 1 at ENTER (two 7RESE), 2 in a program (one) */
    bool escape_off;     /* 7CESC 00 is in force: ESCAPE gets 7EDRS */
    bool escape_break;   /* ESCAPE in a program done (7RECO): the program's console waits end with -1 until the
                          * next 7RFI (G14; the host stops the program at MON_TAD_EV_ESCAPE_PROGRAM) */
    uint8_t echo;        /* the last 7ECKM strategy sent */
    bool rfi_out;        /* a 7RFI was sent and no 7BDAT came yet */
    /* The partner's line, read by the session (console read_char). */
    uint8_t in[MON_TAD_LETTER_MAX];
    size_t in_n, in_at;
    /* The line being typed (keys without CR yet, after DEL, CTRL-A and BS) and the last line read,
     * which BS copies from; 7-bit (nd-lang tad-del-keys-2026-12-07.md section 6). */
    uint8_t part[MON_TAD_LETTER_MAX];
    size_t part_n;
    uint8_t prev[MON_TAD_LETTER_MAX];
    size_t prev_n;
    bool prev_set;
    /* The partner's terminal set-up chain (section 1): kept; their meaning is NOT VALIDATED. */
    uint8_t tmod, desc;
    uint16_t ttyp;
    uint8_t opsv[3];
    int event;
    const char *stop;
    char stop_text[200];
} MonTadLink;

/** @brief The link of a TAD just bound (its port is open). @return NULL: no link free (stops). */
MonTadLink *mon_tad_link_open(MonTadLink *pool, size_t n, MonTad *tad, MonXmsg *k, uint32_t task);
/** @brief The link of this TAD. @return NULL: none. */
MonTadLink *mon_tad_link_find(MonTadLink *pool, size_t n, const MonTad *tad);
/** @brief The TAD is free again (7DCON): the session loses console and link. */
void mon_tad_link_close(MonTadLink *l);

/** @brief One letter from the partner on the TAD's port. Sets l->event.
 *  @return 1, or 0 when it stopped (l->stop and *why name the case). */
int mon_tad_link_partner(MonTadLink *l, const uint8_t *msg, size_t n, const char **why);

/** @brief The session of the TAD at ENTER (after MON_TAD_EV_ENTER and mon_tad_escape): it gets the link's
 *         console and terminal link, then the driver's messages at ENTER (7BMMX 01 0000, 7ECKM 01), the
 *         log-in's banner (mon_login_begin) and 7RFI, as section 2.
 *  @return 1, or 0 when it stopped. */
int mon_tad_link_enter(MonTadLink *l, MonSession *session, MonLogIn *login, const char **why);

/** @brief A read on the session found nothing: 7RFI, if none is out (SNDRFI). @return 1, or 0 stopped. */
int mon_tad_link_want_input(MonTadLink *l, const char **why);

#ifdef __cplusplus
}
#endif

#endif /* MON_TAD_DRIVER_H */
