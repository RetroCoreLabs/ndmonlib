/*
 * test_tadadm.c - the TAD records, UNAFL, the TAD driver steps and TADADM's messages against the
 * lane-2 measurement (nd-lang docs/measurements/tad-login-lane2-2026-12-07.md): the two connections
 * of that run, step by step, every byte TADADM sent compared with the trace, every datafield word
 * with the column of section 3.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_session.h"
#include "mon_tad.h"
#include "mon_tadadm.h"
#include "mon_xmsg.h"
#include "test_utils.h"

#include <stdio.h>
#include <string.h>

/* Lane 2: system 100 (144B), TAD port 13B with magic 05E2h, CONNECT-TO's port magic 2505B on port 10. */
static const MonTadadmPorts k_ports = {013u, (0144u << 16) | 0x05E2u, 0144u, (0144u << 16) | 02505u, 10u};

static void check_tad(const MonTad *t, uint16_t portno, uint16_t dflag, uint16_t flagb, uint16_t bstate,
                      uint16_t dbprog, const char *column) {
    char what[160];
    snprintf(what, sizeof what, "TAD %u column %s: PORTNO %o DFLAG %o FLAGB %o BSTATE %o DBPROG %o TINFO 0",
             (unsigned)t->lu, column, portno, dflag, flagb, bstate, dbprog);
    check(t->portno == portno && t->dflag == dflag && t->flagb == flagb && t->bstate == bstate &&
              t->dbprog == dbprog && t->tinfo == 0u,
          what);
}

int main(void) {
    char why[128];
    const char *stop = NULL;
    check(mon_system_set_terminals(NULL, 0u, why, sizeof why) == 0, "the lane-2 terminal list");
    mon_xmsg_system_set_number(0144u);
    check(mon_system()->tad_count == 10u, "ten TADs, as lane 2's generation");
    check(mon_tad_find(01400u) != NULL && mon_tad_find(01411u) != NULL && mon_tad_find(01412u) == NULL,
          "TADs 768 to 777");
    MonTad *t768 = mon_tad_find(01400u);
    MonTad *t769 = mon_tad_find(01401u);
    check(t768->fbsiz == 0410u && t768->tadtyp == 0u, "FBSIZ 410B, TADTYP 0");
    check_tad(t768, 0, 0, 0, 0, 0, "A");

    /* UNAFL: set after boot on lane 2; terminal 1 is never refused. */
    mon_system_set_unavailable(true);
    check(mon_escape_refused(01400u) && !mon_escape_refused(1u), "UNAFL refuses every terminal but 1");

    MonTadadm adm = {0};
    uint8_t out[32];
    static const uint8_t k_letter[] = {0x00, 0x41, 0x00, 0x11, 0xFF, 0x07, '*', 'T', 'A', 'D', 'A', 'D',
                                       'M',  0x00, 0xFE, 0x05, 'L',  'A',  'N', 'E', '2'};
    check(mon_tadadm_connect_letter(&adm, k_letter, sizeof k_letter, out, &stop) == MON_TADADM_STOP,
          "a letter before START-TADADM stops by name");
    mon_tadadm_start(&adm);
    check(adm.running, "START-TADADM: running (word 110424 = 1)");

    /* First connection: 768, system unavailable. */
    static const uint8_t k_count[] = {0x00, 0x41, 0x00, 0x08, 0x01, 0x02, 0x00, 0x00, 0x02, 0x02, 0x00, 0x0A};
    check(mon_tadadm_connect_letter(&adm, k_letter, sizeof k_letter, out, &stop) == MON_TADADM_OK &&
              memcmp(out, k_count, sizeof k_count) == 0,
          "connect letter: busy 0, free 10, the 12 measured bytes");
    memset(out, 0, sizeof out);
    check(mon_tadadm_remote_letter(&adm, out, &stop) == MON_TADADM_OK && memcmp(out, k_count, sizeof k_count) == 0,
          "connect letter from another system, not read: the same 12 bytes (lane 2 frame 3)");
    static const uint8_t k_request[] = {0x00, 0x00, 0x00, 0x09, 0x06, 0x00, 0x1B,
                                        0x00, 0x1C, 0x01, 0x00, 0xFF, 0x00};
    MonTad *bound = NULL;
    check(mon_tadadm_connect_request(&adm, k_request, sizeof k_request, &k_ports, out, &bound, &stop) ==
                  MON_TADADM_OK &&
              bound == t768,
          "first connect request binds 768");
    check_tad(t768, 013u, 0, 040u, 0, 0, "B");
    check(t768->partner_system == 0144u && (t768->partner_magic & 0xFFFFu) == 02505u,
          "PRTN1 144B, PRTN2 2505B");
    check(mon_tad_escape(t768, &stop) == MON_TAD_UNAVAILABLE, "ESCAPE: SYSTEM UNAVAILABLE");
    static const uint8_t k_disconn[] = {0x00, 0x00, 0x00, 0x02, 0x09, 0x00};
    check(mon_tad_partner_message(t768, k_disconn, sizeof k_disconn, &stop) == MON_TADADM_OK, "DISCONN");
    check_tad(t768, 0, 0, 0100040u, 0, 023365u, "C (DBPROG = BAK02)");

    /* SET-AVAILABLE, second connection: 769 (round-robin). */
    mon_system_set_unavailable(false);
    check(!mon_escape_refused(01401u), "SET-AVAILABLE: UNAFL 0");
    check(mon_tadadm_connect_request(&adm, k_request, sizeof k_request, &k_ports, out, &bound, &stop) ==
                  MON_TADADM_OK &&
              bound == t769,
          "second connect request binds 769, round-robin");
    static const uint8_t k_answer[] = {0x00, 0x00, 0x00, 0x18, 0x00, 0x07, 0x05, 0x00, 0x00, 0x64,
                                       0x05, 0xE2, 0x1F, 0x03, 0x4C, 0x00, 0x00, 0x00, 0x0B, 0x02,
                                       0x03, 0x01, 0x15, 0x02, 0x01, 0x08, 0xFF, 0x00};
    check(memcmp(out, k_answer, sizeof k_answer) == 0, "the 28-byte answer, as in the trace");
    static const uint8_t k_count_busy[] = {0x00, 0x41, 0x00, 0x08, 0x01, 0x02, 0x00, 0x01, 0x02, 0x02, 0x00, 0x09};
    check(mon_tadadm_connect_letter(&adm, k_letter, sizeof k_letter, out, &stop) == MON_TADADM_OK &&
              memcmp(out, k_count_busy, sizeof k_count_busy) == 0,
          "with 769 bound: busy 1, free 9 (the carve's count; not measured with a busy TAD)");
    check(mon_tad_escape(t769, &stop) == MON_TAD_ENTER, "ESCAPE: ENTER");
    check_tad(t769, 013u, 040u, 042u, 011u, 023413u, "D (DBPROG = BAK03)");
    mon_tad_logged_in(t769);
    check_tad(t769, 013u, 040u, 042u, 01u, 023413u, "E");
    mon_tadadm_header(MON_TADADM_TYPE_LOGGED_IN, out);
    static const uint8_t k_fc[] = {0x00, 0x00, 0x00, 0x02, 0xFC, 0x00};
    check(memcmp(out, k_fc, sizeof k_fc) == 0, "FCh after the log-in");

    /* The 28h record. Its full bytes are not in the measurement file (only the elements, 67 bytes);
     * this one has those elements, the names filled with zeros, and a fill byte after the odd one. */
    uint8_t rec[67] = {0x00, 0x00, 0x00, 0x3F, 0x28, 0x00, 0x0A, 0x21, 'L', 'A', 'N', 'E', '2', '\''};
    size_t i = 8u + 0x21u;
    rec[i++] = 0x00; /* fill */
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
    check(mon_tadadm_user_record(t769, rec, sizeof rec, &stop) == MON_TADADM_OK &&
              strcmp(t769->user, "SYSTEM") == 0 && strcmp(t769->system, "LANE2") == 0 && t769->termno == 1u,
          "28h record: user SYSTEM, system LANE2, TERMNO 1");
    char line[128];
    check(mon_tadadm_list_line(t769, line, sizeof line, &stop) == MON_TADADM_OK &&
              strcmp(line, "769/  0  BAK03 Enab      11 -     10      1 SYSTEM           <local>") == 0,
          "@TADADM line as measured");
    check(mon_tadadm_list_line(t768, line, sizeof line, &stop) == MON_TADADM_STOP,
          "@TADADM line of a free TAD stops by name");

    mon_tad_logged_out(t769);
    check_tad(t769, 013u, 0, 040u, 0, 023413u, "F");
    check(mon_tad_partner_message(t769, k_disconn, sizeof k_disconn, &stop) == MON_TADADM_OK, "DISCONN");
    check_tad(t769, 0, 0, 0100040u, 0, 023413u, "G");

    static const uint8_t k_full[] = {0x00, 0x00, 0x00, 0x12, 0x06, 0x00, 0x1B, 0x00, 0x1C, 0x01, 0x00,
                                     0x00, 0x0B, 0x02, 0x03, 0x01, 0x11, 0x02, 0x00, 0x00, 0xFF, 0x00};
    check(mon_tadadm_connect_request(&adm, k_full, sizeof k_full, &k_ports, out, &bound, &stop) ==
                  MON_TADADM_STOP,
          "the full form (7LUN, 7PASS) stops by name");
    check(mon_tad_escape(t769, &stop) == MON_TAD_STOP, "ESCAPE on a free TAD stops by name");
    mon_tadadm_stop(&adm);
    check(!adm.running, "STOP-TADADM: word 110424 back to 0");
    return test_finish("tadadm");
}
