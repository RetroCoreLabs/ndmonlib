/*
 * The terminal input buffer of a session (BUGS.md M36).
 *
 * SINTRAN III runs every byte typed at a terminal through its input driver when the byte
 * comes in (017-S3SMPIT 055227B..055276B), whether or not a program is reading: the escape
 * test always; while the driver has echo control (DFLAG 5ECHO) also the echo test, the drop
 * of a byte the echo strategy refuses (BEL echoed in its place) and the break test, with the
 * tables in force at that moment; without it the byte is stored untested and the read that
 * takes it tests it. A byte that comes in when the buffer is full (MON_TERM_INPUT_TERMINAL
 * bytes) is thrown away with no BEL. The read calls take the stored bytes later.
 *
 * ndmonlib does the same here. A console whose bytes are typed (ConsoleIO is_typed) has
 * every byte it holds moved through the driver step into the buffer each time
 * mon_tin_arrive runs: at every monitor call, at every ESCAPE poll of the host's run loop
 * (mon_console_poll_user_break) and in each read. A console whose bytes are a script (a
 * pipe, a file, a MODE file, is_typed NULL) gives a byte when a read takes it; the same
 * driver step is done on it then, so the two kinds differ only in WHEN the step is done.
 *
 * The state is in the session record (MonSession tin_*), not in globals. All of it is
 * for the own terminal, logical device 1, whose words the driver step uses.
 */
#ifndef MON_TERMINAL_INPUT_H
#define MON_TERMINAL_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What mon_tin_take gives back. */
#define MON_TIN_BYTE    1   /* a byte, with its break bit */
#define MON_TIN_NONE    0   /* nothing now (a byte may still come) */
#define MON_TIN_END    (-1) /* the console's input has ended, or there is no console */
#define MON_TIN_LINE_GONE (-3) /* the line to the terminal is gone (mon_tin_line_dead): the
                                * read gives 316B */
#define MON_TIN_ESCAPE (-2) /* the next byte was the terminal's escape character with escape
                             * enabled: a user break, taken from the console, not data */

/* Move every byte a typed console holds now through the driver step into the buffer. Stops
 * before an escape character (left in the console for the ESCAPE poll and the reads); a byte
 * that finds the buffer full is taken from the console and thrown away. Does nothing for a
 * script console. Never waits. */
void mon_tin_arrive(void);

/* Take the oldest byte. When the buffer is empty a byte is taken from the console and put
 * through the driver step first (a dropped byte is echoed as BEL and the next one taken);
 * with `block` a console read that waits is allowed, without it only a byte the console has
 * now. */
int mon_tin_take(bool block, uint8_t* byte, bool* brk);

/* Whether the line to the own terminal is gone: SINTRAN III's FLAGB bit 5LSTA. Set for good
 * (until the session gets a new console) when the console's line_gone says so, or, for a
 * console without line_gone, when its read gives the end of its input. Every terminal read
 * asks this FIRST - before the No Wait test, before the empty-buffer wait and before the bytes
 * already in the buffer - and gives 316B when it is true, as TTGET (13-MRES-SINI
 * 110606B..110614B) and CHERR (RP-P2-MONCALLS 112314B..112316B) do. A terminal has no end of
 * file (nd-lang BUGS.md P14). */
bool mon_tin_line_dead(void);

/* Whether a read can take a byte without waiting: one is in the buffer, or the console has
 * one (or its end) now. */
bool mon_tin_available(void);

/* The bytes in the buffer, and a copy of up to `max` of them with their break bits. */
size_t mon_tin_count(void);
size_t mon_tin_peek(uint8_t* bytes, uint8_t* brks, size_t max);

/* 13B ClearInBuffer on a typed console: the bytes typed ahead are thrown away. */
void mon_tin_discard(void);

/* The bytes held, for a host that reads its own command lines (mon_console_take_pushback):
 * the oldest byte, or -1 when there is none. The byte was echoed when it came in. */
int mon_tin_pop_raw(void);

/* Take the oldest byte for ANOTHER reader, without the read's echo and break tests: the byte is
 * not read here, so nothing is echoed. A byte stored untested (typed while the driver had no
 * echo control) gets its echo from the reader that reads it next, as on SINTRAN III: lane 2,
 * probe TECH (prints ?, reads one byte, writes it, ends) with QSET-TERMINAL-TYPE,,6 RETURN
 * GET-TERMINAL-TYPE RETURN typed in one go gave ?QQ, then @SET-TERMINAL-TYPE,,6 and
 * @GET-TERMINAL-TYPE, each line echoed only at the @ that read it (nd-lang
 * docs/measurements/type-ahead-2026-12-09.md section 4). -1 when the buffer is empty. */
int mon_tin_pop_unread(void);

#endif /* MON_TERMINAL_INPUT_H */
