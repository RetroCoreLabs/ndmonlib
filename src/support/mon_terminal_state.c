/*
 * Terminal State Management Implementation
 *
 * Manages per-device break/echo settings for SINTRAN III terminal I/O.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_terminal_state.h"
#include "mon.h"
#include "mon_file_table.h"
#include <stdio.h>
#include <string.h>

/* Static state for all devices */
static TerminalState terminal_states[MAX_TERMINAL_DEVICES];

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

static bool input_no_wait[MAX_TERMINAL_DEVICES];

/* UEDAT (see mon_terminal_state.h): all 0 at the start, as measured after log in. */
static uint16_t ue_data[MON_UE_DATA_WORDS];

void mon_ue_data_get(uint16_t words[MON_UE_DATA_WORDS]) {
    memcpy(words, ue_data, sizeof(ue_data));
}

void mon_ue_data_put(const uint16_t words[MON_UE_DATA_WORDS]) {
    memcpy(ue_data, words, sizeof(ue_data));
}

void mon_terminal_state_init(void) {
    memset(terminal_states, 0, sizeof(terminal_states));
    memset(input_no_wait, 0, sizeof(input_no_wait));
    memset(ue_data, 0, sizeof(ue_data));
    mon_log(MON_LOG_INFO, "Terminal state table initialized");
}

void mon_terminal_state_reset(void) {
    mon_terminal_state_init();
}

/* ============================================================
 * Terminal State Access
 * ============================================================ */

TerminalState* mon_terminal_state_get(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    return &terminal_states[device_no];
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

    TerminalState* state = &terminal_states[device_no];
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

    TerminalState* state = &terminal_states[device_no];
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
 *   BRK6 CR only */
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

bool mon_is_break_char(uint32_t device_no, uint8_t ch) {
    TerminalState* state = (device_no < MAX_TERMINAL_DEVICES)
                            ? &terminal_states[device_no]
                            : NULL;

    /* 8-bit I/O mode special handling:
     * If enabled and character is >= 128, check if bit 7 (BEL char) is set
     * in the break table. If so, all high-bit characters cause break. */
    if (state && state->eight_bit_io && ch >= 128) {
        if (bit_table_test_bit(&state->user_break_table, 7)) {
            return true;  /* All high-bit chars break */
        }
        /* Otherwise, high-bit chars don't break (fall through to false) */
        return false;
    }

    /* Before any SetBreak (4B) the terminal of an ND-500 program breaks on every
     * character: under SINTRAN III VSX/500 L (nd100x with its ND-5000) 313B gave
     * NoUntilBreak 1 for "QW", "AB<CR>C", "A.B;" and "ab<ctrl-A>cd" typed to a program
     * that had not called SetBreak (nd-lang probe MC26,
     * docs/measurements/moncalls-lane2-break-2026-11-30.md). */
    int32_t strategy = (state && state->initialized)
                        ? state->break_strategy
                        : BREAK_STRAT_ALL;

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
             * (probe MC26): 1 breaks on CR and ctrl-A, not on letters; 2 not on space. */
            return mon_sintran_break_table_has(strategy, ch);

        case BREAK_STRAT_USER:
        case BREAK_STRAT_LAST_USER:
            /* User-defined table (7) and last user table (8) use same table */
            if (state) {
                return bit_table_test_bit(&state->user_break_table, ch);
            }
            return false;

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

bool mon_should_echo_char(uint32_t device_no, uint8_t ch) {
    TerminalState* state = (device_no < MAX_TERMINAL_DEVICES)
                            ? &terminal_states[device_no]
                            : NULL;

    /* 8-bit I/O mode special handling:
     * If enabled and character is >= 128, check if bit 7 (BEL char) is set
     * in the echo table. If so, all high-bit characters are echoed. */
    if (state && state->eight_bit_io && ch >= 128) {
        if (bit_table_test_bit(&state->user_echo_table, 7)) {
            return true;  /* All high-bit chars echoed */
        }
        /* Otherwise, high-bit chars not echoed */
        return false;
    }

    /* Use "echo all" as default if no state initialized */
    int32_t strategy = (state && state->initialized)
                        ? state->echo_strategy
                        : ECHO_STRAT_ALL;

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
            if (state) {
                return !bit_table_test_bit(&state->user_echo_table, ch);
            }
            return true;

        default:
            /* Unknown strategy - echo all */
            return true;
    }
}

/* ============================================================
 * Strategy Getters
 * ============================================================ */

int32_t mon_get_break_strategy(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return BREAK_STRAT_MAC;  /* Default */
    }
    TerminalState* state = &terminal_states[device_no];
    return state->initialized ? state->break_strategy : BREAK_STRAT_MAC;
}

int32_t mon_get_echo_strategy(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return ECHO_STRAT_ALL;  /* Default */
    }
    TerminalState* state = &terminal_states[device_no];
    return state->initialized ? state->echo_strategy : ECHO_STRAT_ALL;
}

uint32_t mon_get_max_chars(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;  /* No limit */
    }
    TerminalState* state = &terminal_states[device_no];
    return state->max_chars;
}

/* ============================================================
 * User Table Management (for DVINST)
 * ============================================================ */

void mon_update_user_break_table(uint32_t device_no, const uint32_t* words) {
    if (device_no >= MAX_TERMINAL_DEVICES || words == NULL) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    bit_table_from_words(&state->user_break_table, words, 4);
}

void mon_update_user_echo_table(uint32_t device_no, const uint32_t* words) {
    if (device_no >= MAX_TERMINAL_DEVICES || words == NULL) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    bit_table_from_words(&state->user_echo_table, words, 4);
}

const BitTable128* mon_get_user_break_table(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    TerminalState* state = &terminal_states[device_no];
    return &state->user_break_table;
}

const BitTable128* mon_get_user_echo_table(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return NULL;
    }
    TerminalState* state = &terminal_states[device_no];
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
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    state->eight_bit_io = enabled;
    mon_log(MON_LOG_DEBUG, "8-bit I/O mode %s for device %u",
            enabled ? "enabled" : "disabled", device_no);
}

bool mon_get_eight_bit_io(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    TerminalState* state = &terminal_states[device_no];
    return state->eight_bit_io;
}

void mon_terminal_put_byte(uint32_t device_no, uint8_t byte) {
    /* Not in 8-bit unmodified mode: bit 7 is the parity bit SINTRAN III sets on output, and
     * the terminal shows bits 0-6 (see the header). */
    if (!mon_get_eight_bit_io(device_no)) {
        byte &= 0x7Fu;
    }
    ConsoleIO* console = mon_file_table_get_console();
    if (console && console->write_char) {
        console->write_char(console->context, byte);
    } else {
        putchar(byte);
    }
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

void mon_set_terminal_type(uint32_t device_no, int32_t type) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    state->terminal_type = type;
    mon_log(MON_LOG_DEBUG, "Terminal type set to %d for device %u", type, device_no);
}

int32_t mon_get_terminal_type(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;
    }
    return terminal_states[device_no].terminal_type;
}

/* TERMO (52B) terminal mode bits. Stored for round-trip only - the emulated
 * console does not implement page-stop, uppercase conversion, CR delay or
 * auto-logout. */
void mon_set_terminal_mode(uint32_t device_no, int32_t mode) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    state->terminal_mode = mode;
    mon_log(MON_LOG_DEBUG, "Terminal mode set to %d for device %u", mode, device_no);
}

int32_t mon_get_terminal_mode(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;
    }
    return terminal_states[device_no].terminal_mode;
}

/* ESCAPE control (SINTRAN DFLAG.5IESC). escape_inhibited == !enabled. */
void mon_set_escape_enabled(uint32_t device_no, bool enabled) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    state->escape_inhibited = !enabled;  /* 5IESC set == escape disabled */
    mon_log(MON_LOG_DEBUG, "ESCAPE %s for device %u",
            enabled ? "enabled (EESCF)" : "disabled (DESCF)", device_no);
}

bool mon_get_escape_enabled(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return false;
    }
    /* Default (memset) escape_inhibited == 0 -> escape ENABLED, per SINTRAN. */
    return !terminal_states[device_no].escape_inhibited;
}

void mon_set_escape_char(uint32_t device_no, uint8_t ch) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
    state->initialized = true;
    state->escape_set = true;
    state->escape_char = ch;
}

uint8_t mon_get_escape_char(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return TERM_DEFAULT_ESCAPE_CHAR;
    }
    TerminalState* state = &terminal_states[device_no];
    /* memset leaves escape_char 0; report the SINTRAN default until set. */
    return state->escape_set ? state->escape_char : TERM_DEFAULT_ESCAPE_CHAR;
}

bool mon_is_escape_break(uint32_t device_no, uint8_t ch) {
    return mon_get_escape_enabled(device_no) &&
           ch == mon_get_escape_char(device_no);
}

/* USER-DEFINED escape handler (MON 405B USTRK / 300B EUSEL / 301B DUSEL).
 * enabled + address are recorded; the async ESCAPE->transfer is not delivered. */
void mon_set_user_escape_handler(uint32_t device_no, bool enabled, uint32_t address) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return;
    }
    TerminalState* state = &terminal_states[device_no];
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
    return terminal_states[device_no].user_escape_enabled;
}

uint32_t mon_get_user_escape_address(uint32_t device_no) {
    if (device_no >= MAX_TERMINAL_DEVICES) {
        return 0;
    }
    return terminal_states[device_no].user_escape_address;
}

/* ============================================================
 * No Wait on terminal input (36B NoWaitSwitch, 307B TerminalNoWait)
 * ============================================================ */

/* Measured under SINTRAN III (nd-lang probe MC27): with No Wait on, 1B InByte with nothing
 * typed takes the error return with error code 3 in place of waiting. */
void mon_set_input_no_wait(uint32_t device_no, bool on) {
    if (device_no < MAX_TERMINAL_DEVICES) input_no_wait[device_no] = on;
}

bool mon_is_input_no_wait(uint32_t device_no) {
    return device_no < MAX_TERMINAL_DEVICES && input_no_wait[device_no];
}
