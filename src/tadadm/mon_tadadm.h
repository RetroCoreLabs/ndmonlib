/*
 * mon_tadadm.h - TADADM, SINTRAN III's TAD administrator (an RT program, version L revision 00 on
 * the lane-2 pack), copied from what it did on lane 2 (nd-lang docs/measurements/
 * tad-login-lane2-2026-12-07.md sections 2, 4 to 7) and what was read of it (NDInsight
 * SINTRAN/TAD/TADADM-CARVE.md section 5a).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * This part makes and reads TADADM's messages and changes the TAD records (mon_tad.h). Running it
 * on the XMSG kernel - opening and naming the *TADADM port, receiving through XROUT, XFP2M and XFM2P
 * - is mon_tadadm_service.h's (BUGS.md M80). Every case that was not measured returns MON_TADADM_STOP with a
 * text naming it; nothing is guessed.
 */
#ifndef MON_TADADM_H
#define MON_TADADM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mon_tad.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MON_TADADM_OK = 0,
    MON_TADADM_STOP = -1 /* not measured: why names the case */
};

/* Message lengths, measured. */
#define MON_TADADM_COUNT_ANSWER 12u   /* the answer to the routed connect letter */
#define MON_TADADM_CONNECT_ANSWER 28u /* the answer to a granted connect request */
#define MON_TADADM_HEADER 6u          /* the header-only FCh / FDh messages */

/* Types of TADADM's header-only messages to the partner (section 5). */
#define MON_TADADM_TYPE_LOGGED_IN 0xFCu /* after the log-in; the partner answers with the 28h record */
#define MON_TADADM_TYPE_ESCAPE 0xFDu    /* after ESCAPE and after the log-out */

/** TADADM's own state. running: its word 110424 on lane 2 (1 from START-TADADM to STOP-TADADM;
 *  its name is not known). */
typedef struct MonTadadm {
    bool running;
} MonTadadm;

/** @brief START-TADADM: running. The start-up's XMSG calls (XFPRV, XFOPN, naming *TADADM) and the
 *         TAD table it builds through LOGPH: mon_tadadm_service_start; the table is MonSystem's TADs. */
void mon_tadadm_start(MonTadadm *t);
/** @brief STOP-TADADM: running cleared (110424 back to 0). On lane 2 TADADM then closed its port
 *         and went on looping without ending; the host closes the port. */
void mon_tadadm_stop(MonTadadm *t);

/** @brief The connect letter XROUT forwards (message type 2, routed): the free/busy count,
 *         `00 41 00 08 01 02 <busy> 02 02 <free>`, measured with busy 0 and free 10. Busy = TADs whose
 *         PORTNO is not 0 (the carve's count). Only a letter whose first word is 0041h was measured.
 *  @param letter The letter's bytes. @param n Its length. @param out The answer, 12 bytes.
 *  @param why Set at MON_TADADM_STOP. */
int mon_tadadm_connect_letter(const MonTadadm *t, const uint8_t *letter, size_t n,
                              uint8_t out[MON_TADADM_COUNT_ANSWER], const char **why);

/** @brief The connect letter from a program on another system: the same 12-byte free/busy answer,
 *         but the letter is not read. Measured on lane 2 (nd-lang
 *         docs/measurements/connect-to-remote-lane2-2026-12-08.md section 5 frame 3): TADADM on B got
 *         XFRCV T 2 X 21, XFMST named 100:0571 (the program on A), and with no XFREA it wrote
 *         `00 41 00 08 01 02 00 00 02 02 00 0A` (XFWRI 010007B) and sent it with XFSND 000014B to
 *         the program. That TADADM tells the two cases apart by the sender's system is how this
 *         code does it; TADADM's own test was not read.
 *  @param out The answer, 12 bytes. @param why Set at MON_TADADM_STOP. */
int mon_tadadm_remote_letter(const MonTadadm *t, uint8_t out[MON_TADADM_COUNT_ANSWER], const char **why);

/** The ports and magic numbers TADADM's connect needs from the XMSG kernel. */
typedef struct MonTadadmPorts {
    uint16_t tad_port;       /* the TAD's port (13B on lane 2, both connections) */
    uint32_t tad_magic;      /* XFP2M of it: system in the high word (7CORS gives both) */
    uint16_t partner_system; /* the sender of the request */
    uint32_t partner_magic;
    uint16_t partner_port;   /* XFM2P of the partner's magic number */
} MonTadadmPorts;

/** @brief The connect request (7CORQ), short form `00 00 00 09 06 00 1B 00 1C 01 <type> FF 00`: a
 *         free TAD of the wanted terminal type (7BADT; or a TAD of type FFh) chosen round-robin from
 *         after the last one given (FindFreeTadOfType), bound (mon_tad_bind), and the 28-byte answer
 *         `00 00 00 18 00 07 05 00 <system> <port> 1F 03 4C 00 00 00 0B 02 <lu> 15 02 <FBSIZ> FF 00`.
 *         The full 18-byte form (7LUN, 7PASS), a request that is not a 7CORQ and every refusal code
 *         were read in the carve but not measured: they stop.
 *  @param bound Set to the TAD given. */
int mon_tadadm_connect_request(MonTadadm *t, const uint8_t *msg, size_t n, const MonTadadmPorts *p,
                               uint8_t out[MON_TADADM_CONNECT_ANSWER], MonTad **bound, const char **why);

/** @brief A header-only message to the partner, `00 00 00 02 <type> 00` (FCh, FDh). */
void mon_tadadm_header(uint8_t type, uint8_t out[MON_TADADM_HEADER]);

/** @brief The partner's 28h record after FCh: elements 28h, 0Ah (system name, ends in '), 0Bh
 *         (7LUN: the partner's terminal), 10h (user name, ends in '), FFh. Stored in the TAD for
 *         @TADADM. */
int mon_tadadm_user_record(MonTad *tad, const uint8_t *msg, size_t n, const char **why);

/** @brief A message on a TAD's port from its partner. Only DISCONN (`00 00 00 02 09 00`) is handled
 *         (mon_tad_disconnected); the data letters and the other types of section 5 stop (M80). */
int mon_tad_partner_message(MonTad *tad, const uint8_t *msg, size_t n, const char **why);

/** @brief One line of @TADADM for a bound TAD, as measured:
 *         `769/  0  BAK03 Enab      11 -     10      1 SYSTEM           <local>`. The heading, a free
 *         TAD's line, a disabled TAD and a partner on another system were not measured and stop.
 *  @param line The text, no line end. */
int mon_tadadm_list_line(const MonTad *tad, char *line, size_t max, const char **why);

/** @brief @TADADM when TADADM is not running: the two lines lane 2 printed, without line ends
 *         (which bytes end them was not measured, M80). */
extern const char *const mon_tadadm_not_started[2];

#ifdef __cplusplus
}
#endif

#endif /* MON_TADADM_H */
