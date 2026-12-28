/*
 * Terminal State Management Implementation
 *
 * Manages per-device break/echo settings for SINTRAN III terminal I/O.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_host_services.h"
#include "mon_terminal_state.h"
#include "mon_terminal_input.h"
#include "mon_device_records.h"
#include "mon_session.h"
#include "mon_errors.h"
#include "mon.h"
#include "mon_file_table.h"
#include "mon_dump.h"
#include <stdio.h>
#include <string.h>

/* The terminal state of each device is in the session record (mon_session.h). */

/* ============================================================
 * BitTable128 Operations
 * ============================================================ */

void bit_table_clear(BitTable128* table) {
    memset(table->bits, 0, sizeof(table->bits));
}

void bit_table_set_bit(BitTable128* table, uint8_t bit_num) {
    if (bit_num >= 128) return;
    int byte_idx = bit_num / 8;
    int bit_idx = 7 - (bit_num % 8);  /* MSB first within byte */
    table->bits[byte_idx] |= (1 << bit_idx);
}

void bit_table_clear_bit(BitTable128* table, uint8_t bit_num) {
    if (bit_num >= 128) return;
    int byte_idx = bit_num / 8;
    int bit_idx = 7 - (bit_num % 8);
    table->bits[byte_idx] &= ~(1 << bit_idx);
}

bool bit_table_test_bit(const BitTable128* table, uint8_t bit_num) {
    if (bit_num >= 128) return false;
    int byte_idx = bit_num / 8;
    int bit_idx = 7 - (bit_num % 8);
    return (table->bits[byte_idx] & (1 << bit_idx)) != 0;
}

void bit_table_from_words(BitTable128* table, const uint32_t* words, int word_count) {
    bit_table_clear(table);
    /* 128 bits = 4 x 32-bit words, big-endian format */
    for (int i = 0; i < word_count && i < 4; i++) {
        uint32_t w = words[i];
        table->bits[i * 4 + 0] = (w >> 24) & 0xFF;
        table->bits[i * 4 + 1] = (w >> 16) & 0xFF;
        table->bits[i * 4 + 2] = (w >> 8) & 0xFF;
        table->bits[i * 4 + 3] = w & 0xFF;
    }
}

/* ============================================================
 * Predefined Break Tables
 * ============================================================ */

void mon_get_control_break_table(BitTable128* table) {
    /* Strategy 1: All control characters (0-31) are break characters */
    bit_table_clear(table);
    for (int i = 0; i < 32; i++) {
        bit_table_set_bit(table, (uint8_t)i);
    }
}

void mon_get_mac_break_table(BitTable128* table) {
    /* Strategy 2: MAC - CR, LF, ESC, EOF, and SINTRAN string end */
    bit_table_clear(table);
    bit_table_set_bit(table, BREAK_CHAR_CR);   /* 0x0D */
    bit_table_set_bit(table, BREAK_CHAR_LF);   /* 0x0A */
    bit_table_set_bit(table, BREAK_CHAR_ESC);  /* 0x1B */
    bit_table_set_bit(table, BREAK_CHAR_EOF);  /* 0x04 */
    bit_table_set_bit(table, BREAK_CHAR_END);  /* 0x27 */
}

/* ============================================================
 * Predefined Echo Tables
 * ============================================================ */

void mon_get_no_control_echo_table(BitTable128* table) {
    /* Strategy 1: Echo all except control characters */
    /* Set bits for characters 32-127 (printable ASCII) */
    bit_table_clear(table);
    for (int i = 32; i < 128; i++) {
        bit_table_set_bit(table, (uint8_t)i);
    }
}

/* ============================================================
 * Initialization
 * ============================================================ */


/* UEDAT (see mon_terminal_state.h): all 0 at the start, as measured after log in. */

void mon_ue_data_get(uint16_t words[MON_UE_DATA_WORDS]) {
    memcpy(words, mon_session()->ue_data, sizeof(mon_session()->ue_data));
}

void mon_ue_data_put(const uint16_t words[MON_UE_DATA_WORDS]) {
    memcpy(mon_session()->ue_data, words, sizeof(mon_session()->ue_data));
}

void mon_last_error_set(uint32_t code) {
    MonLastError* e = &mon_session()->last_error;
    e->code = (uint16_t)code;
    e->unknown = false;
    e->break_unknown = false;
}

void mon_last_error_program_start(void) {
    MonLastError* e = &mon_session()->last_error;
    if (e->program_running)
    { /* the one before ended in a way not measured */
        e->unknown = true;
        e->break_unknown = true;
    }
    e->program_running = true;
    e->end_tail_written = false;
    mon_session()->error_report[0] = '\0'; /* a report the host did not take is not carried on */
}

/* An ND-500 program runs under the ND-500 monitor, an ND-100 program of the same terminal that started it and goes on
 * after it ends: the m38 MON log of LED-FORTRAN-A01 has the ND-500 program's own 0B, then the monitor's 0B. So its start
 * is no end of the program before, and nothing is made unknown. Lane 2, boot 758 (new-planc row MHR-U7N7): after
 * PLANC-100-A-I01, ND LED-FORTRAN-A01 and its EXIT, the next PLANC's 321B function 7 gave the same skip and words of 0
 * as when it ran alone (BUGS M42). */
void mon_last_error_nd500_program_start(void) {
    MonLastError* e = &mon_session()->last_error;
    e->program_running = true;
    e->end_tail_written = false;
    mon_session()->error_report[0] = '\0';
}

void mon_error_report_set(const char *text)
{
    MonSession *s = mon_session();
    snprintf(s->error_report, sizeof s->error_report, "%s", text ? text : "");
}

size_t mon_error_report_take(char *out, size_t max)
{
    MonSession *s = mon_session();
    const size_t n = strlen(s->error_report);
    if (n == 0u)
    {
        if (out && max > 0u)
            out[0] = '\0';
        return 0u;
    }
    if (out && max > 0u)
        snprintf(out, max, "%s", s->error_report);
    s->error_report[0] = '\0';
    return n;
}

/* A program ended with MON 0B: the error and its address are cleared. Lane 2 (nd-lang probes MONVA, M2E0, MONVB typed one
 * after another, 2026-12-22): after ERROR 24 AT 5 and a program that only ended with 0B, function 7 read 0 0, and after
 * 64B 46B it read 46B 3 0, not 46B 3 5. The user break is kept: after an ESCAPE end and a program that ended with 0B,
 * function 7 read 0 5 (nd-lang probes M2WT, M2E0, MOZS, lane2-commands/M2BK.cmds, 2026-12-22). */
void mon_last_error_program_exit(void) {
    MonLastError* e = &mon_session()->last_error;
    e->code = 0;
    e->rerpr = 0;
    e->unknown = false; /* both words are 0 now, whatever they were; break_unknown stays */
    e->program_running = false;
}

void mon_last_error_end_tail_written(void) {
    mon_session()->last_error.end_tail_written = true;
}

void mon_last_error_program_abort(void) {
    mon_session()->last_error.program_running = false;
}

void mon_last_error_error24(uint16_t at) {
    MonLastError* e = &mon_session()->last_error;
    e->code = 031064u;   /* the text "24": nd-lang probes MONVB and MONVD after MONVA and MONVC */
    e->rerpr = at;
    e->unknown = false;
    e->break_unknown = false;
    e->program_running = false;
}

/* A program ended by SINTRAN III's run-time error line "  ERROR nn AT addr; ..." from a monitor call: the
 * next program's function 7 reads the two digits of nn as text, 2 and addr, then 0 0. Measured on lane 2
 * for ERROR 00 ILLEGAL MONITOR CALL (nd-lang probes MOZP then MOZS, run twice) and ERROR 12 ILLEGAL
 * TIME PARAMETER (MOZR then MOZU: 030462B, 2, 6) (command file UE7,
 * docs/measurements/round19-lane2-2026-12-13.md section 7): 030060B ("00"), 2, 5. ERROR 24 (above) is
 * the same rule with "24". Only the numbers measured are given here. */
void mon_last_error_runtime_error(uint16_t number_text, uint16_t at) {
    MonLastError* e = &mon_session()->last_error;
    e->code = number_text;
    e->rerpr = at;
    e->unknown = false;
    e->break_unknown = false;
    e->program_running = false;
}

/* A program ended by 134B ExitRTProgram ("USER BREAK AT"): measured on lane 2 (MOZQ in UE7, section 7):
 * the next program read 0 0 when nothing was set before, and "00" 2 5 when the program before MOZQ had
 * ended with ERROR 00. So this end leaves the last error as it was; it is not a user break (0 5). */
/* A program that ended by starting another one (317B or 70B with a program name, mon_command.c): the last error is
 * kept as it was. Measured on lane 2: with nothing set the started program read 0 0 (nd-lang probes M2CS and MOZS,
 * lane2-commands/M2C.cmds); after an ESCAPE end it read 0 5, and after ERROR 00 AT 5 it read 030060B 2 5 (nd-lang
 * probes M2WT, MOZP, M2CS, MOZS, lane2-commands/M2BK.cmds, 2026-12-22). */
void mon_last_error_program_chained(void)
{
    mon_session()->last_error.program_running = false;
}

void mon_last_error_program_end_kept(void) {
    mon_session()->last_error.program_running = false;
}

/* A user break is a measured end whatever came before it: the next program reads 0 5 (MONTA
 * table, "the program before stopped with ESCAPE"), and ESCAPE after an ERROR 24 end left RERNU 0
 * (nd-lang MONVB after MONVA and ESCAPE on lane 2, docs/measurements/moncall-321b-fn7-2026-12-09.md
 * section 2). So the code and RERPR are 0 and an earlier end not measured is no longer unknown. */
void mon_last_error_user_break(void) {
    MonLastError* e = &mon_session()->last_error;
    e->code = 0u;
    e->rerpr = 0u;
    e->unknown = false;
    e->break_unknown = false;
    e->user_break = true;
    e->program_running = false;
    /* ESCAPE: S5ESC 005223B sets status bit 3 of the terminal's program when it is time-sliced, so
     * the slicer's next run gives escape priority (mon_slicer.h) */
    if (mon_session()->logged_in) mon_slicer_escape(mon_session_rt(mon_session()));
}

/* The worker at 065747B in 003-S3CP (carve): word 0 is RERNU; a UEFLG bit gives word 1 (5 for
 * the break bit) and two words; RERNU 0 gives 0 0; else word 1 is 2 when the high byte of
 * RERNU, as a signed word, is above 0 and 3 when not, and word 2 is RERPR (the address of an
 * ERROR 24 line, MONVA to MONVD; 0 in every other run).
 * The arm for FLQER = 1 (7 more words) is not read. */
uint32_t mon_last_error_take(uint16_t words[3]) {
    MonLastError* e = &mon_session()->last_error;
    uint32_t count = 2u;
    if (e->unknown || e->break_unknown)
        return 0u;
    words[0] = e->code;
    words[1] = 0u;
    words[2] = e->rerpr;
    if (e->user_break) {
        words[1] = 5u;
    } else if (e->code != 0u) {
        words[1] = (int16_t)(e->code & 0177400u) > 0 ? 2u : 3u;
        count = 3u;
    }
    /* The read clears the code and the break, not the address: from an ND-500 program, after ERROR 00 AT 5 the
     * first read gave 030060B 2 5 and the second 0 0 5 (nd-lang probe M2G33 after MOZP, lane2-commands/M2G33.cmds,
     * 2026-12-22). An ND-100 program sees only two words when the code is 0, so it cannot see the kept address. */
    e->code = 0u;
    e->user_break = false;
    return count;
}

void mon_terminal_state_init(void) {
    memset(mon_session()->terminals, 0, sizeof(mon_session()->terminals));
    memset(mon_session()->input_no_wait, 0, sizeof(mon_session()->input_no_wait));
    memset(mon_session()->ue_data, 0, sizeof(mon_session()->ue_data));
    memset(mon_session()->user_param, 0, sizeof(mon_session()->user_param));
    memset(&mon_session()->last_error, 0, sizeof(mon_session()->last_error));
    mon_log(MON_LOG_INFO, "Terminal state table initialized");
}

void mon_terminal_state_reset(void) {
    mon_terminal_state_init();
}

void mon_terminal_program_end(void) {
    /* a run that ended while it waited in the time queue (also one the host stopped): out of the queue */
    mon_timeq_hold_end(mon_session());
    /* initialized false: every reader of the two strategies takes its default again, as
     * before the program's first 3B or 4B (mon_should_echo_char, mon_terminal_flags_get) */
    for (uint32_t d = 0; d < MAX_TERMINAL_DEVICES; d++) {
        TerminalState* t = &mon_session()->terminals[d];
        t->initialized = false;
        t->echo_strategy = 0;
        t->break_strategy = 0;
        t->max_chars = 0;
    }
}

/* ============================================================
 * Terminal State Access
 * ============================================================ */

TerminalState* mon_terminal_state_get(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    return &mon_session()->terminals[device_no];
}

/* ============================================================
 * SetBreak (MON 4B)
 * ============================================================ */

int mon_set_break_strategy(uint32_t device_no, int32_t strategy,
                           const uint32_t* user_table, uint32_t max_chars) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        mon_log(MON_LOG_WARN, "SetBreak: Device %u out of range", device_no);
        return -52;  /* Invalid parameter */
    }

    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->break_strategy = strategy;
    state->max_chars = max_chars;

    /* For strategy 7 (user-defined), copy the user table.
     * Strategy 8 uses the same table without resending. */
    if (strategy == BREAK_STRAT_USER && user_table != NULL) {
        /* Load new user table (4 x 32-bit words = 128 bits) */
        bit_table_from_words(&state->user_break_table, user_table, 4);
    }

    mon_log(MON_LOG_DEBUG, "SetBreak: Device %u strategy=%d max_chars=%u",
            device_no, strategy, max_chars);
    return 0;
}

/* ============================================================
 * SetEcho (MON 3B)
 * ============================================================ */

int mon_set_echo_strategy(uint32_t device_no, int32_t strategy,
                          const uint32_t* user_table) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        mon_log(MON_LOG_WARN, "SetEcho: Device %u out of range", device_no);
        return -52;  /* Invalid parameter */
    }

    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->echo_strategy = strategy;

    /* For strategy 7 (user-defined), copy the user table */
    if (strategy == ECHO_STRAT_USER && user_table != NULL) {
        bit_table_from_words(&state->user_echo_table, user_table, 4);
    }

    mon_log(MON_LOG_DEBUG, "SetEcho: Device %u strategy=%d",
            device_no, strategy);
    return 0;
}

/* ============================================================
 * Break Character Testing
 * ============================================================ */

/* SINTRAN III's break tables for SetBreak strategies 0..6, word for word from
 * SINTRAN III/VSX System Documentation (ND-820023-1 EN) section 12.9.3 "SINTRAN Defined
 * Break Modes" (NDInsight Reference-Manuals). Eight 16-bit words, 128 bits: word
 * ch / 16, bit 15 - ch % 16 (most significant bit first), 1 = break.
 *   BRK0 all characters
 *   BRK1 DEL and control characters except LF (SINTRAN command break mode)
 *   BRK2 all control characters and ! & @ / . : ? \ (special MAC break mode)
 *   BRK3 all characters except digits 1 to 9
 *   BRK4 all but space and letters A-Z, a-z
 *   BRK5 all control characters, tilde and DEL
 *   BRK6 CR only
 * The same eight words are in the image of SINTRAN III VSX/500 L, carved from segment
 * 044-S3IDPIT (load address 4000B): BRK0 at 006420B, one table every 10B words to BRK6 at
 * 006500B, and BRKTB at 006600B lists the seven addresses (symbols from L07 SYMBOL-1-LIST),
 * read word for word against this table on 2026-12-01. */
static const uint16_t SINTRAN_BREAK_TABLES[7][8] = {
    { 0177777, 0177777, 0177777, 0177777, 0177777, 0177777, 0177777, 0177777 },
    { 0177737, 0177777, 0000000, 0000000, 0000000, 0000000, 0000000, 0000000 },
    { 0177777, 0177777, 0045003, 0000041, 0100000, 0000011, 0177777, 0177777 },
    { 0177777, 0177777, 0177777, 0100077, 0177777, 0177777, 0177777, 0177777 },
    { 0177777, 0177777, 0077777, 0177777, 0100000, 0000037, 0100000, 0000037 },
    { 0177777, 0177777, 0000000, 0000000, 0000000, 0000000, 0000000, 0000003 },
    { 0000004, 0000000, 0000000, 0000000, 0000000, 0000000, 0000000, 0000000 },
};

bool mon_sintran_break_table_has(int32_t strategy, uint8_t ch) {
    if (strategy < 0 || strategy > 6) return false;
    ch &= 0x7F;   /* terminal input carries an even-parity bit in bit 7 */
    return (SINTRAN_BREAK_TABLES[strategy][ch / 16] >> (15 - ch % 16)) & 1u;
}

/* The break test of SINTRAN's TBREAK (L07 060-S3SECOM 026106B; NPL XC-P2-1 37.2B) for one
 * character, shared by every read: 503B and 511B on the ND-500, 1B, 21B and 313B through the
 * device's own strategy. Strategies 0 to 6 are the carved tables BRK0..BRK6 (044-S3IDPIT
 * 006420B..006500B, listed by BRKTB at 006600B); 7 and 8 the user table. */
bool mon_break_test(int32_t strategy, const BitTable128* user_table, bool eight_bit_io, uint8_t ch) {
    /* GETBIT (060-S3SECOM 026013B, NPL XC-P2-1 11.21 "A BZERO 7") clears bit 7 before it looks
     * in any table, the user's too. The 8-bit rule for a byte with bit 7 set is TBREAK's own,
     * keyed on TINFO 58BIT (mon_terminal_char_step), not on 336B function 12B (eight_bit_io):
     * on lane 2 after 336B function 12B the comma (254B) did not break on a user table with
     * bit 7 set (nd-lang probe G503Z). */
    (void)eight_bit_io;
    ch &= 0177u;

    switch (strategy) {
        case BREAK_STRAT_NONE:
            /* No break characters */
            return false;

        case BREAK_STRAT_ALL:
        case BREAK_STRAT_CONTROL:
        case BREAK_STRAT_MAC:
        case BREAK_STRAT_SYSTEM_3:
        case BREAK_STRAT_SYSTEM_4:
        case BREAK_STRAT_SYSTEM_5:
        case BREAK_STRAT_SYSTEM_6:
            /* SINTRAN's own tables BRK0..BRK6. Strategies 0, 1 and 2 also measured
             * (probe MC26): 1 breaks on CR and ctrl-A, not on letters; 2 not on space.
             * 3 to 6 measured from 503B (nd-lang probes G503S and G503Y, lane 2):
             * 3 breaks on all but the digits 1 to 9, 4 on all but space and letters,
             * 5 on control characters only (the whole line), 6 on CR only. */
            return mon_sintran_break_table_has(strategy, ch);

        case BREAK_STRAT_USER:
        case BREAK_STRAT_LAST_USER:
            /* User-defined table (7) and last user table (8) use same table */
            return user_table != NULL && bit_table_test_bit(user_table, ch);

        case BREAK_STRAT_MAX_ONLY:
            /* Strategy 9: No character breaks - only max_chars count */
            return false;

        default:
            /* Unknown strategy - use MAC */
            return (ch == BREAK_CHAR_CR || ch == BREAK_CHAR_LF ||
                    ch == BREAK_CHAR_ESC || ch == BREAK_CHAR_EOF ||
                    ch == BREAK_CHAR_END);
    }
}

bool mon_is_break_char(uint32_t device_no, uint8_t ch) {
    TerminalState* state = (device_no < MAX_TERMINAL_DEVICES)
                            ? &mon_session()->terminals[device_no]
                            : NULL;

    /* Before any SetBreak (4B) the terminal of an ND-500 program breaks on every
     * character: under SINTRAN III VSX/500 L (nd100x with its ND-5000) 313B gave
     * NoUntilBreak 1 for "QW", "AB<CR>C", "A.B;" and "ab<ctrl-A>cd" typed to a program
     * that had not called SetBreak (nd-lang probe MC26,
     * docs/measurements/moncalls-lane2-break-2026-11-30.md). */
    int32_t strategy = (state && state->initialized)
                        ? state->break_strategy
                        : BREAK_STRAT_ALL;
    return mon_break_test(strategy, state ? &state->user_break_table : NULL,
                          state != NULL && state->eight_bit_io, ch);
}

/* ============================================================
 * Echo Character Testing
 * ============================================================ */

/* The seven echo tables SINTRAN III VSX/500 L has built in, ECH0 to ECH6, eight 16-bit words
 * each, as carved from segment 044-S3IDPIT (NDInsight tools/sintran-segment-carver/versions/
 * L-VSX-500/segments, load address 4000B): ECH0 at 006510B, one table every 10B words; the table
 * of their addresses ECHTB at 006610B holds 006510B .. 006570B (symbols from L07 SYMBOL-1-LIST).
 * Character c is bit 15 - (c mod 16) of word c / 16, with bit 7 of c cleared, and a set bit
 * means NO echo (NPL XC-P2-1 GETBIT and TECHO: "IF A<0 THEN % NO ECHO"). */
static const uint16_t sintran_echo_tables[7][8] = {
    {0000000, 0000000, 0000000, 0000000, 0000000, 0000000, 0000000, 0000001}, /* ECH0 */
    {0177377, 0177777, 0000000, 0000000, 0000000, 0000000, 0000000, 0000001}, /* ECH1 */
    {0177333, 0177777, 0000000, 0000000, 0000000, 0000000, 0000000, 0000001}, /* ECH2 */
    {0177777, 0177777, 0177777, 0100077, 0177777, 0177777, 0177777, 0177777}, /* ECH3 */
    {0177777, 0177777, 0077777, 0177777, 0100000, 0000037, 0100000, 0000037}, /* ECH4 */
    {0177777, 0177777, 0000000, 0000000, 0000000, 0000000, 0000000, 0000003}, /* ECH5 */
    {0177377, 0177777, 0077777, 0177777, 0100000, 0000037, 0177777, 0177777}, /* ECH6 */
};

static bool sintran_echo_table_says_echo(int32_t strategy, uint8_t ch) {
    uint8_t c = (uint8_t)(ch & 0177u);
    uint16_t w = sintran_echo_tables[strategy][c >> 4];
    return (w & (uint16_t)(0x8000u >> (c & 017u))) == 0u;
}

/* The echo test of SINTRAN's TECHO (L07 060-S3SECOM 026031B; NPL XC-P2-1 37.2A) for one
 * character, shared by every read. Strategies 0 to 6 are the tables ECH0..ECH6, 7 and 8 the
 * user table (a set bit = no echo). */
bool mon_echo_test(int32_t strategy, const BitTable128* user_table, bool eight_bit_io, uint8_t ch) {
    /* GETBIT clears bit 7 (as mon_break_test). TECHO's own 8-bit rule (no echo for a byte with
     * bit 7 set, 026037B..026044B) is keyed on TINFO 58BIT, in mon_terminal_char_step. */
    (void)eight_bit_io;
    ch &= 0177u;

    switch (strategy) {
        case ECHO_STRAT_NONE:
            /* No echo */
            return false;

        case ECHO_STRAT_ALL:
        case ECHO_STRAT_NO_CONTROL:
        case ECHO_STRAT_MAC:
        case ECHO_STRAT_SYSTEM_3:
        case ECHO_STRAT_SYSTEM_4:
        case ECHO_STRAT_SYSTEM_5:
        case ECHO_STRAT_SYSTEM_6:
            /* Strategies 0 to 6 select SINTRAN's built-in tables ECH0 to ECH6 (ECHTB(A), NPL
             * MP-P2-N500: "USE ONE OF THE ... SYSTEM INCLUDED ECHO TABLES"). */
            return sintran_echo_table_says_echo(strategy, ch);

        case ECHO_STRAT_USER:
        case ECHO_STRAT_LAST_USER:
            /* User-defined table (7) and last user table (8) use same table.
             * IMPORTANT: Echo table has INVERTED semantics from break table!
             * bit=0 means echo, bit=1 means don't echo. */
            return user_table == NULL || !bit_table_test_bit(user_table, ch);

        default:
            /* Unknown strategy - echo all */
            return true;
    }
}

/* TECHO, carved (060-S3SECOM 026031B..026075B): a character the echo table does not echo
 * gets bit 15 (5PIP) of BRECHOFL set, unless the table is ECH0, ECH1 or ECH2 (the three
 * pool words at 026101B..026103B hold 006510B, 006520B, 006530B). TBREAK clears bit 15 again
 * when the character breaks (026213B..026217B). The terminal driver (017-S3SMPIT 055233B..
 * 055240B) then neither stores nor echoes a character with bit 15 set: it echoes BEL (7) in
 * its place and goes on with the next character. So every echo strategy but -1, 0, 1 and 2
 * (ECHOTAB 0 = no echo test at all, 026034B) drops what it does not echo. Measured from
 * 503B (nd-lang probes G503S, G503Y): 1 with echo 6 kept "A CD" and CR of "Ab1 ,.;:-+/CD". */
bool mon_echo_drops_unechoed(int32_t strategy) {
    return strategy >= ECHO_STRAT_SYSTEM_3 && strategy <= ECHO_STRAT_LAST_USER;
}

/* ============================================================
 * One typed character through the terminal driver
 * ============================================================
 *
 * Carved from SINTRAN III VSX/500 L (NDInsight tools/sintran-segment-carver/versions/L-VSX-500,
 * symbols from L07 SYMBOL-1-LIST; BRECH = BRECHOFL at -22B, DFLAG at -12B, BRKTA at -10B and
 * ECHOT at -11B from the terminal's input datafield):
 *
 *  1. The driver clears bits 0 to 2 of BRECHOFL for every character: BRECHOFL AND 177770B
 *     (017-S3SMPIT 055051B..055053B, the mask is the pool word at 055176B). Bit 15 is NOT
 *     cleared: it stays from the character before until TECHO or TBREAK clears it.
 *  2. TECHO (060-S3SECOM 026031B..026077B): no echo table (ECHOT 0, echo strategy -1): nothing.
 *     In 8-bit mode a byte with bit 7 set: nothing (026036B..026044B). A character the table
 *     does not echo: bit 15 set unless the table is ECH0, ECH1 or ECH2 (026047B..026063B). A
 *     character the table echoes: unless DFLAG bit 2 or bit 3 is set, bit 0 set and bit 15
 *     cleared (026065B..026075B); with either bit set, BRECHOFL is left as it is.
 *  3. TBREAK (026106B..026233B): when DFLAG bit 2 is set, the character breaks whatever it
 *     is: DFLAG bits 2 and 5 cleared, BRECHOFL bit 1 set and bit 0 cleared, bit 15 left
 *     (026135B..026150B). Else, with no break table nothing; with table BRK1 (BRKTA = 006430B,
 *     the pool word at 026234B) the character AND 177B is compared with 17B, 20B, 26B, 30B and
 *     32B (ctrl-O, ctrl-P, ctrl-V, ctrl-X, ctrl-Z): on a match DFLAG bit 2 is set and the
 *     character does not break (026157B..026207B). Else the table test: a break character
 *     sets bit 1 and clears bit 15 (026210B..026220B).
 *  4. The driver (017-S3SMPIT 055227B..055251B): bit 0 echoes the character; bit 15 then
 *     echoes BEL (7) and the character is neither stored nor looked at for a break; else it is
 *     stored and bit 1 ends the read.
 *
 * Measured with nd-lang probe G503C on lane 2 (break strategy 1): A ctrl-O B C D RETURN read
 * "A ctrl-O B" with B not echoed, then "CD RETURN"; with echo strategy 5 one read "ACD RETURN"
 * (ctrl-O and B both dropped, as 1 and 4 say). The 8-bit paths of TECHO (026037B..026044B) and
 * TBREAK (026111B..026134B, NPL XC-P2-1 "IF X:=TINFO BIT 58BIT AND CHARN BIT 7") are keyed on
 * TINFO bits 5 and 6 (flags->tinfo, TERM_TINFO_8BIT). The count break (026221B..026231B,
 * NPL XC-P2-1.NPL lines 73-86) is built: with a break table, a character that does not break
 * by the table breaks when NCBRK, the characters counted since the last break, reaches BRKMAX
 * (flags->brkmax, set by the ND-500 terminal read from its byte count). The driver then turns
 * its echo off as at any break (mon_terminal_input.c). Not modelled: what DFLAG bits 3 and 5
 * do elsewhere. */
static bool brk1_passes_and_arms(uint8_t ch) {
    switch (ch & 0177u) {
        case 017: case 020: case 026: case 030: case 032: return true;
        default: return false;
    }
}

MonTermChar mon_terminal_char_step(MonTermFlags* flags, int32_t break_strategy,
                                   const BitTable128* user_break_table, int32_t echo_strategy,
                                   const BitTable128* user_echo_table, bool eight_bit_io, uint8_t ch) {
    MonTermChar r = { false, false, false };
    /* TECHO 026037B and TBREAK 026111B: TINFO bit 5 (58BIT) and bit 7 of the byte. 336B
     * function 12B (eight_bit_io) is not 58BIT (TERM_TINFO_8BIT in the header). */
    const bool high_byte = (flags->tinfo & TERM_TINFO_8BIT) != 0u && (ch & 0200u) != 0u;
    (void)eight_bit_io;

    flags->brechofl &= 0177770u;                                   /* 1 */

    if (echo_strategy >= 0 && !high_byte) {                        /* 2: TECHO */
        if (!mon_echo_test(echo_strategy, user_echo_table, false, ch)) {
            if (mon_echo_drops_unechoed(echo_strategy)) flags->brechofl |= TERM_BRECH_DROP;
        } else if ((flags->dflag_line & (TERM_DFLAG_BREAK_NEXT | TERM_DFLAG_BIT3)) == 0u) {
            flags->brechofl = (uint16_t)((flags->brechofl | TERM_BRECH_ECHO) & ~TERM_BRECH_DROP);
        }
    }

    /* 3: TBREAK, the 8-bit path (026111B..026134B): without 5UMOD the byte is refused (bit 15,
     * no break, nothing more); with 5UMOD it breaks when the terminal has a break table (BRKTA
     * not 0, strategy -1 is no table); with no table it goes on to the tests below (026126B). */
    /* NCBRK (XC-P2-1.NPL lines 63, 69, 74, 80, 84): set to 0 at every break; counted up for
     * each character that has a break table and is not refused (BRECHOFL bit 15 clear,
     * 026153B), before the table test. */
    if (high_byte && (flags->tinfo & TERM_TINFO_UMOD) == 0u) {
        flags->brechofl |= TERM_BRECH_DROP;
    } else if (high_byte && break_strategy != BREAK_STRAT_NONE) {
        flags->ncbrk = 0u;                                                     /* line 63 */
        flags->brechofl = (uint16_t)((flags->brechofl | TERM_BRECH_BREAK) & ~TERM_BRECH_DROP);
    } else if (flags->dflag_line & TERM_DFLAG_BREAK_NEXT) {
        flags->ncbrk = 0u;                                                     /* line 69 */
        flags->dflag_line &= (uint16_t)~(TERM_DFLAG_BREAK_NEXT | TERM_DFLAG_BIT5);
        flags->brechofl = (uint16_t)((flags->brechofl | TERM_BRECH_BREAK) & ~TERM_BRECH_ECHO);
    } else if (break_strategy != BREAK_STRAT_NONE) {                           /* line 73 */
        if ((flags->brechofl & TERM_BRECH_DROP) == 0u) flags->ncbrk++;         /* line 74 */
        if (break_strategy == BREAK_STRAT_CONTROL && brk1_passes_and_arms(ch)) {
            flags->dflag_line |= TERM_DFLAG_BREAK_NEXT;                        /* lines 75-76 */
        } else if (mon_break_test(break_strategy, user_break_table, eight_bit_io, ch)) {
            flags->ncbrk = 0u;                                                 /* lines 79-81 */
            flags->brechofl = (uint16_t)((flags->brechofl | TERM_BRECH_BREAK) & ~TERM_BRECH_DROP);
        } else if (flags->brkmax != 0u && flags->brkmax <= flags->ncbrk) {
            /* the count break (lines 82-86, 026221B..026231B): bit 15 is left as it is */
            flags->ncbrk = 0u;
            flags->brechofl |= TERM_BRECH_BREAK;
        }
    }

    r.echo = (flags->brechofl & TERM_BRECH_ECHO) != 0u;            /* 4 */
    r.drop = (flags->brechofl & TERM_BRECH_DROP) != 0u;
    r.brk = !r.drop && (flags->brechofl & TERM_BRECH_BREAK) != 0u;
    return r;
}

/* A device number with no terminal state still has the two words, as one shared pair. */

/* The datafield record (mon_device_records.h) of device_no as session s names it: device 1 is s's own
 * terminal. NULL for a number with no record (no terminal list, a session with no terminal): then the
 * words stay in s's TerminalState, as before the record had them. */
static MonDeviceRecord* record_of(const MonSession* s, uint32_t device_no) {
    return mon_device_record(device_no == 1u ? s->terminal_no : device_no);
}

/* BRECH and DFLAG of device_no into f, from the record when there is one */
static void words_in(MonTermFlags* f, const TerminalState* t, uint32_t device_no) {
    const MonDeviceRecord* r = record_of(mon_session(), device_no);
    f->brechofl = r ? r->brech : t->brechofl;
    f->dflag_line = r ? r->dflag : t->dflag_line;
}

/* ... and back. The DFLAG bits the driver step does not model (5IESC) stay as they were. */
static void words_out(const MonTermFlags* f, TerminalState* t, uint32_t device_no) {
    MonDeviceRecord* r = record_of(mon_session(), device_no);
    if (r) {
        r->brech = f->brechofl;
        r->dflag = f->dflag_line;
    } else {
        t->brechofl = f->brechofl;
        t->dflag_line = f->dflag_line;
    }
}

MonTermChar mon_terminal_take_char(uint32_t device_no, int32_t break_strategy,
                                   const BitTable128* user_break_table, int32_t echo_strategy,
                                   const BitTable128* user_echo_table, bool eight_bit_io, uint8_t ch) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return mon_terminal_char_step(&mon_session()->no_terminal_flags, break_strategy, user_break_table,
                                      echo_strategy, user_echo_table, eight_bit_io, ch);
    }
    TerminalState* s = &mon_session()->terminals[device_no];
    MonTermFlags f = { s->brechofl, s->dflag_line, s->tinfo, s->ncbrk, s->brkmax };
    words_in(&f, s, device_no);
    MonTermChar r = mon_terminal_char_step(&f, break_strategy, user_break_table, echo_strategy,
                                           user_echo_table, eight_bit_io, ch);
    words_out(&f, s, device_no);
    s->ncbrk = f.ncbrk;
    return r;
}

MonTermFlags mon_terminal_flags_get(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) return mon_session()->no_terminal_flags;
    const TerminalState* s = &mon_session()->terminals[device_no];
    MonTermFlags f = { s->brechofl, s->dflag_line, s->tinfo, s->ncbrk, s->brkmax };
    words_in(&f, s, device_no);
    return f;
}

static MonTermChar peek_own(MonTermFlags* flags, uint32_t device_no, uint8_t ch, bool echo_test);

bool mon_terminal_peek_break(MonTermFlags* flags, uint32_t device_no, uint8_t ch) {
    return mon_terminal_peek_char(flags, device_no, ch).brk;
}

MonTermChar mon_terminal_peek_char(MonTermFlags* flags, uint32_t device_no, uint8_t ch) {
    return peek_own(flags, device_no, ch, true);
}

/* echo_test false: TECHO is not called, as with no echo table (echo strategy -1: the TECHO
 * step of mon_terminal_char_step does nothing), for TTGET with 5ALEC set. */
static MonTermChar peek_own(MonTermFlags* flags, uint32_t device_no, uint8_t ch, bool echo_test) {
    TerminalState* state = (device_no < MAX_TERMINAL_DEVICES) ? &mon_session()->terminals[device_no] : NULL;
    /* capitals come before TECHO and TBREAK; a console that converts when typed has done it */
    if (device_no == 1u && !(mon_session()->console && mon_session()->console->converts_when_typed))
        ch = mon_terminal_in_byte(mon_session(), ch);
    /* Before any SetBreak every character breaks (mon_is_break_char, probe MC26). */
    const int32_t bs = (state && state->initialized) ? state->break_strategy : BREAK_STRAT_ALL;
    const int32_t es = (state && state->initialized) ? state->echo_strategy : ECHO_STRAT_ALL;
    return mon_terminal_char_step(flags, bs, state ? &state->user_break_table : NULL,
                                  echo_test ? es : ECHO_STRAT_NONE,
                                  state ? &state->user_echo_table : NULL,
                                  state != NULL && state->eight_bit_io, ch);
}

/* NINST, the 503B worker of SINTRAN III VSX/500 L (026-S3IMPIT 141360B..141512B), sets the
 * terminal's own break table BRKTA (datafield -10B) from the low 16 bits of BreakStrat (message
 * word 111B): 177777B (-1) gives no table (BRKTA 0); a value below 11B by an unsigned compare
 * (SKP IF DA MLST ST at 141370B) gives a table: 7 copies the four words into the datafield's own
 * table (-34B) and points there, 8 points there without a copy, 0 to 6 take BRKTB(n) (006600B);
 * any other value, 9 and up and the negative values but -1, leaves BRKTA as it was. EchoStrat
 * (word 113B) the same way for ECHOT (-11B), with ECHTB (006610B) and the table at -44B
 * (141450B..141512B). The table stays the terminal's after the read (nd-lang probe G503K on
 * lane 2: a 503B with 9 after 4B SetBreak 0 read one byte). Before anything set a table the
 * terminal breaks on every character (probe MC26), as mon_is_break_char says. */
static int32_t table_from_read(uint16_t v, int32_t old) {
    if (v == 0177777u) return -1;
    if (v < 9u) return (int32_t)v;
    return old;
}

void mon_terminal_tables_from_read(uint32_t device_no, int32_t break_strategy,
                                   const uint32_t* break_words, int32_t echo_strategy,
                                   const uint32_t* echo_words) {
    if (device_no >= MAX_TERMINAL_DEVICES) return;
    TerminalState* s = &mon_session()->terminals[device_no];
    if (!s->initialized) {
        s->initialized = true;
        s->break_strategy = BREAK_STRAT_ALL;
        s->echo_strategy = ECHO_STRAT_ALL;
    }
    s->break_strategy = table_from_read((uint16_t)break_strategy, s->break_strategy);
    if ((uint16_t)break_strategy == BREAK_STRAT_USER && break_words != NULL) {
        bit_table_from_words(&s->user_break_table, break_words, 4);
    }
    s->echo_strategy = table_from_read((uint16_t)echo_strategy, s->echo_strategy);
    if ((uint16_t)echo_strategy == ECHO_STRAT_USER && echo_words != NULL) {
        bit_table_from_words(&s->user_echo_table, echo_words, 4);
    }
}

bool mon_terminal_take_break(uint32_t device_no, uint8_t ch) {
    return mon_terminal_take_own_char(device_no, ch).brk;
}

static MonTermChar take_own(uint32_t device_no, uint8_t ch, bool echo_test) {
    MonTermFlags f = mon_terminal_flags_get(device_no);
    const MonTermChar tc = peek_own(&f, device_no, ch, echo_test);
    if (device_no < MAX_TERMINAL_DEVICES) {
        words_out(&f, &mon_session()->terminals[device_no], device_no);
        mon_session()->terminals[device_no].ncbrk = f.ncbrk;
    } else {
        mon_session()->no_terminal_flags = f;
    }
    return tc;
}

MonTermChar mon_terminal_take_own_char(uint32_t device_no, uint8_t ch) {
    return take_own(device_no, ch, true);
}

MonTermChar mon_terminal_take_own_char_no_echo(uint32_t device_no, uint8_t ch) {
    return take_own(device_no, ch, false);
}

void mon_terminal_set_brkmax(uint32_t device_no, uint16_t brkmax) {
    if (device_no >= MAX_TERMINAL_DEVICES) return;
    mon_session()->terminals[device_no].brkmax = brkmax;
}

bool mon_should_echo_char(uint32_t device_no, uint8_t ch) {
    TerminalState* state = (device_no < MAX_TERMINAL_DEVICES)
                            ? &mon_session()->terminals[device_no]
                            : NULL;

    /* Use "echo all" as default if no state initialized */
    int32_t strategy = (state && state->initialized)
                        ? state->echo_strategy
                        : ECHO_STRAT_ALL;
    return mon_echo_test(strategy, state ? &state->user_echo_table : NULL,
                         state != NULL && state->eight_bit_io, ch);
}

/* ============================================================
 * Strategy Getters
 * ============================================================ */

int32_t mon_get_break_strategy(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return BREAK_STRAT_MAC;  /* Default */
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return state->initialized ? state->break_strategy : BREAK_STRAT_MAC;
}

int32_t mon_get_echo_strategy(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return ECHO_STRAT_ALL;  /* Default */
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return state->initialized ? state->echo_strategy : ECHO_STRAT_ALL;
}

uint32_t mon_get_max_chars(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;  /* No limit */
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return state->max_chars;
}

/* ============================================================
 * User Table Management (for DVINST)
 * ============================================================ */

void mon_update_user_break_table(uint32_t device_no, const uint32_t* words) {
    if (device_no >= MAX_TERMINAL_DEVICES || words == NULL) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    bit_table_from_words(&state->user_break_table, words, 4);
}

void mon_update_user_echo_table(uint32_t device_no, const uint32_t* words) {
    if (device_no >= MAX_TERMINAL_DEVICES || words == NULL) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    bit_table_from_words(&state->user_echo_table, words, 4);
}

const BitTable128* mon_get_user_break_table(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return &state->user_break_table;
}

const BitTable128* mon_get_user_echo_table(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return &state->user_echo_table;
}

/* ============================================================
 * 8-bit I/O Mode (336B function 12B - "Set/reset 8-bit unmodified
 * input and output", ND-860228.2 EN p504. NOT function 112B, which
 * is "set half or full duplex".)
 * ============================================================ */

void mon_set_eight_bit_io(uint32_t device_no, bool enabled) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->eight_bit_io = enabled;
    mon_log(MON_LOG_DEBUG, "8-bit I/O mode %s for device %u",
            enabled ? "enabled" : "disabled", device_no);
}

bool mon_get_eight_bit_io(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    return state->eight_bit_io;
}

/* ============================================================
 * Stop on a full page: the terminal driver's SCREEN word (header)
 * ============================================================ */

/* TERMO bit 2 sets SCREEN to 1, else to 0 (MP-P2-TAD.NPL 074572B..074574B: "0=:OTAD.SCREEN;
 * IF D BIT 2 THEN MIN X.SCREEN"; and 41OTAD.SCREEN >< 0 is read back as bit 2, RP-P2-TAD.NPL
 * 120242B). */
static void page_mode(TerminalState* t, int32_t mode) {
    t->page_screen = (mode & 4) ? 1 : 0;
}

bool mon_terminal_page_input(uint8_t byte) {
    TerminalState* t = &mon_session()->terminals[1];
    /* 13-MRES-SINI.NPL 110065B..110105B (MP-P2-TERM-DRIV.NPL 054731B..054751B the same):
     *   IF X><0 AND X.SCREEN><0 THEN 1=:X.SCREEN; IF LAST=0 THEN IF FLAGB NBIT 5LCHAR GO RETURN;
     *   IF CESCP SHZ-10><0 GO RETURN FI FI
     * The count starts again on every typed byte, the escape character too (this comes before
     * CALL ESCAPE at 110112B). A NUL ("IGNORE TAPE-FEED?") is thrown away unless FLAGB bit 5LCHAR
     * is set and the escape word's high byte is 0. 5LCHAR is not modelled: on lane 2's terminal 1
     * the NUL was not echoed and not read (nd-lang page-stop-lane2-2026-12-09.md), so it is
     * taken as clear (ndmonlib BUGS.md M96). */
    if (t->page_screen == 0) return false;
    t->page_screen = 1;
    return byte == 0u;
}

/* A byte the driver sends itself (the BEL at a full page): to the console as other output. */
static void page_send(ConsoleIO* con, uint8_t byte) {
    mon_console_ring_put(byte);
    if (con && con->write_char) {
        con->write_char(con->context, byte);
    } else {
        putchar(byte);
    }
}

/* Waits for a byte typed at the own terminal while the output is stopped; the input driver step
 * of that byte (mon_terminal_page_input) sets SCREEN to 1. A NUL that is the only byte waiting is
 * taken away, as the driver throws it away. Returns false when no byte can be waited for: no
 * console, a console that cannot wait for a new byte, or a line that has ended. */
static bool page_wait(ConsoleIO* con) {
    uint8_t seen[256];
    size_t before = 0;
    size_t now;
    int ok;
    if (!con) return false;
    if (con->peek_waiting) before = con->peek_waiting(con->context, seen, sizeof seen);
    if (con->wait_for_new_input) {
        ok = con->wait_for_new_input(con->context);
    } else if (before == 0u && con->wait_for_input) {
        ok = con->wait_for_input(con->context);
    } else {
        return false;
    }
    if (!ok) return false;
    if (con->peek_waiting) {
        now = con->peek_waiting(con->context, seen, sizeof seen);
        if (now <= before || before >= sizeof seen) return true;   /* looks again */
        if (mon_terminal_page_input(seen[before]) && before == 0u && con->read_char)
            (void)con->read_char(con->context);
        return true;
    }
    if (con->peek_char) {
        const int ch = con->peek_char(con->context);
        if (ch >= 0 && mon_terminal_page_input((uint8_t)ch) && con->read_char)
            (void)con->read_char(con->context);
    }
    return true;
}

void mon_terminal_page_before(void) {
    TerminalState* t = &mon_session()->terminals[1];
    ConsoleIO* con;
    if (t->page_screen == 0) return;
    con = mon_file_table_get_console();
    for (;;) {
        /* 13-MRES-SINI.NPL 111107B..111121B: IF SCREEN><0 THEN IF A>24 THEN 207; CALL OOAPD;
         * ...; -1=:SCREEN FI; IF A<0 GO FAR OUT FI. 24B = 20: after 20 line feeds the BEL goes
         * out (207 is BEL with its parity bit; the terminal shows 7) and the output stops. */
        if (t->page_screen > 024) {
            t->page_screen = -1;
            page_send(con, 7u);
        }
        if (t->page_screen > 0) return;
        /* Stopped (OUT: the driver sends nothing until a typed byte sets SCREEN to 1). */
        if (!page_wait(con)) {
            /* No byte can come to this console: SINTRAN III would stay stopped. The output goes
             * on instead of hanging the caller for ever (ndmonlib BUGS.md M96). */
            mon_log(MON_LOG_WARN, "stop on a full page: no typed byte can come to this console; "
                                  "the output goes on");
            t->page_screen = 1;
            return;
        }
    }
}

void mon_terminal_page_after(uint8_t byte) {
    TerminalState* t = &mon_session()->terminals[1];
    /* 13-MRES-SINI.NPL 111150B..111157B: IF T:=SCREEN>0 THEN IF =12 THEN MIN SCREEN FI;
     * IF =14 THEN T+24=:SCREEN FI. A line feed counts; a form feed makes the next byte stop
     * (T is SCREEN here, so SCREEN+20 is past 24B). Bit 7 is the parity bit, not looked at. */
    if (t->page_screen <= 0) return;
    if ((byte & 0x7Fu) == 012u) t->page_screen++;
    else if ((byte & 0x7Fu) == 014u) t->page_screen = (int16_t)(t->page_screen + 024);
}

void mon_terminal_put_byte(uint32_t device_no, uint8_t byte) {
    /* Not in 8-bit unmodified mode: bit 7 is the parity bit SINTRAN III sets on output, and
     * the terminal shows bits 0-6 (see the header). */
    if (!mon_get_eight_bit_io(device_no)) {
        byte &= 0x7Fu;
    }
    mon_terminal_page_before();
    mon_console_ring_put(byte);
    ConsoleIO* console = mon_file_table_get_console();
    if (console && console->write_char) {
        console->write_char(console->context, byte);
    } else {
        putchar(byte);
    }
    mon_terminal_page_after(byte);
}

void mon_terminal_echo_byte(uint32_t device_no, uint8_t byte) {
    ConsoleIO* console = mon_file_table_get_console();
    if (!console || !console->write_echo) {
        mon_terminal_put_byte(device_no, byte);
        return;
    }
    /* the same bit 7 rule as mon_terminal_put_byte */
    if (!mon_get_eight_bit_io(device_no)) byte &= 0x7Fu;
    /* the echo goes out through the output driver too, and counts (TFECHO, MP-P2-TERM-DRIV.NPL
     * 060236B..060331B): the echoed line feed of RETURN is the first of the 20 lines on lane 2 */
    mon_terminal_page_before();
    mon_console_ring_put(byte);
    console->write_echo(console->context, byte);
    mon_terminal_page_after(byte);
}

static MonTerminalOutputFn g_terminal_output = NULL;
static void* g_terminal_output_host = NULL;

void mon_set_terminal_output(MonTerminalOutputFn fn, void* host) {
    g_terminal_output = fn;
    g_terminal_output_host = host;
}

/* The place of a terminal in the system's list, or -1. */
static int terminal_place(uint32_t device_no) {
    const MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->terminal_count; i++) {
        if (sys->terminals[i] == device_no) return (int)i;
    }
    return -1;
}

static MonSession* listed_at(uint32_t device_no) {
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->terminal_no == device_no) return o;
    }
    return NULL;
}

MonOutResult mon_terminal_put_other(MonContext* ctx, uint32_t device_no, const uint8_t* bytes, size_t count) {
    const bool error_device = device_no == 2u && mon_session()->terminal_no > 1u;
    uint32_t no = device_no;
    uint8_t out[256];
    MonSession* to;
    MonTerminalOutputFn fn;
    void* host;
    if (error_device) {
        no = 1u;
    } else if (!mon_is_other_terminal(device_no)) {
        return MON_OUT_NOT_OTHER;
    } else if (mon_device_holder(device_no, IO_FLAG_OUTPUT) != mon_session()) {
        return MON_OUT_REFUSED;
    }
    to = listed_at(no);
    {
        MonSessionHooks hooks;
        if (to) {
            mon_session_hooks_of(to, &hooks); /* its own, else the host table's (mon_host_services.h) */
        } else {
            memset(&hooks, 0, sizeof hooks);
        }
        fn = hooks.terminal_output ? hooks.terminal_output : g_terminal_output;
        host = hooks.terminal_output ? hooks.host : g_terminal_output_host;
    }
    if (!fn) {
        mon_request_halt(ctx, "output to another terminal: the host has no way to its window");
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
        return MON_OUT_STOPPED;
    }
    while (count > 0u) {
        const size_t n = count < sizeof out ? count : sizeof out;
        for (size_t i = 0; i < n; i++) {
            /* bit 7 as the receiving terminal's own programs send it (inference: the parity is its
             * driver's; no 8-bit receiver was measured) */
            out[i] = to && to->terminals[1].eight_bit_io ? bytes[i] : (uint8_t)(bytes[i] & 0x7Fu);
            if (to) to->console_out[to->console_out_count++ % MON_CONSOLE_RING] = out[i];
        }
        fn(host, (uint16_t)no, out, n);
        bytes += n;
        count -= n;
    }
    return MON_OUT_DONE;
}

MonResult mon_terminal_put_plain(MonContext* ctx, uint32_t device_no, const char* call, int reserved_error) {
    static char why[160];
    const MonSession* holder = mon_device_holder(device_no, IO_FLAG_OUTPUT);
    if (ctx->caller_nd100) {
        snprintf(why, sizeof why, "%s to logical device %oB from an ND-100 program: not measured", call, device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
        return MON_ERROR;
    }
    if (holder == NULL) {
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B: DEV504, all five calls */
        return MON_ERROR;
    }
    if (holder != mon_session()) {
        snprintf(why, sizeof why, "%s to logical device %oB reserved by another program: not measured", call, device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
        return MON_ERROR;
    }
    if (reserved_error != 0) {
        mon_set_error(ctx, reserved_error);   /* 240B for 22B and 24B: DEV504 */
        return MON_ERROR;
    }
    snprintf(why, sizeof why, "%s to logical device %oB: reserved, but there is no such device here", call, device_no);
    mon_request_halt(ctx, why);
    mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
    return MON_ERROR;
}

bool mon_terminal_type_of_set(uint32_t device_no, int32_t type) {
    MonDeviceRecord* r = mon_device_record(device_no);
    if (!r) return false;
    r->cttyp = type;
    return true;
}

bool mon_terminal_type_free_set(uint32_t device_no, int32_t type) {
    return mon_terminal_type_of_set(device_no, type);
}

int32_t mon_terminal_type_free(uint32_t device_no) {
    const MonDeviceRecord* r = mon_device_record(device_no);
    return r ? r->cttyp : 0;
}

int mon_terminal_mode_other(uint32_t device_no, int32_t* mode) {
    if (terminal_place(device_no) < 0) return -1;
    const MonSession* to = listed_at(device_no);
    if (!to) return 0;
    *mode = to->terminals[1].terminal_mode;
    return 1;
}

void mon_terminal_mode_of(uint32_t device_no, int32_t mode) {
    const uint32_t no = device_no == 1u ? mon_session()->terminal_no : device_no;
    MonSession* to = device_no == 1u ? mon_session() : listed_at(no);
    const int at = terminal_place(no);
    if (to) {
        to->terminals[1].initialized = true;
        to->terminals[1].terminal_mode = mode;
        page_mode(&to->terminals[1], mode);
        mon_console_capitals_now(to);
    }
    if (at >= 0 && (!to || to->listed)) mon_device_record(no)->mode = mode;
}

uint8_t mon_capital_when_typed(uint8_t byte, bool on, uint8_t escape, bool even_parity) {
    const uint8_t c = byte & 0x7Fu;
    if (!on || c <= 0140u || c >= 0176u || c == (escape & 0x7Fu)) return byte;
    byte &= (uint8_t)~040u;
    return even_parity ? (uint8_t)mon_even_parity(byte) : byte;
}

static uint8_t escape_in_force(const TerminalState* t) {
    return t->escape_set ? (uint8_t)(t->escape_char & 0x7Fu) : 033u;
}

uint8_t mon_terminal_in_byte(const MonSession* s, uint8_t byte) {
    const MonSession* of = s ? s : &mon_system()->console;
    const TerminalState* t = &of->terminals[1];
    return mon_capital_when_typed(byte, (t->terminal_mode & 1) != 0, escape_in_force(t),
                                  of->console && of->console->even_parity);
}

void mon_console_capitals_now(MonSession* s) {
    const MonSession* of = s ? s : mon_session();
    if (!of || !of->console || !of->console->capitals_changed) return;
    const TerminalState* t = &of->terminals[1];
    of->console->capitals_changed(of->console->context, (t->terminal_mode & 1) != 0, escape_in_force(t));
}

/* ============================================================
 * SINTRAN terminal type (16B MGTTY reads, 17B MSTTY / 336B 101B write)
 *
 * On a real system the terminal type lives in SINTRAN's per-terminal
 * datafield and is set with the @SET-TERMINAL-TYPE command. It is
 * SINTRAN state, not a property of the program.
 *
 * 0 means NOT SET. A program that needs VTM and reads 0 will ASK the
 * user ("Terminal type 000 is unknown. / What is your terminal type?").
 * That is correct SINTRAN behaviour - do NOT treat it as a defect and
 * do NOT paper over it by inventing a type inside MGTTY.
 * ============================================================ */

/* The wrapper of the record (mon_device_records.h): device 1 is the served session's own terminal. A
 * device that is no terminal of the list keeps no type (the record lookup gives NULL). */
void mon_set_terminal_type(uint32_t device_no, int32_t type) {
    const uint32_t lu = device_no == 1u ? mon_session()->terminal_no : device_no;
    if (!mon_terminal_type_of_set(lu, type)) return;
    mon_log(MON_LOG_DEBUG, "Terminal type set to %d for device %u", type, device_no);
}

int32_t mon_get_terminal_type(uint32_t device_no) {
    return mon_terminal_type_free(device_no == 1u ? mon_session()->terminal_no : device_no);
}

/* TERMO (52B) terminal mode bits: the capital letters are in force (mon_terminal_in_byte), and so is
 * the stop on a full page (page_mode, mon_terminal_page_before); CR delay and auto-logout are kept
 * only. */
void mon_set_terminal_mode(uint32_t device_no, int32_t mode) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->terminal_mode = mode;
    page_mode(state, mode);
    if (device_no == 1u) mon_console_capitals_now(mon_session());
    mon_log(MON_LOG_DEBUG, "Terminal mode set to %d for device %u", mode, device_no);
}

int32_t mon_get_terminal_mode(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;
    }
    return mon_session()->terminals[device_no].terminal_mode;
}

/* ESCAPE control (SINTRAN DFLAG.5IESC): bit 5IESC of the terminal's record, set == ESCAPE off; a
 * number with no record keeps it in the session's escape_inhibited (record_of). */
void mon_escape_enabled_of(MonSession* s, uint32_t device_no, bool enabled) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &s->terminals[device_no];
    MonDeviceRecord* r = record_of(s, device_no);
    state->initialized = true;
    /* SINTRAN III's driver looks at 5IESC when a byte is TYPED (CALL ESCAPE, MP-P2-TERM-DRIV 054756B, on
     * every byte as it comes in): an ESCAPE typed while the bit is set is stored as an ordinary 33B and a
     * later read gives that byte even after the bit is cleared (lane 2, nd-lang
     * docs/measurements/escape-during-323b-loop-lane2-2026-12-12.md, PESS traced: SE000033). Here typed
     * bytes wait in the console until something moves them in (mon_tin_arrive), so the bytes typed while
     * escape was off are moved into the buffer, by the rule of that time, before escape goes on again.
     * Only for the served session's own terminal, whose console this is. */
    if (enabled && device_no == 1u && s == mon_session() && !mon_escape_enabled_in(s, device_no)) mon_tin_arrive();
    /* The other way: bytes typed while escape was on, still in the console when it goes off, are moved
     * in by the rule of that time; mon_tin_arrive stops at an escape character, which was a break when
     * it was typed and stays one (tin_escape_typed_on; lane 2 broke the program when it was typed). */
    if (!enabled && device_no == 1u && s == mon_session() && mon_escape_enabled_in(s, device_no)) {
        mon_tin_arrive();
        ConsoleIO* c = mon_file_table_get_console();
        const int next = (c && c->peek_char) ? c->peek_char(c->context) : -1;
        if (next >= 0 && mon_is_escape_break(device_no, (uint8_t)next)) s->tin_escape_typed_on = true;
    }
    if (r) {
        r->dflag = (uint16_t)(enabled ? (r->dflag & ~MON_DFLAG_5IESC) : (r->dflag | MON_DFLAG_5IESC));
    } else {
        state->escape_inhibited = !enabled;
    }
    mon_log(MON_LOG_DEBUG, "ESCAPE %s for device %u",
            enabled ? "enabled (EESCF)" : "disabled (DESCF)", device_no);
}

void mon_set_escape_enabled(uint32_t device_no, bool enabled) {
    mon_escape_enabled_of(mon_session(), device_no, enabled);
}

bool mon_escape_enabled_in(const MonSession* s, uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    const MonDeviceRecord* r = record_of(s, device_no);
    if (r) return (r->dflag & MON_DFLAG_5IESC) == 0u;
    return !s->terminals[device_no].escape_inhibited;
}

bool mon_get_escape_enabled(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    /* Default 0 -> escape ENABLED, per SINTRAN. */
    const MonDeviceRecord* r = record_of(mon_session(), device_no);
    if (r) return (r->dflag & MON_DFLAG_5IESC) == 0u;
    return !mon_session()->terminals[device_no].escape_inhibited;
}

void mon_set_escape_char(uint32_t device_no, uint8_t ch) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->escape_set = true;
    state->escape_char = ch;
    if (device_no == 1u) mon_console_capitals_now(mon_session());
}

uint8_t mon_get_escape_char(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return TERM_DEFAULT_ESCAPE_CHAR;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    /* memset leaves escape_char 0; report the SINTRAN default until set. */
    return state->escape_set ? state->escape_char : TERM_DEFAULT_ESCAPE_CHAR;
}

void mon_set_local_char(uint32_t device_no, uint8_t ch) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->local_set = true;
    state->local_char = ch;
}

int mon_get_local_char(uint32_t device_no, uint8_t* ch) {
    if (device_no >= MAX_TERMINAL_DEVICES || !mon_session()->terminals[device_no].local_set) {
        return 0;
    }
    *ch = mon_session()->terminals[device_no].local_char;
    return 1;
}

bool mon_is_escape_break(uint32_t device_no, uint8_t ch) {
    const bool typed_on = device_no == 1u && mon_session()->tin_escape_typed_on;
    return (mon_get_escape_enabled(device_no) || typed_on) &&
           ch == mon_get_escape_char(device_no);
}

void mon_set_escape_local_off(uint32_t device_no, bool off) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->escape_local_off = off;
}

bool mon_get_escape_local_off(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    return mon_session()->terminals[device_no].escape_local_off;
}

void mon_set_continue_after_errors(uint32_t device_no, bool on) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->continue_after_errors = on;
}

bool mon_get_continue_after_errors(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    return mon_session()->terminals[device_no].continue_after_errors;
}

void mon_set_local_handler(uint32_t device_no, bool enabled, uint16_t address) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->local_handler_enabled = enabled;
    if (enabled) {
        state->local_handler_address = address; /* NPL ELOFU: ZAREG=:X.LUSADD; DLOFU leaves LUSADD */
    }
}

bool mon_get_local_handler_enabled(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    return mon_session()->terminals[device_no].local_handler_enabled;
}

uint16_t mon_get_local_handler_address(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0u;
    }
    return mon_session()->terminals[device_no].local_handler_address;
}

/* USER-DEFINED escape handler (MON 405B USTRK / 300B EUSEL / 301B DUSEL).
 * enabled + address are recorded; the async ESCAPE->transfer is not delivered. */
void mon_set_user_escape_handler(uint32_t device_no, bool enabled, uint32_t address) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &mon_session()->terminals[device_no];
    state->initialized = true;
    state->user_escape_enabled = enabled;
    /* Keep the address when disabling too, so a re-enable without a fresh
     * address behaves like SINTRAN's last handler. */
    if (enabled || address != 0) {
        state->user_escape_address = address;
        state->user_escape_set = true;
    }
    mon_log(MON_LOG_DEBUG, "user escape %s, handler 0%o for device %u",
            enabled ? "ON" : "OFF", address, device_no);
}

bool mon_get_user_escape_enabled(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    return mon_session()->terminals[device_no].user_escape_enabled;
}

uint32_t mon_get_user_escape_address(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;
    }
    return mon_session()->terminals[device_no].user_escape_address;
}

/* ============================================================
 * No Wait on terminal input (36B NoWaitSwitch, 307B TerminalNoWait)
 * ============================================================ */

/* Measured under SINTRAN III (nd-lang probe MC27): with No Wait on, 1B InByte with nothing
 * typed takes the error return with error code 3 in place of waiting. */
void mon_set_input_no_wait(uint32_t device_no, bool on) {
    if (device_no < MAX_TERMINAL_DEVICES) mon_session()->input_no_wait[device_no] = on;
}

bool mon_is_input_no_wait(uint32_t device_no) {
    return device_no < MAX_TERMINAL_DEVICES && mon_session()->input_no_wait[device_no];
}

int mon_even_parity(uint8_t b) {
    int v = b & 0x7F, n = 0;
    for (int i = 0; i < 7; i++) n += (v >> i) & 1;
    return (n & 1) ? (v | 0x80) : v;
}
