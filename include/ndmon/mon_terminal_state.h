/*
 * Terminal State Management for SINTRAN III MON Calls
 *
 * Manages per-device break/echo settings for terminal I/O operations.
 * Used by SetBreak (MON 4B), SetEcho (MON 3B), and DVINST (MON 503B).
 *
 * Break Strategy Values (from SINTRAN III Reference Manual):
 *   <0: No break - input continues until max chars or EOF
 *    0: All characters break - every character terminates input
 *    1: Control characters (0-31) break
 *    2: MAC (machine code) - CR, LF, ESC, EOF
 *  3-6: System-defined tables
 *    7: User-defined 128-bit table (each bit = one ASCII character)
 *    8: Last user-defined table (don't resend)
 *    9: Max chars only - break only when max_chars reached
 *
 * Echo Strategy Values:
 *   <0: No echo - characters not displayed
 *    0: Echo all characters
 *    1: Echo except control characters
 *    2: MAC echo strategy
 *  3-6: System-defined tables
 *    7: User-defined 128-bit table (bit=0 means echo, INVERTED from break!)
 *    8: Last user-defined table (don't resend)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 * Reference: SINTRAN III Reference Manual (ND-60.128.03)
 */

#ifndef MON_TERMINAL_STATE_H
#define MON_TERMINAL_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "mon_types.h"

/* Maximum number of devices with terminal state */
#define MAX_TERMINAL_DEVICES 128

/* Break strategy constants */
#define BREAK_STRAT_NONE      (-1)  /* No break characters */
#define BREAK_STRAT_ALL       0     /* All characters break */
#define BREAK_STRAT_CONTROL   1     /* Control characters (0-31) break */
#define BREAK_STRAT_MAC       2     /* MAC: CR, LF, ESC, EOF */
#define BREAK_STRAT_SYSTEM_3  3     /* System-defined table 3 */
#define BREAK_STRAT_SYSTEM_4  4     /* System-defined table 4 */
#define BREAK_STRAT_SYSTEM_5  5     /* System-defined table 5 */
#define BREAK_STRAT_SYSTEM_6  6     /* System-defined table 6 */
#define BREAK_STRAT_USER      7     /* User-defined 128-bit table */
#define BREAK_STRAT_LAST_USER 8     /* Use last user table */
#define BREAK_STRAT_MAX_ONLY  9     /* Break only on max chars */

/* Echo strategy constants */
#define ECHO_STRAT_NONE       (-1)  /* No echo */
#define ECHO_STRAT_ALL        0     /* Echo all characters */
#define ECHO_STRAT_NO_CONTROL 1     /* Echo except control chars */
#define ECHO_STRAT_MAC        2     /* MAC echo strategy */
#define ECHO_STRAT_SYSTEM_3   3     /* System-defined table 3 */
#define ECHO_STRAT_SYSTEM_4   4     /* System-defined table 4 */
#define ECHO_STRAT_SYSTEM_5   5     /* System-defined table 5 */
#define ECHO_STRAT_SYSTEM_6   6     /* System-defined table 6 */
#define ECHO_STRAT_USER       7     /* User-defined 128-bit table */
#define ECHO_STRAT_LAST_USER  8     /* Use last user table */

/* Default break characters for MAC strategy */
#define BREAK_CHAR_CR   0x0D  /* Carriage return */
#define BREAK_CHAR_LF   0x0A  /* Line feed */
#define BREAK_CHAR_ESC  0x1B  /* Escape */
#define BREAK_CHAR_EOF  0x04  /* Ctrl-D (EOF) */
#define BREAK_CHAR_END  0x27  /* SINTRAN string terminator */

/* 128-bit table (16 bytes = 8 words) */
typedef struct {
    uint8_t bits[16];  /* 128 bits, one per ASCII character 0-127 */
} BitTable128;

/* Terminal state for a single device.
 *
 * This models SINTRAN III's per-terminal INPUT DATAFIELD (NPL `5TTIFIELD`, see
 * NDInsight repository: SINTRAN/NPL-SOURCE/NPL/5P-P2-MON60.NPL and
 * MP-P2-TERM-DRIV.NPL). The break/echo strategy, tables and 8-bit flag already
 * mirror the datafield; the escape fields below add the rest of the DFLAG-level
 * terminal control so the terminal actually works (not a no-op). */
typedef struct {
    bool initialized;           /* True if state has been set */
    int32_t break_strategy;     /* Current break strategy */
    int32_t echo_strategy;      /* Current echo strategy */
    uint32_t max_chars;         /* Maximum characters before auto-break */
    uint16_t ncbrk;             /* NCBRK, characters since the last break (MonTermFlags) */
    uint16_t brkmax;            /* BRKMAX, 0 none (mon_terminal_set_brkmax) */
    bool eight_bit_io;          /* 8-bit I/O mode (336B function 12B) */
    int32_t terminal_mode;      /* TERMO mode bits (52B): bit 0 = capital
                                 * letters, bit 1 = delay after CR, bit 2 =
                                 * stop on full page, bit 3 = auto-logout on
                                 * line break. Bit 0 is in force
                                 * (mon_terminal_in_byte), and so is bit 2
                                 * (page_screen); the others are kept and
                                 * change nothing here. */
    int16_t page_screen;        /* The datafield word SCREEN of the terminal driver
                                 * (MP-P2-TERM-DRIV.NPL, 13-MRES-SINI.NPL): 0 = no stop
                                 * on a full page; > 0 = 1 + the line feeds sent since
                                 * the last typed byte; -1 = output stopped on a full
                                 * page. mon_terminal_page_before/_after/_input. */
    BitTable128 user_break_table;  /* User-defined break table (strategy 7 AND 8) */
    BitTable128 user_echo_table;   /* User-defined echo table (strategy 7 AND 8) */

    /* ESCAPE (user-break) control - SINTRAN DFLAG.5IESC "inhibit escape" bit.
     * escape_inhibited default 0 (memset) == escape ENABLED, matching SINTRAN
     * (`DFLAG BZERO 5IESC` = enable, `DFLAG BONE 5IESC` = disable). Toggled by
     * MON 71B DESCF (disable) / 72B EESCF (enable) and the corresponding
     * ENABLE-ESCAPE / DISABLE-ESCAPE commands. */
    bool escape_inhibited;      /* 5IESC: true => ESCAPE key does NOT user-break */
    bool escape_set;            /* escape_char has been explicitly configured */
    uint8_t escape_char;        /* VESCAPE: escape character (SINTRAN default 033B = 0x1B) */
    bool local_set;             /* local_char has been set by 227B */
    uint8_t local_char;         /* the LOCAL (disconnect) character 227B set; until then the terminal's own */

    /* USER-DEFINED escape handling - MON 405B USTRK, 300B EUSEL (on), 301B DUSEL
     * (off). When enabled, pressing ESCAPE is meant to transfer control to
     * user_escape_address in the program instead of aborting it (ND-500
     * USER-ESCAPE, ND-60158 Symbolic Debugger p.82). The flag + address are
     * RECORDED so the call succeeds and a read-back agrees; the asynchronous
     * ESCAPE->transfer is NOT delivered here (a headless run never presses
     * ESCAPE, and there is no console->PC-jump path). Default off == memset 0 =
     * ESCAPE aborts, the SINTRAN default. Distinct from escape_inhibited (5IESC). */
    bool user_escape_enabled;     /* user-defined escape handling switched ON */
    uint32_t user_escape_address; /* program address to continue at on ESCAPE */
    bool user_escape_set;         /* a handler address has been configured */

    /* FLAGB 5ESCLOFF: escape and local functions delayed, set by MON 303B ELOFF and cleared by
     * 302B ELON (NPL RP-P2-MONCALLS.NPL, ELON/ELOFF). Default off (memset). The delay itself -
     * an ESCAPE typed while this is set kept as 5WESC and carried out at 302B - is not built:
     * ndmonlib BUGS.md M83. */
    bool escape_local_off;

    /* MON 332B TerminalLineInfo functions 1 (on) and 0 (off): a program may continue after errors on
     * the terminal line. Kept only; what it changes was not measured. Default off (memset). */
    bool continue_after_errors;

    /* FLAGB 5LCHAR and LUSADD: a user handler for the LOCAL key, set by MON 276B ELOFU (A the address)
     * and cleared by 277B DLOFU (NPL RP-P2-MONCALLS.NPL, ELOFU/DLOFU). Kept only: no LOCAL key is
     * delivered (terminal 1 on lane 2 has local character 0, 230B). Default off (memset). */
    bool local_handler_enabled;
    uint16_t local_handler_address;

    /* The two datafield words the terminal driver keeps from one typed character to the next
     * (SINTRAN III VSX/500 L, L07 SYMBOL-1-LIST: BRECH = -22B, DFLAG = -12B from the datafield
     * address). Only the bits below are modelled; see mon_terminal_char_step. */
    uint16_t brechofl;            /* BRECHOFL: bit 0 echo, bit 1 break, bit 15 drop */
    uint16_t dflag_line;          /* DFLAG: bit 2 the next character breaks (break strategy 1) */
    uint16_t tinfo;               /* TINFO (-45B): bit 5 58BIT, bit 6 5UMOD; see TERM_TINFO_8BIT */
} TerminalState;

/* BRECHOFL and DFLAG bits used by mon_terminal_char_step. */
#define TERM_BRECH_ECHO        0x0001u  /* bit 0: echo the character (017-S3SMPIT 055227B) */
#define TERM_BRECH_BREAK       0x0002u  /* bit 1: the character breaks (055251B) */
#define TERM_BRECH_DROP        0x8000u  /* bit 15: neither store nor echo, BEL (055233B) */
#define TERM_DFLAG_BREAK_NEXT  0x0004u  /* bit 2: the next character breaks (026204B) */
#define TERM_DFLAG_BIT3        0x0008u  /* bit 3: also stops TECHO's echo (026070B); who sets
                                         * it is not carved, nothing here sets it */
#define TERM_DFLAG_BIT5        0x0020u  /* bit 5: set for ctrl-O by the driver (055150B), cleared
                                         * with bit 2 (026142B); its use is not carved */
/* TINFO, datafield word -45B (L07 SYMBOL-1-LIST TINFO=177733B; 58BIT=5, 5UMOD=6). TECHO and
 * TBREAK (060-S3SECOM 026037B..026044B, 026111B..026134B; NPL XC-P2-1) take their 8-bit path
 * only for a byte with bit 7 set when 58BIT is set. SINTRAN sets 58BIT at restart when the
 * terminal interface is set for 8-bit characters (NPL PH-P2-RESTART TBUSPEED, CNTREG) and for a
 * TAD or MBNIU line; 336B function 12B does not set it: on lane 2 after 336B function 12B (array
 * 1 0) the comma came as 254B and did not break on a table with bit 7 set (nd-lang probe G503Z,
 * moncall-503b-432b-327b-2026-12-01.md section 2). Nothing in ndmonlib sets these bits; the
 * terminal of lane 2 has 58BIT clear (inference from G503Z). Who sets 5UMOD is not carved. */
#define TERM_TINFO_8BIT        0x0020u  /* bit 5, 58BIT: 8-bit characters on the line */
#define TERM_TINFO_UMOD        0x0040u  /* bit 6, 5UMOD: a byte with bit 7 set is kept */

/* What the terminal driver does with one typed character. */
typedef struct {
    bool echo;   /* echo it */
    bool drop;   /* neither store nor echo it; BEL (7) is echoed in its place */
    bool brk;    /* store it and end the read */
} MonTermChar;

/* The words of mon_terminal_char_step, apart from the terminal they belong to. */
typedef struct {
    uint16_t brechofl;
    uint16_t dflag_line;
    uint16_t tinfo;
    /* NCBRK: the characters counted since the last break, and BRKMAX: the count that breaks,
     * 0 for none (TBREAK, XC-P2-1.NPL lines 73-86, 026151B..026232B). */
    uint16_t ncbrk;
    uint16_t brkmax;
} MonTermFlags;

/* SINTRAN default escape character (VESCAPE): ASCII ESC, octal 033. */
#define TERM_DEFAULT_ESCAPE_CHAR 0x1B

/* Initialization */
void mon_terminal_state_init(void);
void mon_terminal_state_reset(void);

/* The end of a program, whether by 0B or by ESCAPE: the echo strategy (3B) and the break
 * strategy (4B) of every terminal of the session go back to what they are before any 3B or 4B
 * (nd-lang docs/measurements/terminal-settings-program-end-2026-12-07.md: 3B -1 and 4B 1 did not
 * outlive the program). The tables set with strategy 7 are kept (not measured). Whether SINTRAN
 * III does this at the end or when the command processor reads its next line is NOT MEASURED;
 * here it is the end, called by nd100x's run library (ND-100 programs only), so that a program started by another (70B,
 * 317B, no command line between them) is covered too: also not measured. */
void mon_terminal_program_end(void);

/* Get/create terminal state for a device */
TerminalState* mon_terminal_state_get(uint32_t device_no);

/* Set break strategy (MON 4B) */
int mon_set_break_strategy(uint32_t device_no, int32_t strategy,
                           const uint32_t* user_table, uint32_t max_chars);

/* Set echo strategy (MON 3B) */
int mon_set_echo_strategy(uint32_t device_no, int32_t strategy,
                          const uint32_t* user_table);

/* Check if character is a break character for the device */
bool mon_is_break_char(uint32_t device_no, uint8_t ch);

/* True if ch is a break character in SINTRAN's own break table for SetBreak
 * strategy 0..6 (BRK0..BRK6); false for any other strategy. Bit 7 is ignored. */
bool mon_sintran_break_table_has(int32_t strategy, uint8_t ch);

/* No Wait on the input of a terminal (36B, 307B): 1B then gives error 3 in place of waiting. */
void mon_set_input_no_wait(uint32_t device_no, bool on);
bool mon_is_input_no_wait(uint32_t device_no);

/* Check if character should be echoed for the device */
bool mon_should_echo_char(uint32_t device_no, uint8_t ch);

/* One character against a break or echo strategy, the tests every read shares (SINTRAN's
 * TBREAK and TECHO): user_table is the table of strategies 7 and 8, NULL for none. */
bool mon_break_test(int32_t strategy, const BitTable128* user_table, bool eight_bit_io, uint8_t ch);
bool mon_echo_test(int32_t strategy, const BitTable128* user_table, bool eight_bit_io, uint8_t ch);

/* True when SINTRAN neither stores nor echoes a character this echo strategy does not echo
 * (and that does not break), echoing BEL in its place: strategies 3 to 8 (TECHO). */
bool mon_echo_drops_unechoed(int32_t strategy);

/* One typed character through the terminal driver as SINTRAN III does it: the per-character
 * clear of BRECHOFL, TECHO, TBREAK and the driver's use of the result (see the .c file).
 * mon_terminal_char_step works on the words in *flags; mon_terminal_take_char on the words of
 * the terminal device_no (a read that takes the character); mon_terminal_flags_get copies the
 * words of a terminal, for counting typed characters without taking them (313B). */
MonTermChar mon_terminal_char_step(MonTermFlags* flags, int32_t break_strategy,
                                   const BitTable128* user_break_table, int32_t echo_strategy,
                                   const BitTable128* user_echo_table, bool eight_bit_io, uint8_t ch);
MonTermChar mon_terminal_take_char(uint32_t device_no, int32_t break_strategy,
                                   const BitTable128* user_break_table, int32_t echo_strategy,
                                   const BitTable128* user_echo_table, bool eight_bit_io, uint8_t ch);
MonTermFlags mon_terminal_flags_get(uint32_t device_no);

/* Break test of the terminal device_no with its own strategies, on the words in *flags (a copy
 * from mon_terminal_flags_get): for counting typed characters up to a break. */
bool mon_terminal_peek_break(MonTermFlags* flags, uint32_t device_no, uint8_t ch);

/* The same on the terminal's own words: a read that takes the character and does its own
 * storing and echo (21B). */
bool mon_terminal_take_break(uint32_t device_no, uint8_t ch);

/* The same two with the whole answer of the driver (echo, drop, break): peek on a copy of the
 * words, take on the terminal's own words (310B). */
MonTermChar mon_terminal_peek_char(MonTermFlags* flags, uint32_t device_no, uint8_t ch);
MonTermChar mon_terminal_take_own_char(uint32_t device_no, uint8_t ch);
/* As mon_terminal_take_own_char with TECHO left out (TTGET when DFLAG 5ALEC is set: "all
 * characters already echoed", 13-MRES-SINI.NPL lines 261-264): TBREAK and the driver's use of
 * the result only. */
MonTermChar mon_terminal_take_own_char_no_echo(uint32_t device_no, uint8_t ch);

/* BRKMAX of the terminal: the ND-500 terminal read (503B DVINST, 511B DVIO) sets it from its
 * byte count before it reads (MP-P2-N500.NPL lines 1887-1891, 141322B..141331B). */
void mon_terminal_set_brkmax(uint32_t device_no, uint16_t brkmax);

/* What a 503B read does to the terminal's own tables before it reads (NINST): -1 none, 0 to 8
 * a table (7 takes break_words / echo_words, four words, when given), anything else keeps the
 * table the terminal had. */
void mon_terminal_tables_from_read(uint32_t device_no, int32_t break_strategy,
                                   const uint32_t* break_words, int32_t echo_strategy,
                                   const uint32_t* echo_words);

/* Get current break strategy for device (returns BREAK_STRAT_MAC as default) */
int32_t mon_get_break_strategy(uint32_t device_no);

/* Get current echo strategy for device (returns ECHO_STRAT_ALL as default) */
int32_t mon_get_echo_strategy(uint32_t device_no);

/* Get max chars setting for device */
uint32_t mon_get_max_chars(uint32_t device_no);

/* BitTable128 helpers */
void bit_table_clear(BitTable128* table);
void bit_table_set_bit(BitTable128* table, uint8_t bit_num);
void bit_table_clear_bit(BitTable128* table, uint8_t bit_num);
bool bit_table_test_bit(const BitTable128* table, uint8_t bit_num);
void bit_table_from_words(BitTable128* table, const uint32_t* words, int word_count);

/* Predefined break tables */
void mon_get_control_break_table(BitTable128* table);  /* Strategy 1 */
void mon_get_mac_break_table(BitTable128* table);      /* Strategy 2 */

/* Predefined echo tables */
void mon_get_no_control_echo_table(BitTable128* table);  /* Strategy 1 */

/* User table management (for DVINST to update device state) */
void mon_update_user_break_table(uint32_t device_no, const uint32_t* words);
void mon_update_user_echo_table(uint32_t device_no, const uint32_t* words);
const BitTable128* mon_get_user_break_table(uint32_t device_no);
const BitTable128* mon_get_user_echo_table(uint32_t device_no);

/* 8-bit I/O mode (TerminalFunction 112) */
void mon_set_eight_bit_io(uint32_t device_no, bool enabled);
bool mon_get_eight_bit_io(uint32_t device_no);

/* One byte a program writes to a terminal or character device, to the console as a terminal
 * shows it. SINTRAN III gives a terminal's output byte even parity in bit 7, made from bits 0-6
 * (TYPRING bit 5 5TERM "Terminal (even parity on output)", and the routine SETPARITY, "sets
 * even parity (bit 7) the byte contained in bits 0 - 6"; ND-60.062.01 System Documentation,
 * the datafield table and section 3.5). The program's own bit 7 is therefore not seen by the
 * terminal, which takes bit 7 as the parity bit and shows bits 0-6; that is what goes to the
 * console here. After 336B function 12B ("8-bit unmodified ... no parity on the most
 * significant bit") the byte goes out as it is. */
void mon_terminal_put_byte(uint32_t device_no, uint8_t byte);
/* As mon_terminal_put_byte, for the terminal driver's echo of a typed byte and its BEL for a
 * dropped byte: to the console's write_echo when it has one, else to write_char. */
void mon_terminal_echo_byte(uint32_t device_no, uint8_t byte);

/* Stop on a full page (TERMO bit 2, the third answer of @TERMINAL-MODE), a port of the terminal
 * output driver's SCREEN counter: 13-MRES-SINI.NPL 111107B..111121B and 111150B..111157B, the same
 * as MP-P2-TERM-DRIV.NPL W1100 056243B..056274B. Every byte to the own terminal - program output,
 * command output and the echo - goes between the two calls:
 *   mon_terminal_page_before: when 20 line feeds have gone out since the last typed byte (SCREEN
 *     > 24B) it sends BEL (7) and stops (SCREEN = -1); while stopped it waits for a typed byte.
 *   mon_terminal_page_after: a line feed counts one line (MIN SCREEN), a form feed adds 24B.
 * mon_terminal_page_input is the input driver's part (13-MRES-SINI 110065B..110105B): every typed
 * byte sets SCREEN to 1 (the count starts again and a stopped output goes on); it returns true for
 * a NUL, which the driver throws away (not echoed, not given to the program). Lane 2: nd-lang
 * docs/measurements/page-stop-lane2-2026-12-09.md. */
void mon_terminal_page_before(void);
void mon_terminal_page_after(uint8_t byte);
bool mon_terminal_page_input(uint8_t byte);

/* Output of the program being served to a terminal that is not its own. device_no as the call
 * gave it (mon_file_terminal_device). Measured on lane 2 (nd-lang probes GTOT, MONOT): an unreserved
 * terminal refuses with each call's own code, as does one with a user, whoever asks; after 122B of
 * its output part the bytes come out there. The error device (2) is the console's terminal. */
struct MonSession;
typedef enum {
    MON_OUT_NOT_OTHER = 0, /* the own terminal, or no terminal: the caller goes on */
    MON_OUT_REFUSED,       /* not reserved by this session: the caller gives its code */
    MON_OUT_DONE,          /* the bytes are given to the host's window, or nobody has one */
    MON_OUT_STOPPED        /* the host takes no such output: the call stopped by name */
} MonOutResult;
MonOutResult mon_terminal_put_other(MonContext* ctx, uint32_t device_no, const uint8_t* bytes, size_t count);

/* Output of an ND-500 program to a plain character device (mon_is_plain_char_device: 3, paper tape punch 1, on the
 * lane-2 pack), as SINTRAN III VSX/500 L answered it (nd-lang probes DEV503, DEV504; BUGS.md H19): not reserved by
 * anybody: error 5 "Device not reserved". Reserved by this program: reserved_error when it is not 0 (240B for 22B and
 * 24B); otherwise SINTRAN takes the bytes, and as no such device exists here the program is stopped by name. Reserved
 * by another program, and every call of an ND-100 program, were not measured: stopped by name. Always MON_ERROR;
 * nothing is written to the console. call names the call in the stop message, e.g. "Out8Bytes (24B)". */
MonResult mon_terminal_put_plain(MonContext* ctx, uint32_t device_no, const char* call, int reserved_error);

/* 52B of any terminal of the list: kept with the terminal, and in force for its session. */
void mon_terminal_mode_of(uint32_t device_no, int32_t mode);
/* The mode of another terminal of the system, by its logical device number: 1 with *mode set when a
 * session is on it, 0 when it is a terminal nobody uses, -1 when the number is no terminal of the list. */
int mon_terminal_mode_other(uint32_t device_no, int32_t* mode);
/* The type of a terminal of the list, in its record (mon_device_records.h). _free_set is 17B or
 * SET-TERMINAL-TYPE by SYSTEM of a terminal no session has, _of_set for one a session is on: the same record
 * word, and the type stays when a session comes there (nd-lang commands TTF2, probe GTPD). Set returns false for a number not on the list;
 * get gives 0 for such a number and for a terminal whose type was never given. */
bool    mon_terminal_type_of_set(uint32_t device_no, int32_t type);
bool    mon_terminal_type_free_set(uint32_t device_no, int32_t type);
int32_t mon_terminal_type_free(uint32_t device_no);

/* The byte as the input driver of SINTRAN III takes it at session s (NULL: the console session): with
 * capital letters on (52B bit 0, DFLAG 5CAPITAL) 141B to 175B become 101B to 135B, but for the escape
 * character (MP-P2-TERM-DRIV 054701B..054731B, "convert all except rubout and disconnect"; nd-lang
 * probe GTCL; the disconnect character is not kept here). ConsoleIO.even_parity says what bit 7 becomes. The host's own reading at the @ prompt gives each typed byte to it; ndmonlib's reads do. */
uint8_t mon_terminal_in_byte(const struct MonSession* s, uint8_t byte);

/* The same rule with the mode given, for a host that turns a byte when it is typed, on a thread where
 * no ndmonlib call may be made: on (52B bit 0), escape (the escape character in force) and even_parity
 * (ConsoleIO.even_parity) are the host's copy from ConsoleIO.capitals_changed. Touches no state. */
uint8_t mon_capital_when_typed(uint8_t byte, bool on, uint8_t escape, bool even_parity);

/* Calls s's console's capitals_changed (if any) with the mode in force now; s NULL: the served
 * session. For a host that puts the hook in after the session started. */
void mon_console_capitals_now(struct MonSession* s);

/* TERMO terminal mode bits (52B): stored per device so a later read-back sees
 * what was set; the emulated console applies none of the modes. */
void mon_set_terminal_mode(uint32_t device_no, int32_t mode);
int32_t mon_get_terminal_mode(uint32_t device_no);

/* SINTRAN terminal type for a device (16B MGTTY reads, 17B MSTTY and 336B
 * function 101B write). 0 means "not set" - programs that need VTM ask the user,
 * which is real SINTRAN behaviour, not a fault. */
void mon_set_terminal_type(uint32_t device_no, int32_t type);
int32_t mon_get_terminal_type(uint32_t device_no);

/* User Environment data (UEDAT): 30B words that 321B UEAdministrator function 1 reads and
 * function 2 writes. In SINTRAN III VSX/500 L the worker UEADM (003-S3CP 065453B) copies them
 * between the caller's area and UEDAT (145463B in 003-S3CP, 30B words, all 0 in the carved
 * image). Measured on lane 2 (nd-lang probe MONQH): all 0 after a boot and log in; what a
 * program writes is read back by the next program; the end of a program leaves them as they
 * are. One copy for the session: that SINTRAN keeps one per terminal is an inference from the
 * NPL comment "UEDAT ON SYSTEM-SEGMENT" (RP-P2-TAD.NPL, BSCPC), not measured. Words 4 and 5
 * are the completion code by the NPL names CBC01 and CBC02 in BSCPC (another revision). */
#define MON_UE_DATA_WORDS 030u
void mon_ue_data_get(uint16_t words[MON_UE_DATA_WORDS]);
void mon_ue_data_put(const uint16_t words[MON_UE_DATA_WORDS]);

/* The terminal's last error (RERNU, RERPR and the UEFLG bits of the L07 symbol list), which
 * 321B UEAdministrator function 7 gives and clears. Measured on SINTRAN III VSX/500 L (nd-lang
 * probes MONTA, MONTB, MONTC, lane 2, 2026-12-02): 64B, 65B and a refused command at the @
 * prompt leave their error code; 0B ExitFromProgram clears it, the end by 65B does not; a user
 * break (ESCAPE) leaves the break bit. That 0B leaves the break bit is an inference (one run
 * gave 0 5 after two programs that end with 0B, the time of its ESCAPE was not seen).
 * How a program that ended in any other way leaves them was not measured: unknown is then set
 * (mon_program_load), and function 7 stops by name until something measured sets it again. */
typedef struct MonLastError {
    uint16_t code;             /* RERNU, 0: none */
    bool     user_break;       /* UEFLG bit 10B */
    bool     program_running;  /* a program was loaded and has not ended in a measured way */
    bool
        unknown; /* RERNU and RERPR not known (an end not measured); a 0B end clears both, so this */
    bool
        break_unknown; /* the user-break bits not known: 0B was not measured on them, so only a measured end clears this */
    uint16_t rerpr;            /* RERPR, word 2 of function 7: the address ERROR 24 printed, else 0 */
    bool     end_tail_written; /* ndmonlib ended the program with SINTRAN III's whole end text, the
                                * command loop's CR LF before the @ included (ILLEGAL MONITOR CALL:
                                * "    105", CR LF, CR LF, "@" on lane 2 terminal 2, nd-lang
                                * docs/measurements/mon36-lane2-2026-12-14.md section 2), so the
                                * host's shell adds none. Cleared at each program start. */
} MonLastError;
void mon_last_error_set(uint32_t code);
void mon_last_error_program_start(void);
/* An ND-500 program started by the ND-500 monitor, which is an ND-100 program of the same terminal and goes on after
 * it: no end of the program before (BUGS M42, boot 758). */
void mon_last_error_nd500_program_start(void);
void mon_last_error_program_exit(void);   /* 0B */
void mon_last_error_program_abort(void);  /* 65B: the code was set with its text */
void mon_last_error_user_break(void);
/* A run-time error line "ERROR nn AT at" ended the program: number_text is nn as two characters
 * (030060B for "00"). */
void mon_last_error_runtime_error(uint16_t number_text, uint16_t at);
void mon_last_error_end_tail_written(void); /* see MonLastError.end_tail_written */

/**
 * @brief Leave the report SINTRAN III writes on the error device after the program's run-time error.
 *
 * It belongs to the error device (terminal 1, the console), whichever terminal the program ran on. Lane 2
 * printed it after the command loop's @ when the program ran on terminal 1 (new-planc
 * docs/measurements/p2-3-to-p2-7-lane2-2026-12-20.md, P2-4): the host takes it with mon_error_report_take. A second report before the
 * host took the first replaces it.
 *
 * @param text the whole report, CR LF included; longer than the session's buffer is cut.
 */
void mon_error_report_set(const char *text);

/**
 * @brief Take the report the last program left for the error device (mon_error_report_set), and clear it.
 *
 * @param out where the report is copied, NUL-terminated (may be NULL when max is 0)
 * @param max the size of out
 * @return the report's length, 0 when there is none
 */
size_t mon_error_report_take(char *out, size_t max);
/**
 * @brief A program ended by starting another one (317B, or 70B with a program name).
 *
 * With nothing set before, the started program reads 0 0 through 321B function 7 (lane 2, nd-lang probes M2CS
 * and MOZS). With an error or a break set before, the answer is not measured: it stays unknown.
 */
void mon_last_error_program_chained(void);
/* 134B ExitRTProgram ended the program: the last error stays as it was. */
void mon_last_error_program_end_kept(void);
/* The program was ended by SINTRAN III's ERROR 24 (PRIVILEGED or ILLEGAL INSTRUCTION); at is the
 * address the line printed ("ERROR 24 AT 5"). Function 7 then gives "24" (031064B), 2, at. Measured
 * on lane 2 by nd-lang probes MONVA to MONVD (docs/measurements/moncall-321b-fn7-2026-12-09.md);
 * the host calls it where it ends the run with that line. */
void mon_last_error_error24(uint16_t at);
/* The words of function 7, at most 3, and cleared; the number of words, or 0 when unknown. */
uint32_t mon_last_error_take(uint16_t words[3]);

/* ESCAPE (user-break) control - MON 71B DESCF / 72B EESCF and the
 * ENABLE-ESCAPE / DISABLE-ESCAPE commands. escape ENABLED is the default. */
void mon_set_escape_enabled(uint32_t device_no, bool enabled);
bool mon_get_escape_enabled(uint32_t device_no);
/* The same for session s (device 1 = s's own terminal): DFLAG 5IESC of the terminal's datafield record
 * (mon_device_records.h), so SYSTEM on another terminal changes the word the terminal's own session reads. */
struct MonSession;
void mon_escape_enabled_of(struct MonSession* s, uint32_t device_no, bool enabled);
bool mon_escape_enabled_in(const struct MonSession* s, uint32_t device_no);
/* The device's escape character (VESCAPE); returns TERM_DEFAULT_ESCAPE_CHAR
 * (0x1B) unless explicitly changed. */
void mon_set_escape_char(uint32_t device_no, uint8_t ch);
uint8_t mon_get_escape_char(uint32_t device_no);
/* The LOCAL character 227B SetEscLocalChars set for the device (nd-lang probe ELOCB); mon_get_local_char gives
 * 1 and it when one was set, else 0. */
void mon_set_local_char(uint32_t device_no, uint8_t ch);
int mon_get_local_char(uint32_t device_no, uint8_t* ch);
/* True if ch is the device's escape char AND escape is currently enabled
 * (i.e. this character should trigger a user break on that terminal). */
bool mon_is_escape_break(uint32_t device_no, uint8_t ch);
/* FLAGB 5ESCLOFF of the device (MON 303B sets it, 302B clears it). */
void mon_set_escape_local_off(uint32_t device_no, bool off);
bool mon_get_escape_local_off(uint32_t device_no);
/* 332B functions 1 and 0: continue after errors on the terminal line, on or off. */
void mon_set_continue_after_errors(uint32_t device_no, bool on);
bool mon_get_continue_after_errors(uint32_t device_no);
/* 276B (on, with the handler's address) and 277B (off): the user handler of the LOCAL key. */
void mon_set_local_handler(uint32_t device_no, bool enabled, uint16_t address);
bool mon_get_local_handler_enabled(uint32_t device_no);
uint16_t mon_get_local_handler_address(uint32_t device_no);

/* USER-DEFINED escape handler - MON 405B USTRK, 300B EUSEL / 301B DUSEL.
 * Records whether ESCAPE transfers to a program address (and which). The
 * asynchronous transfer itself is not delivered by the emulation. */
void mon_set_user_escape_handler(uint32_t device_no, bool enabled, uint32_t address);
bool mon_get_user_escape_enabled(uint32_t device_no);
uint32_t mon_get_user_escape_address(uint32_t device_no);

/* Bits 0-6 of b with an even-parity bit in bit 7, as SINTRAN III gave typed characters to
 * 1B on device 0 and to 310B (nd-lang probes MONPN and MONQX, lane 2). */
int mon_even_parity(uint8_t b);

#endif /* MON_TERMINAL_STATE_H */
