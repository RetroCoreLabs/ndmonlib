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

static void tin_push(uint8_t byte, bool brk) {
    MonSession* s = mon_session();
    const size_t at = (s->tin_head + s->tin_count) % MON_TERM_INPUT_MAX;
    s->tin_byte[at] = byte;
    s->tin_brk[at] = brk ? 1u : 0u;
    s->tin_count++;
}

/* The driver step on a byte that comes in: echoed when the echo table says so; a byte the
 * driver drops is not stored and BEL (7) is echoed in its place (017-S3SMPIT 055227B..055251B).
 * The echo goes out as SINTRAN's output path sends a byte: bit 7 of a typed byte (the parity
 * bit nd100x's terminal card sets) is not shown (mon_terminal_echo_byte: to the console's
 * write_echo when it has one). Returns true when
 * the byte was stored. */
static bool tin_step_in(uint8_t byte) {
    MonSession* s = mon_session();
    const ConsoleIO* c = mon_file_table_get_console();
    if (!c || !c->converts_when_typed) byte = mon_terminal_in_byte(s, byte);
    /* Stop on a full page: the count starts again, and a NUL is thrown away without an echo and
     * without a BEL (13-MRES-SINI 110065B..110105B, after the capital letters at 110036B). */
    if (mon_terminal_page_input(byte)) return false;
    /* With the driver's echo off this is TTGET taking a byte the driver did not test: no echo
     * test while 5ALEC is set (13-MRES-SINI.NPL lines 260-264). */
    const bool driver = s->tin_driver_echo;
    const MonTermChar tc = (!driver && s->tin_all_echoed) ? mon_terminal_take_own_char_no_echo(TIN_DEVICE, byte)
                                                          : mon_terminal_take_own_char(TIN_DEVICE, byte);
    if (tc.drop) {
        mon_terminal_echo_byte(TIN_DEVICE, 7);
        return false;
    }
    if (tc.echo) mon_terminal_echo_byte(TIN_DEVICE, byte);
    tin_push(byte, tc.brk);
    /* A break turns the driver's echo off (DFLAG BZERO 5ECHO, MP-P2-TERM-DRIV 055100B), and
     * the driver sets 5ALEC when the buffer is full after the put, else clears it
     * (13-MRES-SINI.NPL lines 89-95, 017-S3SMPIT 055256B..055270B). */
    if (tc.brk && driver) {
        s->tin_driver_echo = false;
        s->tin_all_echoed = (s->tin_count == MON_TERM_INPUT_MAX);
        /* BFULL: TSTBA 005177B (026-S3IMPIT 055276B), which sets the time slicer's break bit only
         * when datafield word 4 (ISTAT) is not 0, i.e. a program waits for this input (005200B:
         * LDA ,X 4 ; JAZ exit). A program that computes while the byte comes in gets no break
         * priority: lane 2, a RETURN typed into PSLBRK while it counted (nd-lang
         * rtsli-time-slicer-2026-12-09.md section 6). */
        if (s->tin_reader_waits && s->logged_in) mon_slicer_break(mon_session_rt(s));
    }
    return true;
}

/* A read found nothing waiting - none in the buffer and none held by the console: TTGET gives
 * echo control to the driver (DFLAG BONE 5ECHO, 13-MRES-SINI 110616B; for an ND-500 read
 * MP-P2-N500 141402B), so the bytes typed from now on get the driver step when they come in. */
static void tin_read_found_empty(const ConsoleIO* c) {
    MonSession* s = mon_session();
    if (s->tin_count > 0) return;
    if (c && c->peek_char && c->peek_char(c->context) >= 0) return;
    s->tin_driver_echo = true;
    s->tin_all_echoed = false;   /* DFLAG BZERO 5ALEC (13-MRES-SINI.NPL line 247) */
    /* the reader goes to wait for the byte: ISTAT set (025-S3IRPIT TTGET 045725B-045735B gives the
     * driver echo control when BHOLD is 0 and goes to the wait) */
    s->tin_reader_waits = true;
}

void mon_tin_arrive(void) {
    ConsoleIO* c = mon_file_table_get_console();
    if (!console_is_typed(c) || !c->read_char || !c->peek_char) return;
    /* Only while the driver has echo control (5ECHO); else the bytes wait in the console,
     * untested, for the read (MP-P2-TERM-DRIV 055026B: no TECHO, no TBREAK without 5ECHO). */
    while (mon_session()->tin_driver_echo && mon_session()->tin_count < MON_TERM_INPUT_MAX) {
        const int next = c->peek_char(c->context);
        if (next < 0) return;                                   /* nothing typed now */
        if (mon_is_escape_break(TIN_DEVICE, (uint8_t)next)) return;   /* a user break: left */
        /* the LOCAL character with a 276B handler on: left for the handler, never put in the buffer
         * (nd-lang probe LOCFG: typed while the program asked 313B in a loop, 313B never counted it and
         * the program went on at the handler) */
        if (mon_local_goes_to_handler((uint8_t)next)) return;
        const int ch = c->read_char(c->context);
        if (ch < 0) return;
        (void)tin_step_in((uint8_t)ch);
    }
}

static int tin_pop(uint8_t* byte, bool* brk) {
    MonSession* s = mon_session();
    if (s->tin_count == 0) return MON_TIN_NONE;
    *byte = s->tin_byte[s->tin_head];
    *brk = s->tin_brk[s->tin_head] != 0u;
    s->tin_head = (s->tin_head + 1u) % MON_TERM_INPUT_MAX;
    s->tin_count--;
    s->tin_reader_waits = false;   /* the reader has its byte: no longer waiting */
    return MON_TIN_BYTE;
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
    mon_tin_arrive();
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
            return MON_TIN_ESCAPE;
        }
        if (tin_step_in((uint8_t)ch)) return tin_pop(byte, brk);
        /* dropped: BEL echoed, the next byte */
    }
}

bool mon_tin_available(void) {
    mon_tin_arrive();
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
    size_t n = 0;
    for (; n < s->tin_count && n < max; n++) {
        const size_t at = (s->tin_head + n) % MON_TERM_INPUT_MAX;
        if (bytes) bytes[n] = s->tin_byte[at];
        if (brks) brks[n] = s->tin_brk[at];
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
