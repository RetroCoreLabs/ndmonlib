/*
 * test_page_stop.c - stop on a full page (TERMO bit 2, the third answer of @TERMINAL-MODE): the port
 * of the terminal driver's SCREEN counter (mon_terminal_page_before / _after / _input in
 * src/support/mon_terminal_state.c).
 *
 * The expected bytes are lane 2's (SINTRAN III VSX/500 L on nd100x, terminal 1, nd-lang
 * docs/measurements/page-stop-lane2-2026-12-09.md, run 1): after TERMINAL-MODE,,,YES, and
 * LIST-FILES ,, the console got the echoed command line and FILE 0 .. FILE 18 - 20 line feeds, the
 * echoed line feed of RETURN the first - then one BEL and nothing more; one NUL typed gave FILE 19
 * .. FILE 38 (20 line feeds) and BEL again, and the NUL was not echoed.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ndmon/mon.h"
#include "ndmon/mon_command.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_terminal_state.h"

#include <stdio.h>
#include <string.h>

static int s_failed = 0;
static int s_passed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            s_passed++;                                                        \
        } else {                                                               \
            printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);         \
            s_failed++;                                                        \
        }                                                                      \
    } while (0)

/* A typed console: what goes out is kept; each wait for a new byte "types" the next byte of the
 * script and notes how much output had gone out by then (a stop). */
#define OUT_MAX 8192
static unsigned char s_out[OUT_MAX];
static size_t s_out_n;
static unsigned char s_in[16];
static size_t s_in_head, s_in_n;
static const unsigned char* s_script;
static size_t s_script_n, s_script_at;
static size_t s_stop_at[8];
static size_t s_stops;

static void out_byte(void* ctx, int ch) { (void)ctx; if (s_out_n < OUT_MAX) s_out[s_out_n++] = (unsigned char)ch; }
static int read_char(void* ctx) {
    (void)ctx;
    if (s_in_n == 0) return -1;
    const int c = s_in[s_in_head];
    s_in_head++;
    s_in_n--;
    return c;
}
static int peek_char(void* ctx) { (void)ctx; return s_in_n ? s_in[s_in_head] : -1; }
static bool char_available(void* ctx) { (void)ctx; return s_in_n > 0; }
static size_t peek_waiting(void* ctx, uint8_t* out, size_t max) {
    (void)ctx;
    for (size_t i = 0; i < s_in_n && i < max; i++) out[i] = s_in[s_in_head + i];
    return s_in_n;
}
static int wait_new(void* ctx) {
    (void)ctx;
    if (s_stops < 8) s_stop_at[s_stops] = s_out_n;
    s_stops++;
    if (s_script_at >= s_script_n) return 0;
    s_in[s_in_head + s_in_n++] = s_script[s_script_at++];
    return 1;
}
static bool is_typed(void* ctx) { (void)ctx; return true; }

static ConsoleIO s_con;

static void reset(const unsigned char* script, size_t n) {
    s_out_n = 0;
    s_in_head = s_in_n = 0;
    s_script = script;
    s_script_n = n;
    s_script_at = 0;
    s_stops = 0;
    memset(&s_con, 0, sizeof s_con);
    s_con.write_char = out_byte;
    s_con.write_echo = out_byte;
    s_con.read_char = read_char;
    s_con.peek_char = peek_char;
    s_con.char_available = char_available;
    s_con.peek_waiting = peek_waiting;
    s_con.wait_for_new_input = wait_new;
    s_con.is_typed = is_typed;
    mon_file_table_set_console(&s_con);
}

static size_t count_lf(size_t from, size_t to) {
    size_t n = 0;
    for (size_t i = from; i < to; i++) n += s_out[i] == '\n';
    return n;
}

/* The command line's RETURN as the input driver takes it, its echo, then LIST-FILES' lines. */
static void type_return_and_list(int lines) {
    char line[32];
    (void)mon_terminal_page_input('\r');
    mon_terminal_echo_byte(1u, '\r');
    mon_terminal_echo_byte(1u, '\n');
    for (int i = 0; i < lines; i++) {
        const int n = snprintf(line, sizeof line, "FILE %d\r\n", i);
        for (int k = 0; k < n; k++) mon_terminal_put_byte(1u, (uint8_t)line[k]);
    }
}

static void test_terminal_mode_yes(void) {
    printf("== TERMINAL-MODE,,,YES, then 64 lines, NUL at each stop ==\n");
    static const unsigned char nuls[] = {0, 0, 0};
    char why[160] = "";
    reset(nuls, sizeof nuls);
    mon_set_terminal_mode(1u, 0);
    CHECK(mon_command_terminal_mode(",,,YES,", why, sizeof why) == MON_COMMAND_DONE,
          "TERMINAL-MODE,,,YES, is taken");
    CHECK((mon_get_terminal_mode(1u) & 4) != 0, "TERMO bit 2 is set");
    type_return_and_list(64);
    CHECK(s_stops == 3, "three stops for 1 + 64 lines");
    /* stop 1: 20 line feeds from the echoed RETURN on, then BEL as the last byte */
    CHECK(count_lf(0, s_stop_at[0]) == 20, "20 line feeds before the first stop");
    CHECK(s_stop_at[0] > 0 && s_out[s_stop_at[0] - 1] == 7, "BEL is the last byte at the first stop");
    CHECK(s_stop_at[0] > 9 && memcmp(&s_out[s_stop_at[0] - 10], "FILE 18\r\n\a", 10) == 0,
          "FILE 18 is the last line before the first stop");
    /* stop 2: 20 more line feeds after the NUL, BEL again; the NUL is not echoed */
    CHECK(count_lf(s_stop_at[0], s_stop_at[1]) == 20, "20 line feeds between the first two stops");
    CHECK(s_out[s_stop_at[1] - 1] == 7, "BEL at the second stop");
    CHECK(memcmp(&s_out[s_stop_at[0]], "FILE 19\r\n", 9) == 0, "FILE 19 comes right after the BEL");
    CHECK(memchr(s_out, 0, s_out_n) == NULL, "no NUL in the output (not echoed)");
    CHECK(s_in_n == 0, "the NULs are taken away, not left for a read");
    CHECK(count_lf(s_stop_at[1], s_stop_at[2]) == 20, "20 line feeds between stops 2 and 3");
    CHECK(s_out_n >= 10 && memcmp(&s_out[s_out_n - 9], "FILE 63\r\n", 9) == 0, "the rest comes after the third NUL");
}

/* Y, the line UE-INSTALL-C gives (TERMINAL-MODE,,,Y,,,): lane 2, typed as SYSTEM (lane B, MON lane low 2026-12-23,
 * ~/laneB-keep/qtmpage): an empty line and @, then HELP stopped after 20 lines and each CR let 20 more through, as
 * for YES; TERMINAL-MODE,,,N,,,, turned it off. */
static void test_terminal_mode_y(void) {
    printf("== TERMINAL-MODE,,,Y,,, then 64 lines; ,,,N,,,, turns it off ==\n");
    static const unsigned char nuls[] = {0, 0, 0};
    char why[160] = "";
    reset(nuls, sizeof nuls);
    mon_set_terminal_mode(1u, 0);
    CHECK(mon_command_terminal_mode(",,,Y,,,", why, sizeof why) == MON_COMMAND_DONE, "TERMINAL-MODE,,,Y,,, is taken");
    CHECK((mon_get_terminal_mode(1u) & 4) != 0, "Y sets TERMO bit 2");
    type_return_and_list(64);
    CHECK(s_stops == 3, "Y: three stops for 1 + 64 lines");
    CHECK(count_lf(0, s_stop_at[0]) == 20, "Y: 20 line feeds before the first stop");
    CHECK(mon_command_terminal_mode(",,,N,,,,", why, sizeof why) == MON_COMMAND_DONE, "TERMINAL-MODE,,,N,,,, is taken");
    CHECK((mon_get_terminal_mode(1u) & 4) == 0, "N clears TERMO bit 2");
}

static void test_no_stop(void) {
    printf("== TERMINAL-MODE,,,NO, then 64 lines: no stop ==\n");
    char why[160] = "";
    reset(NULL, 0);
    CHECK(mon_command_terminal_mode(",,,NO,", why, sizeof why) == MON_COMMAND_DONE, "NO is taken");
    CHECK((mon_get_terminal_mode(1u) & 4) == 0, "TERMO bit 2 is clear");
    type_return_and_list(64);
    CHECK(s_stops == 0, "no stop");
    CHECK(memchr(s_out, 7, s_out_n) == NULL, "no BEL");
}

static void test_52b_mode(void) {
    printf("== TERMO bit 2 through 52B's setter ==\n");
    static const unsigned char x[] = {'X'};
    reset(x, sizeof x);
    mon_set_terminal_mode(1u, 4);
    type_return_and_list(25);
    CHECK(s_stops == 1, "one stop");
    CHECK(count_lf(0, s_stop_at[0]) == 20, "20 line feeds before it");
    CHECK(s_in_n == 1 && s_in[s_in_head] == 'X', "another key goes on and is left for a read");
    mon_set_terminal_mode(1u, 0);
}

int main(void) {
    test_terminal_mode_yes();
    test_terminal_mode_y();
    test_no_stop();
    test_52b_mode();
    printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed ? 1 : 0;
}
