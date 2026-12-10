/*
 * mon_tad.c - the TAD records, UNAFL, and the measured steps of SINTRAN III's TAD driver (mon_tad.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_tad.h"

#include <string.h>

/* FBSIZ of every TAD on lane 2 in every step (input datafield -13B). */
#define TAD_FBSIZ 0410u
/* BSTATE at the ENTER prompt and logged in (input datafield 22B, columns D and E). */
#define TAD_BSTATE_ENTER 011u
#define TAD_BSTATE_IN 01u
/* DFLAG from ESCAPE to log-out (input datafield -12B, columns D and E). */
#define TAD_DFLAG_ESCAPED 040u

void mon_tad_table_build_in(MonSystem *sys) {
    memset(sys->tads, 0, sizeof sys->tads);
    sys->tad_count = 0u;
    sys->tad_next = 0u;
    for (size_t i = 0; i < sys->terminal_count && sys->tad_count < MON_TAD_MAX; i++) {
        const uint16_t n = sys->terminals[i];
        if (n < MON_TAD_FIRST || n >= MON_TAD_FIRST + MON_TAD_MAX) continue;
        MonTad *t = &sys->tads[sys->tad_count++];
        t->lu = n;
        t->fbsiz = TAD_FBSIZ;
    }
}

void mon_tad_table_build(void) {
    mon_tad_table_build_in(mon_system());
}

MonTad *mon_tad_find(uint16_t lu) {
    MonSystem *sys = mon_system();
    for (size_t i = 0; i < sys->tad_count; i++) {
        if (sys->tads[i].lu == lu) return &sys->tads[i];
    }
    return NULL;
}

void mon_system_set_unavailable(bool unavailable) {
    mon_system()->unafl = unavailable ? 1u : 0u;
}

bool mon_system_unavailable(void) {
    return mon_system()->unafl != 0u;
}

bool mon_escape_refused(uint16_t terminal_no) {
    return mon_system()->unafl != 0u && terminal_no != 1u;
}

void mon_tad_bind(MonTad *tad, uint16_t port, uint16_t system, uint32_t magic, uint16_t partner_port) {
    tad->portno = port;
    tad->flagb = (uint16_t)((tad->flagb | MON_TAD_FLAGB_BOUND) & ~MON_TAD_FLAGB_DISCONNECTED);
    tad->partner_system = system;
    tad->partner_magic = magic;
    tad->partner_port = partner_port;
}

int mon_tad_escape(MonTad *tad, const char **why) {
    if (tad->portno == 0u) {
        *why = "ESCAPE on a TAD that is not bound to a port: not measured"; /* BUGS.md M80 */
        return MON_TAD_STOP;
    }
    if (tad->bstate != 0u) {
        *why = "ESCAPE on a TAD at the ENTER prompt or logged in: not measured"; /* BUGS.md M80 */
        return MON_TAD_STOP;
    }
    const uint16_t nn = mon_background_give(tad->lu);
    MonSystem *sys = mon_system();
    if (nn == 0u || nn > sys->background_rt_count) {
        *why = "ESCAPE on a TAD with no background program left: not measured"; /* BUGS.md M80 */
        return MON_TAD_STOP;
    }
    tad->dbprog = (uint16_t)sys->background_rt[nn - 1u].address;
    if (mon_escape_refused(tad->lu)) return MON_TAD_UNAVAILABLE;
    tad->dflag = TAD_DFLAG_ESCAPED;
    tad->bstate = TAD_BSTATE_ENTER;
    tad->flagb = (uint16_t)(tad->flagb | MON_TAD_FLAGB_LOGGED_IN);
    return MON_TAD_ENTER;
}

void mon_tad_logged_in(MonTad *tad) {
    tad->bstate = TAD_BSTATE_IN;
}

void mon_tad_logged_out(MonTad *tad) {
    tad->bstate = 0u;
    tad->dflag = 0u;
    tad->flagb = (uint16_t)(tad->flagb & ~MON_TAD_FLAGB_LOGGED_IN);
}

void mon_tad_disconnected(MonTad *tad) {
    tad->portno = 0u;
    tad->flagb = (uint16_t)(tad->flagb | MON_TAD_FLAGB_DISCONNECTED);
}
