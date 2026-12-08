/*
 * mon_tadadm.c - TADADM's messages and its @TADADM line (mon_tadadm.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_tadadm.h"

#include <stdio.h>
#include <string.h>

const char *const mon_tadadm_not_started[2] = {"---- NOT POSSIBLE ---", "TADADM has not been started."};

/* The 7CORQ element (06 00) that a connect request starts with, TADADM's test at 114125-114127 (L). */
#define TAD_7CORQ 0x06u
/* 7BADT (1Ch): one byte, the wanted terminal type (carve, FindFreeTadOfType). */
#define TAD_7BADT 0x1Cu
/* The length of the full form (7LUN and 7PASS), TADADM's test against 22B at 114163 (L). */
#define TAD_FULL_FORM 022u
/* A TAD of this type is given for any wanted type (carve, FindFreeTadOfType). */
#define TAD_ANY_TYPE 0xFFu

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

void mon_tadadm_start(MonTadadm *t) {
    t->running = true;
}

void mon_tadadm_stop(MonTadadm *t) {
    t->running = false;
}

int mon_tadadm_connect_letter(const MonTadadm *t, const uint8_t *letter, size_t n,
                              uint8_t out[MON_TADADM_COUNT_ANSWER], const char **why) {
    if (!t->running) {
        *why = "TADADM: a connect letter while TADADM is stopped: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    if (n < 2u || be16(letter) != 0x0041u) {
        *why = "TADADM: a routed letter whose first word is not 0041h: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    return mon_tadadm_remote_letter(t, out, why);
}

int mon_tadadm_remote_letter(const MonTadadm *t, uint8_t out[MON_TADADM_COUNT_ANSWER], const char **why) {
    if (!t->running) {
        *why = "TADADM: a connect letter while TADADM is stopped: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    const MonSystem *sys = mon_system();
    uint32_t busy = 0u;
    uint32_t free_n = 0u;
    for (size_t i = 0; i < sys->tad_count; i++) {
        if (sys->tads[i].portno != 0u) busy++;
        else free_n++;
    }
    /* `00 41 | 00 08 | 01 02 busy | 02 02 free` (section 6 step 4). */
    put16(&out[0], 0x0041u);
    put16(&out[2], 8u);
    out[4] = 0x01u;
    out[5] = 0x02u;
    put16(&out[6], busy);
    out[8] = 0x02u;
    out[9] = 0x02u;
    put16(&out[10], free_n);
    return MON_TADADM_OK;
}

/* FindFreeTadOfType: round-robin from TADADM's place, TADTYP equal to the wanted type or FFh, PORTNO 0. */
static MonTad *find_free_tad(uint8_t type) {
    MonSystem *sys = mon_system();
    for (size_t k = 0; k < sys->tad_count; k++) {
        const size_t i = (sys->tad_next + k) % sys->tad_count;
        MonTad *tad = &sys->tads[i];
        if (tad->portno == 0u && (tad->tadtyp == type || tad->tadtyp == TAD_ANY_TYPE)) {
            sys->tad_next = (uint16_t)((i + 1u) % sys->tad_count);
            return tad;
        }
    }
    return NULL;
}

int mon_tadadm_connect_request(MonTadadm *t, const uint8_t *msg, size_t n, const MonTadadmPorts *p,
                               uint8_t out[MON_TADADM_CONNECT_ANSWER], MonTad **bound, const char **why) {
    if (!t->running) {
        *why = "TADADM: a connect request while TADADM is stopped: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    if (n < 6u || (size_t)be16(&msg[2]) + 4u != n) {
        *why = "TADADM: a connect request whose length word does not match: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    if (msg[4] != TAD_7CORQ || msg[5] != 0u) {
        *why = "TADADM: a direct message that is not a 7CORQ (carve block 0x95D9): not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    if (be16(&msg[2]) == TAD_FULL_FORM) {
        *why = "TADADM: the full connect request (7LUN, 7PASS): not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    /* The short form as CONNECT-TO E02 sent it: 06 00 | 1B 00 | 1C 01 type | FF 00. */
    static const uint8_t k_short[] = {0x06, 0x00, 0x1B, 0x00, TAD_7BADT, 0x01};
    if (n != 13u || memcmp(&msg[4], k_short, sizeof k_short) != 0 || msg[11] != 0xFFu || msg[12] != 0u) {
        *why = "TADADM: a short connect request not of the measured shape: not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    MonTad *tad = find_free_tad(msg[10]);
    if (!tad) {
        *why = "TADADM: no free TAD of the wanted type (refusal code 2 in the carve): not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    mon_tad_bind(tad, p->tad_port, p->partner_system, p->partner_magic, p->partner_port);
    /* The 28 bytes of section 6 step 6: 7CORS (07, five bytes: 00, system, port magic), the 1F element
     * `03 4C 00 00` (meaning not known; the same bytes stand in TADADM's template at 0x95C7), a fill
     * byte, 7LUN (0B) the TAD's number, element 15h FBSIZ, FF 00. */
    static const uint8_t k_answer[MON_TADADM_CONNECT_ANSWER] = {
        0x00, 0x00, 0x00, 0x18, 0x00, 0x07, 0x05, 0x00, 0, 0, 0, 0, 0x1F, 0x03,
        0x4C, 0x00, 0x00, 0x00, 0x0B, 0x02, 0, 0, 0x15, 0x02, 0, 0, 0xFF, 0x00};
    memcpy(out, k_answer, sizeof k_answer);
    put16(&out[8], p->tad_magic >> 16);
    put16(&out[10], p->tad_magic & 0xFFFFu);
    put16(&out[20], tad->lu);
    put16(&out[24], tad->fbsiz);
    *bound = tad;
    return MON_TADADM_OK;
}

void mon_tadadm_header(uint8_t type, uint8_t out[MON_TADADM_HEADER]) {
    out[0] = 0u;
    out[1] = 0u;
    out[2] = 0u;
    out[3] = 2u;
    out[4] = type;
    out[5] = 0u;
}

/* A text element up to its ' (the SINTRAN string end), the rest of the element is fill. */
static int take_name(const uint8_t *p, size_t len, char *dst, size_t max) {
    size_t i = 0;
    while (i < len && p[i] != '\'') i++;
    if (i == len || i >= max) return -1;
    memcpy(dst, p, i);
    dst[i] = '\0';
    return 0;
}

int mon_tadadm_user_record(MonTad *tad, const uint8_t *msg, size_t n, const char **why) {
    *why = "TADADM: a 28h record not of the measured shape: not measured (BUGS.md M80)";
    if (n < 8u || (size_t)be16(&msg[2]) + 4u != n || msg[4] != 0x28u || msg[5] != 0u) return MON_TADADM_STOP;
    size_t i = 6u;
    char system[sizeof tad->system];
    char user[sizeof tad->user];
    uint16_t termno = 0u;
    int seen = 0;
    while (i + 2u <= n) {
        const uint8_t type = msg[i];
        const size_t len = msg[i + 1u];
        if (type == 0xFFu && len == 0u && i + 2u == n) {
            if (seen != 7) return MON_TADADM_STOP;
            strcpy(tad->system, system);
            strcpy(tad->user, user);
            tad->termno = termno;
            return MON_TADADM_OK;
        }
        if (type == 0u && seen != 0) { /* a fill byte after an odd-length element (as in 7CORS) */
            i++;
            continue;
        }
        if (i + 2u + len > n) return MON_TADADM_STOP;
        const uint8_t *d = &msg[i + 2u];
        if (type == 0x0Au) {
            if (take_name(d, len, system, sizeof system) != 0) return MON_TADADM_STOP;
            seen |= 1;
        } else if (type == 0x0Bu && len == 2u) {
            termno = be16(d);
            seen |= 2;
        } else if (type == 0x10u) {
            if (take_name(d, len, user, sizeof user) != 0) return MON_TADADM_STOP;
            seen |= 4;
        } else {
            return MON_TADADM_STOP;
        }
        i += 2u + len;
    }
    return MON_TADADM_STOP;
}

int mon_tad_partner_message(MonTad *tad, const uint8_t *msg, size_t n, const char **why) {
    static const uint8_t k_disconn[] = {0x00, 0x00, 0x00, 0x02, 0x09, 0x00};
    if (n == sizeof k_disconn && memcmp(msg, k_disconn, n) == 0) {
        mon_tad_disconnected(tad);
        return MON_TADADM_OK;
    }
    *why = "TAD driver: a partner message other than DISCONN: this record-level step takes DISCONN only; the "
           "driver's letters are mon_tad_driver.h (BUGS.md M80)";
    return MON_TADADM_STOP;
}

/* The background program's name from its RT description address (MonSystem's BAKnn list). */
static const char *background_name(uint16_t address) {
    const MonSystem *sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        if (sys->background_rt[i].address == address) return sys->background_rt[i].name;
    }
    return NULL;
}

int mon_tadadm_list_line(const MonTad *tad, char *line, size_t max, const char **why) {
    const char *bak = background_name(tad->dbprog);
    if (tad->portno == 0u || !bak || tad->user[0] == '\0') {
        *why = "@TADADM: a line for a TAD that is free, has no background program or no user: not measured "
               "(BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    if (tad->partner_system != mon_system()->xmsg_system_number) {
        *why = "@TADADM: a partner on another system (SYSTEM column): not measured (BUGS.md M80)";
        return MON_TADADM_STOP;
    }
    /* Columns counted from the measured line; PORTNO is printed in decimal (13B as 11). */
    const int w = snprintf(line, max, "%u/%3u  %s Enab%8u -%7u%7u %-17s<local>", (unsigned)tad->lu,
                           (unsigned)tad->tadtyp, bak, (unsigned)tad->portno, (unsigned)tad->partner_port,
                           (unsigned)tad->termno, tad->user);
    if (w < 0 || (size_t)w >= max) {
        *why = "@TADADM: the line does not fit";
        return MON_TADADM_STOP;
    }
    return MON_TADADM_OK;
}
