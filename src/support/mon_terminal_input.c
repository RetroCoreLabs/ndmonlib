/*
 * The terminal input buffer of a session (mon_terminal_input.h, BUGS.md M36).
 *
 * The driver step is mon_terminal_take_own_char (TECHO, TBREAK and the driver words of the
 * own terminal, carved from 060-S3SECOM and 017-S3SMPIT, mon_terminal_state.c). This file
 * only decides WHEN it runs: when a typed byte comes in, or when a read takes a script byte.
 */

#include "mon_terminal_input.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

#include <stdio.h>

#define TIN_DEVICE 1u   /* the own terminal */

static bool console_is_typed(const ConsoleIO* c) {
    return c && c->is_typed && c->is_typed(c->context);
}

static void tin_push(uint8_t byte, bool brk, bool untested) {
    MonSession* s = mon_session();
    const size_t at = (s->tin_head + s->tin_count) % MON_TERM_INPUT_MAX;
    s->tin_byte[at] = byte;
    s->tin_brk[at] = brk ? 1u : 0u;
    s->tin_untested[at] = untested ? 1u : 0u;
    s->tin_count++;
}

/* The steps every typed byte gets when it comes in, before the echo and break tests: capital
 * letters (DFLAG 5CAPITAL), and the stop on a full page, whose count starts again and which throws
 * a NUL away without an echo and without a BEL (MP-P2-TERM-DRIV.NPL 054701B..054751B; 13-MRES-SINI
 * 110036B..110105B the same). Returns false when the byte is thrown away. */
static bool tin_first_steps(uint8_t* byte) {
    MonSession* s = mon_session();
    const ConsoleIO* c = mon_file_table_get_console();
    if (!c || !c->converts_when_typed) *byte = mon_terminal_in_byte(s, *byte);
    return !mon_terminal_page_input(*byte);
}

/* The echo and break tests (TECHO, TBREAK) on a byte: echoed when the echo table says so; a byte
 * the driver drops is not stored and BEL (7) is echoed in its place (017-S3SMPIT
 * 055227B..055251B). Done when the byte comes in while the driver has echo control, else by the
 * read that takes it (TTGET). */
static MonTermChar tin_tests(uint8_t byte) {
    MonSession* s = mon_session();
    /* With the driver's echo off this is TTGET taking a byte the driver did not test: no echo
     * test while 5ALEC is set (13-MRES-SINI.NPL lines 260-264). */
    const MonTermChar tc = (!mon_driver_echo(s) && s->tin_all_echoed)
                               ? mon_terminal_take_own_char_no_echo(TIN_DEVICE, byte)
                               : mon_terminal_take_own_char(TIN_DEVICE, byte);
    if (tc.drop) {
        mon_terminal_echo_byte(TIN_DEVICE, 7);
    } else if (tc.echo) {
        mon_terminal_echo_byte(TIN_DEVICE, byte);
    }
    return tc;
}

/* The driver step on a byte that comes in: echoed when the echo table says so; a byte the
 * driver drops is not stored and BEL (7) is echoed in its place (017-S3SMPIT 055227B..055251B).
 * The echo goes out as SINTRAN's output path sends a byte: bit 7 of a typed byte (the parity
 * bit nd100x's terminal card sets) is not shown (mon_terminal_echo_byte: to the console's
 * write_echo when it has one). Returns true when
 * the byte was stored. */
static bool tin_tested_in(uint8_t byte) {
    MonSession* s = mon_session();
    const bool driver = mon_driver_echo(s);
    const MonTermChar tc = tin_tests(byte);
    if (tc.drop) return false;
    tin_push(byte, tc.brk, false);
    /* A break turns the driver's echo off (DFLAG BZERO 5ECHO, MP-P2-TERM-DRIV 055100B), and
     * the driver sets 5ALEC when the buffer is full after the put, else clears it
     * (13-MRES-SINI.NPL lines 89-95, 017-S3SMPIT 055256B..055270B). */
    if (tc.brk && driver) {
        mon_driver_echo_set(s, false);
        s->tin_all_echoed = (s->tin_count == MON_TERM_INPUT_TERMINAL);
        /* BFULL: TSTBA 005177B (026-S3IMPIT 055276B), which sets the time slicer's break bit only
         * when datafield word 4 (ISTAT) is not 0, i.e. a program waits for this input (005200B:
         * LDA ,X 4 ; JAZ exit). A program that computes while the byte comes in gets no break
         * priority: lane 2, a RETURN typed into PSLBRK while it counted (nd-lang
         * rtsli-time-slicer-2026-12-09.md section 6). */
        if (s->tin_reader_waits && s->logged_in) mon_slicer_break(mon_session_rt(s));
    }
    return true;
}

/* A byte a read takes from the console itself (a script's byte, or a typed one when nothing was
 * in the buffer): every step at once. */
static bool tin_step_in(uint8_t byte) {
    if (!tin_first_steps(&byte)) return false;
    return tin_tested_in(byte);
}

/* A read found nothing waiting - none in the buffer and none held by the console: TTGET gives
 * echo control to the driver (DFLAG BONE 5ECHO, 13-MRES-SINI 110616B; for an ND-500 read
 * MP-P2-N500 141402B), so the bytes typed from now on get the driver step when they come in. */
static void tin_read_found_empty(const ConsoleIO* c) {
    MonSession* s = mon_session();
    if (s->tin_count > 0) return;
    if (c && c->peek_char && c->peek_char(c->context) >= 0) return;
    mon_driver_echo_set(s, true);
    s->tin_all_echoed = false;   /* DFLAG BZERO 5ALEC (13-MRES-SINI.NPL line 247) */
    /* the reader goes to wait for the byte: ISTAT set (025-S3IRPIT TTGET 045725B-045735B gives the
     * driver echo control when BHOLD is 0 and goes to the wait) */
    s->tin_reader_waits = true;
}

/* Every typed byte comes in through the driver in the order typed, whoever reads (MP-P2-TERM-DRIV
 * 054633B TYENT .. 055157B):
 *   1. capital letters and the stop on a full page (tin_first_steps);
 *   2. the escape test, CALL ESCAPE (054756B), on every byte, before the echo test and whether or
 *      not the driver has echo control: an escape character behind bytes typed ahead is seen when
 *      it comes in. It is left in the console for the ESCAPE poll (mon_console_poll_user_break) and
 *      the reads, which take the break;
 *   3. CFREE 0 (055000B): the buffer is full, the byte is thrown away, no BEL;
 *   4. with echo control (DFLAG 5ECHO, 055026B) the echo and break tests, else stored untested
 *      (055036B..055063B ADDCH), for the read to test.
 * The capital letters come before the escape test in the driver; the console is peeked before the
 * byte is taken, so the escape test here looks at the byte as typed (mon_is_escape_break compares
 * without bit 7, and the escape character is not a lower-case letter, 054707B). */
static void tin_arrive(bool reading);

void mon_tin_arrive(void) {
    tin_arrive(false);
}

/* reading: a read (1B and the other terminal reads, through mon_tin_take and mon_tin_available)
 * is taking the bytes. The console holds a line that came in faster than SINTRAN's terminal card
 * would give it; a read takes each byte as it comes in at terminal speed, so a full buffer means
 * the next bytes have not come in yet: they are left in the console, never thrown away. Lane 2,
 * nd-lang tools/image/lane2-commands/BAS72.cmds (2026-12-22): BASIC waiting for a line took a
 * line of 87 characters whole. The CFREE 0 loss stays for bytes typed while no read takes them
 * (type-ahead-2026-12-09.md, case e). */
static void tin_arrive(bool reading) {
    ConsoleIO* c = mon_file_table_get_console();
    if (!console_is_typed(c) || !c->read_char || !c->peek_char) return;
    MonSession* s = mon_session();
    /* MONED is reading a line (1B on device 0 from an ND-100 program, mon_1B_InByte.c): it waits
     * for each byte and takes it as it comes, so the bytes the console holds come in one at a time,
     * each taken by MONED's read (tin_take, from the console) before the next comes. They are not
     * moved into the buffer here, where a line sent in one piece would fill the 72 bytes and lose
     * the rest. Lane 2: 110 characters and RETURN sent at once at COS-CONN-TO-E02's C-T: were all
     * echoed, then TOO LONG STRING (nd-lang docs/measurements/moned-keys-lane2-2026-12-09.md
     * section 4, BUGS.md P44); the 72-byte limit holds for bytes typed while no read waits
     * (type-ahead-2026-12-09.md). An escape character behind such bytes is seen when MONED reaches
     * it, as when each byte comes in after the one before was read. */
    if (s->moned_on || s->call_line_on) return;   /* the same for a line read inside a call (mon_call_line.c) */
    for (;;) {
        const int next = c->peek_char(c->context);
        if (next < 0) return;                                   /* nothing typed now */
        if (mon_is_escape_break(TIN_DEVICE, (uint8_t)next)) return;   /* a user break: left */
        /* the LOCAL character with a 276B handler on: left for the handler, never put in the buffer
         * (nd-lang probe LOCFG: typed while the program asked 313B in a loop, 313B never counted it and
         * the program went on at the handler) */
        if (mon_local_goes_to_handler((uint8_t)next)) return;
        /* not come in yet: also while a reader waits in its call (tin_reader_waits), when the bytes come in at every
         * monitor call and poll (mon_tin_arrive). Lane 2, BASIC waiting in 1B with 72 characters and RETURN typed at
         * once, gave every byte (lane B, WSL ~/laneB-keep/qbas72b, 2026-12-22). */
        if ((reading || s->tin_reader_waits) && s->tin_count >= MON_TERM_INPUT_TERMINAL) return;
        const int ch = c->read_char(c->context);
        if (ch < 0) return;
        uint8_t byte = (uint8_t)ch;
        if (!tin_first_steps(&byte)) continue;                 /* a NUL thrown away */
        if (s->tin_count >= MON_TERM_INPUT_TERMINAL) continue; /* CFREE 0: thrown away, no BEL */
        if (mon_driver_echo(s)) {
            (void)tin_tested_in(byte);
        } else {
            tin_push(byte, false, true);
        }
    }
}

/* The oldest byte. One stored untested gets the echo and break tests now, as TTGET gives them to a
 * byte the driver did not test (13-MRES-SINI 110652B..110671B); one they drop is echoed as BEL and
 * the next byte taken. */
static int tin_pop(uint8_t* byte, bool* brk) {
    MonSession* s = mon_session();
    while (s->tin_count > 0) {
        const size_t at = s->tin_head;
        *byte = s->tin_byte[at];
        *brk = s->tin_brk[at] != 0u;
        const bool untested = s->tin_untested[at] != 0u;
        s->tin_head = (s->tin_head + 1u) % MON_TERM_INPUT_MAX;
        s->tin_count--;
        if (untested) {
            const MonTermChar tc = tin_tests(*byte);
            if (tc.drop) continue;
            *brk = tc.brk;
        }
        s->tin_reader_waits = false;   /* the reader has its byte: no longer waiting */
        return MON_TIN_BYTE;
    }
    return MON_TIN_NONE;
}

bool mon_tin_line_dead(void) {
    MonSession* s = mon_session();
    if (s->tin_line_dead) return true;
    ConsoleIO* c = mon_file_table_get_console();
    if (c && c->line_gone && c->line_gone(c->context)) s->tin_line_dead = true;
    return s->tin_line_dead;
}

static int tin_take(bool block, uint8_t* byte, bool* brk);

int mon_tin_take(bool block, uint8_t* byte, bool* brk) {
    const int got = tin_take(block, byte, brk);
    if (got == MON_TIN_BYTE) mon_session()->program.input_taken++;
    return got;
}

static int tin_take(bool block, uint8_t* byte, bool* brk) {
    if (mon_tin_line_dead()) return MON_TIN_LINE_GONE;   /* TTGET tests 5LSTA first */
    tin_arrive(true);
    if (mon_session()->tin_count > 0) return tin_pop(byte, brk);
    ConsoleIO* c = mon_file_table_get_console();
    if (!c || !c->read_char) return MON_TIN_END;
    for (;;) {
        tin_read_found_empty(c);
        if (!block && c->char_available && !c->char_available(c->context)) return MON_TIN_NONE;
        const int ch = c->read_char(c->context);
        if (ch < 0) {
            /* The console's input has ended. A console that reports its line itself
             * (line_gone) is asked; for one that does not, the end of its input is the
             * hang-up: the host's input is closed and no byte can come any more. */
            if (c->line_gone) return mon_tin_line_dead() ? MON_TIN_LINE_GONE : MON_TIN_END;
            mon_session()->tin_line_dead = true;
            return MON_TIN_LINE_GONE;
        }
        if (mon_is_escape_break(TIN_DEVICE, (uint8_t)ch)) {
            (void)mon_terminal_page_input((uint8_t)ch);   /* before CALL ESCAPE (110112B) */
            mon_session()->tin_escape_typed_on = false;
            return MON_TIN_ESCAPE;
        }
        if (tin_step_in((uint8_t)ch)) return tin_pop(byte, brk);
        /* dropped: BEL echoed, the next byte */
    }
}

bool mon_tin_available(void) {
    tin_arrive(true);
    if (mon_session()->tin_count > 0) return true;
    ConsoleIO* c = mon_file_table_get_console();
    if (!c) return false;
    tin_read_found_empty(c);
    return !c->char_available || c->char_available(c->context);
}

size_t mon_tin_count(void) {
    return mon_session()->tin_count;
}

size_t mon_tin_peek(uint8_t* bytes, uint8_t* brks, size_t max) {
    const MonSession* s = mon_session();
    /* A byte stored untested is tested as the read will test it, on a copy of the words; one the
     * echo strategy drops is not counted. */
    MonTermFlags f = mon_terminal_flags_get(TIN_DEVICE);
    size_t n = 0;
    for (size_t i = 0; i < s->tin_count && n < max; i++) {
        const size_t at = (s->tin_head + i) % MON_TERM_INPUT_MAX;
        uint8_t brk = s->tin_brk[at];
        if (s->tin_untested[at]) {
            const MonTermChar tc = mon_terminal_peek_char(&f, TIN_DEVICE, s->tin_byte[at]);
            if (tc.drop) continue;
            brk = tc.brk ? 1u : 0u;
        }
        if (bytes) bytes[n] = s->tin_byte[at];
        if (brks) brks[n] = brk;
        n++;
    }
    return n;
}

void mon_tin_discard(void) {
    mon_session()->tin_head = 0;
    mon_session()->tin_count = 0;
}

int mon_tin_pop_raw(void) {
    uint8_t b;
    bool brk;
    return tin_pop(&b, &brk) == MON_TIN_BYTE ? (int)b : -1;
}

int mon_tin_pop_unread(void) {
    MonSession* s = mon_session();
    if (s->tin_count == 0) return -1;
    const uint8_t b = s->tin_byte[s->tin_head];
    s->tin_head = (s->tin_head + 1u) % MON_TERM_INPUT_MAX;
    s->tin_count--;
    return (int)b;
}
