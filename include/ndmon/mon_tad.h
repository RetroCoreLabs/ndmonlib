/*
 * mon_tad.h - SINTRAN III's side of a TAD (a terminal reached over XMSG): the TAD records in
 * MonSystem, the system-unavailable switch, and the steps of the TAD driver that were measured on
 * lane 2 (nd-lang docs/measurements/tad-login-lane2-2026-12-07.md, SINTRAN III VSX/500 L on nd100x).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The TAD driver itself runs on level 10 in SINTRAN III (NPL MP-P2-TAD.NPL: INIBDR, INISND, BDRINP,
 * STOTAD, BDDSCN). Its own XMSG calls are not in the guest trace, so only the datafield words it
 * leaves behind are copied here, step by step (section 3 of the measurement). What it sends between
 * the steps, measured on the wire, is src/tadadm/mon_tad_driver.h: BUGS.md M80.
 *
 * All calls on the thread that owns the SINTRAN state.
 */
#ifndef MON_TAD_H
#define MON_TAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mon_session.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The bits of FLAGB seen to change (measured; names beyond the field name not known). */
#define MON_TAD_FLAGB_LOGGED_IN 0000002u    /* from the accepted ESCAPE to the log-out */
#define MON_TAD_FLAGB_BOUND 0000040u        /* set by the bind, kept after the disconnect */
#define MON_TAD_FLAGB_DISCONNECTED 0100000u /* set by the disconnect */

/* What one ESCAPE on a TAD did (mon_tad_escape). */
enum {
    MON_TAD_ENTER = 0,       /* the header and ENTER: the log-in starts (mon_login_begin) */
    MON_TAD_UNAVAILABLE = 1, /* "SYSTEM UNAVAILABLE": UNAFL is set */
    MON_TAD_STOP = -1        /* a case that was not measured; why names it */
};

/** @brief Makes the TAD records again from the terminal list (every number from 1400B up), as
 *         column A of the measurement: all fields 0 but FBSIZ 410B. Called by
 *         mon_system_set_terminals. */
void mon_tad_table_build(void);
/** @brief The same for a system record still being made (mon_system's first call). */
void mon_tad_table_build_in(MonSystem *sys);

/** @brief The TAD with this logical device number. @return NULL: no such TAD. */
MonTad *mon_tad_find(uint16_t lu);

/** @brief SET-UNAVAILABLE (true) and SET-AVAILABLE (false): UNAFL. SET-AVAILABLE changed exactly
 *         that word from 1 to 0 on lane 2. What the commands print: BUGS.md M80. */
void mon_system_set_unavailable(bool unavailable);
/** @brief UNAFL is set. */
bool mon_system_unavailable(void);
/** @brief The log-in test of RP-P2-MONCALLS.NPL line 2427 (`IF UNAFLAG><0 ... GO ESUNA`) as the
 *         manual gives it for the command (ND-60.128.5): refused on every terminal except 1.
 *  @param terminal_no The terminal's logical device number. */
bool mon_escape_refused(uint16_t terminal_no);

/** @brief The bind TADADM makes (its XFP2M with D = INIBD): PORTNO, FLAGB bit 5 set and bit 15
 *         cleared, the partner kept. Whether bit 15 is cleared by the bind or by the next ESCAPE was
 *         not told apart (columns C and D lie on both sides of both); here by the bind.
 *  @param tad The TAD. @param port Its XMSG port. @param system The partner's system number.
 *  @param magic The partner's port magic number. @param partner_port The port XFM2P gave for it. */
void mon_tad_bind(MonTad *tad, uint16_t port, uint16_t system, uint32_t magic, uint16_t partner_port);

/** @brief ESCAPE typed on a bound TAD: the background program is given (DBPROG, the terminal's own
 *         BAKnn or the lowest free one, as for every terminal), then either refused because of UNAFL
 *         (column C: nothing else changed) or accepted (column D: DFLAG 40B, BSTATE 11B, FLAGB bit 1).
 *  @param tad The TAD. @param why Set at MON_TAD_STOP. @return MON_TAD_ENTER, MON_TAD_UNAVAILABLE or
 *         MON_TAD_STOP (not bound, or ESCAPE while already in the ENTER or logged-in state, or no
 *         background program left: none of these were measured). */
int mon_tad_escape(MonTad *tad, const char **why);

/** @brief The log-in on the TAD went through: BSTATE 1 (column E). */
void mon_tad_logged_in(MonTad *tad);
/** @brief LOGOUT on the TAD: BSTATE 0, DFLAG 0, FLAGB bit 1 cleared (column F). */
void mon_tad_logged_out(MonTad *tad);
/** @brief DISCONN (type 09h) from the partner: PORTNO 0, FLAGB bit 15 set (columns C and G).
 *         DBPROG and the partner words stay, as measured. */
void mon_tad_disconnected(MonTad *tad);

#ifdef __cplusplus
}
#endif

#endif /* MON_TAD_H */
