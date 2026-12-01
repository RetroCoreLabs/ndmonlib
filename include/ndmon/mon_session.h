/*
 * mon_session.h - the state SINTRAN III keeps for the monitor calls, in three records.
 *
 *   MonSystem   one per emulated SINTRAN III (one shell process). The shared part: the
 *               reservations, the SINTRAN root and its files, the clock base, the terminal
 *               type list, the RT descriptions of the terminals' background programs.
 *   MonSession  one per connected user (today one: the shell's own terminal). The user, the
 *               terminal modes, the open files, the console and its type-ahead, the command
 *               buffer, the logged-in time, the program now running.
 *   MonProgram  one per running program in a session: what the loader gave (start address,
 *               ND-500 domain) and the registers at the monitor call being handled.
 *
 * Every monitor call is handled for one session: mon_dispatch and mon_nd100_dispatch make
 * ctx->session the session being served (mon_session_serve) for the length of the call, and
 * the support code reads the state through mon_session() and mon_system(). This is the model
 * of nd-lang docs/plan-sintran-state.md section 7: one central SINTRAN part runs the monitor
 * calls one at a time, handed over from the thread of each user or program, so "the session
 * being served" is well defined while a call runs. Nothing here starts a thread.
 *
 * What is NOT in these records, on purpose: the handler registry, the log settings and the
 * host hooks (the program starter, the 70B and 317B command callbacks) belong to the host
 * program, not to SINTRAN III; the host terminal mode saved at start (termios, the Windows
 * console mode) belongs to the host's own standard input.
 */
#ifndef MON_SESSION_H
#define MON_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "mon_types.h"
#include "mon_config.h"          /* MonDomainInfo */
#include "mon_file_table.h"      /* OpenFileEntry, ReservationEntry, ConsoleIO */
#include "mon_terminal_state.h"  /* TerminalState, MonTermFlags, MON_UE_DATA_WORDS */
#include "mon_terminal_types.h"  /* MonVtmList */

/* =========================================================================
 * RT DESCRIPTION
 *
 * The internal RT description of SINTRAN III, 26B words (5RTSI = 26B), word offsets from
 * SYMBOL-1-LIST, the same in K03, L07 and M06 (NDInsight SINTRAN/SINTRAN Structures/
 * SINTRAN-STRUCTURES.md section 2). A background program runs under the RT description of
 * its terminal's background RT program (BAKnn): MON 30B from a background program on
 * terminal 1 gave A = 023337B on lane 2 (nd-lang probe MONRB), and SYMBOL-2-LIST of L07 has
 * BAK01=023337. 27B with that address gave the same 26 words as 27B with 0 (the own program).
 *
 * Only the address is held today. The words are SINTRAN III's own state (the time of the next
 * start, the queue links, the status bits, the saved registers); none of them comes from
 * anything the shell does, so none is held, and 27B stops by name (mon_27B_GetRTDescr.c).
 * ========================================================================= */

#define MON_RT_WORDS 026u   /* 5RTSI */

/* Word offsets in the internal RT description (SYMBOL-1-LIST names). */
enum {
    MON_RT_TLINK = 000, /* time queue link */
    MON_RT_STATU = 001, /* status bits */
    MON_RT_INPRI = 002, /* initial priority */
    MON_RT_PRITY = 003, /* priority */
    MON_RT_DTIM1 = 004, /* time of the next start, two words */
    MON_RT_DTIM2 = 005,
    MON_RT_DTIN1 = 006, /* interval, two words */
    MON_RT_DTIN2 = 007,
    MON_RT_STADR = 010, /* start address */
    MON_RT_SEGM1 = 011, /* segments */
    MON_RT_SEGM2 = 012,
    MON_RT_WLINK = 013, /* execution or waiting queue link */
    MON_RT_ACT1S = 014, /* active segments */
    MON_RT_ACT2S = 015,
    MON_RT_INIPR = 016, /* initial page-table and ring bits */
    MON_RT_ACTPR = 017, /* active page-table and ring bits */
    MON_RT_BRESL = 020, /* reservation chain head */
    MON_RT_RSEGM = 021, /* reentrant segment */
    MON_RT_BUFWI = 022, /* buffer window */
    MON_RT_TRMWI = 023, /* terminal window */
    MON_RT_N5WIN = 024, /* ND-500 window */
    MON_RT_RTDLG = 025  /* address of the register block */
};

/* The register block RTDLG points at: P X T A D L S B in words 0..7 (SYMBOL-1-LIST), then a
 * bitmap whose length is not known. SINTRAN III writes it when it takes the program off the
 * CPU; in the shell no program is ever taken off the CPU, so `saved` stays false and the words
 * are never set. */
#define MON_RT_REGISTER_WORDS 8u

typedef struct MonRtRegisterBlock {
    bool     saved;
    uint16_t w[MON_RT_REGISTER_WORDS];
} MonRtRegisterBlock;

typedef struct MonRtDescription {
    uint16_t           terminal;  /* the terminal whose background RT program it is */
    uint16_t           address;   /* its address in SINTRAN III's memory, what 30B gives */
    const char*        name;      /* the RT program's name in SINTRAN III (BAK01) */
    MonRtRegisterBlock registers; /* the block RTDLG points at */
} MonRtDescription;

/* =========================================================================
 * PROGRAM
 * ========================================================================= */

typedef enum {
    MON_CPU_NONE = 0,   /* no program loaded yet */
    MON_CPU_ND100,
    MON_CPU_ND500
} MonCpuKind;

/* The registers of the program at the monitor call being handled, as the CPU has them
 * (ND-100: the registers of the program's level). Written by the dispatch at every call, before
 * the work part runs. This is not the RT description's register block: SINTRAN III does not
 * save the registers there at a monitor call (MONRA and MONRB on lane 2: words 8..15 of 27B
 * were the same in two calls with other registers loaded). */
typedef struct MonCallRegisters {
    bool     valid;
    uint16_t p, x, t, a, d, l, b;  /* ND-100; S is not given by the front ends */
} MonCallRegisters;

typedef struct MonProgram {
    MonCpuKind       cpu;
    bool             loaded;          /* a loader has given the fields below */
    char             name[64];        /* the file it was loaded from, as the loader names it */
    uint32_t         start_address;   /* ND-100: the :PROG start word; ND-500: not set */
    MonDomainInfo    domain;          /* ND-500: the domain placed (421B GetActiveSegment) */
    uint32_t         scratch_segments; /* ND-500: bit s set when 422B gave segment s (421B
                                          names it "(USER)SCRATCH-SEGMENT'") */
    MonCallRegisters call;            /* registers at the call now being handled */
} MonProgram;

/* =========================================================================
 * SESSION
 * ========================================================================= */

#define MON_STDIO_AHEAD_MAX  4096u  /* bytes 313B and 66B can see waiting (BUGS.md M7) */
#define MON_TERM_INPUT_MAX   4096u  /* SINTRAN III's own buffer size not measured (BUGS.md M7) */
#define MON_COMMAND_BUFFER   256u
#define MON_USER_NAME_MAX    32u
#define MON_COMMAND_RECORDS  128u

/* One line of the record of 70B and 317B commands (mon_command_summary). */
typedef struct MonCommandRecord {
    char     asked[48];  /* the matched command, or the given name and why it did not match */
    char     action[24]; /* carried out / refused 174B / stopped */
    unsigned count;
} MonCommandRecord;

typedef struct MonSession {
    /* The user (LOGIN in the shell, mon_config_set_current_user) */
    char user[MON_USER_NAME_MAX];

    /* The terminal: modes per device number (mon_terminal_state.c) */
    TerminalState terminals[MAX_TERMINAL_DEVICES];
    bool          input_no_wait[MAX_TERMINAL_DEVICES];
    MonTermFlags  no_terminal_flags;   /* the two words of a device with no terminal state */
    uint16_t      ue_data[MON_UE_DATA_WORDS];  /* UEDAT, 321B */
    uint16_t      terminal_no;         /* the terminal's number in SINTRAN III (1: the console) */

    /* Open files (mon_file_table.c) */
    OpenFileEntry open_files[FILE_TABLE_SIZE];
    int           file_generation;     /* nesting of programs started by 317B or 70B */
    int           scratch_counter;
    bool          terminal_file_open;  /* a second TERMINAL open holds 130B */

    /* Console: the transport of the terminal bytes and the type-ahead of the standard input */
    ConsoleIO*    console;
    int           console_wait_new;
    unsigned char stdio_ahead[MON_STDIO_AHEAD_MAX];
    size_t        stdio_ahead_head;
    size_t        stdio_ahead_count;
    bool          stdio_eof;

    /* The terminal input buffer (mon_terminal_input.c, BUGS.md M36): the bytes that went
     * through the terminal driver step when they came in (echoed then, dropped ones never
     * stored), each with its break bit, oldest first. Every terminal read takes from here. */
    uint8_t       tin_byte[MON_TERM_INPUT_MAX];
    uint8_t       tin_brk[MON_TERM_INPUT_MAX];
    size_t        tin_head;
    size_t        tin_count;
    /* The line to the own terminal is gone (SINTRAN III's FLAGB bit 5LSTA, "line dead",
     * set at a hang-up in MP-P2-TERM-DRIV): every terminal read gives 316B. Set by
     * mon_tin_line_dead, cleared when the session gets a new console. */
    bool          tin_line_dead;
    /* DFLAG bit 5ECHO of the own terminal: while on, a typed byte goes through the driver
     * step (echo, drop, break) when it comes in; the driver turns it off at the first break
     * (MP-P2-TERM-DRIV 055025B..055100B) and the bytes after it wait untested in the console,
     * to get the same step from the read that takes them, with the reader's tables (TTGET,
     * 13-MRES-SINI 110652B..110671B). On when a read finds nothing waiting (TTGET 110616B,
     * MP-P2-N500 141402B). Starts off: inference - the line before the program (the command
     * that started it) ended at its break, which turned 5ECHO off. */
    bool          tin_driver_echo;

    /* Command buffer (12B, the command line a program was started with) */
    char command_buffer[MON_COMMAND_BUFFER];
    int  command_buffer_pos;

    /* Clock: the logged-in time, the start of 114B GetTimeUsed */
    bool            clock_started;
    struct timespec clock_start;

    /* Programs: a number that goes up with each domain set (mon_config_get_run_number) */
    unsigned   run_number;
    MonProgram program;

    /* The record of 70B and 317B commands (mon_command.c) */
    MonCommandRecord commands[MON_COMMAND_RECORDS];
    size_t           command_count;
    unsigned         commands_lost;
} MonSession;

/* =========================================================================
 * SYSTEM
 * ========================================================================= */

#define MON_ROOT_PATH_MAX 512u
#define MON_BACKGROUND_RT_MAX 8u

typedef struct MonSystem {
    /* Configuration */
    char sintran_root[MON_ROOT_PATH_MAX];
    int  auto_scratch_64;

    /* Reservations of devices: shared by every user, as in SINTRAN III */
    ReservationEntry reservations[MAX_DEVICES];

    /* Clock base: 11B counts from the system start; a pinned clock for reproducible runs */
    bool            clock_pinned;
    time_t          clock_pinned_epoch;
    bool            system_started;
    struct timespec system_start;

    /* The terminal type list read from the VTM file (mon_terminal_types.c) */
    MonVtmList vtm;
    bool       vtm_loaded;

    /* The RT descriptions of the terminals' background RT programs whose address is known */
    MonRtDescription background_rt[MON_BACKGROUND_RT_MAX];
    size_t           background_rt_count;

    /* The session whose monitor call is being handled, and the one session there is today */
    MonSession* serving;
    MonSession  console;
} MonSystem;

/* The emulated SINTRAN III. */
MonSystem* mon_system(void);

/* The session whose call is being handled; outside a call, the console session. */
MonSession* mon_session(void);

/* The program now running in the session being served. */
MonProgram* mon_program(void);

/* A session as it is before anybody logs in (user GUEST, nothing open, terminal 1). */
void mon_session_init(MonSession* s);

/* Makes s the session being served (NULL: the console session) and returns the one served
 * before. mon_dispatch and mon_nd100_dispatch call it around every call with ctx->session. */
MonSession* mon_session_serve(MonSession* s);

/* The RT description a program of session s runs under: the background RT program of its
 * terminal. NULL for a terminal whose BAKnn address is not known. */
MonRtDescription* mon_session_rt(MonSession* s);

/* The loader: a program is loaded into the session being served and starts now. name may be
 * NULL. Clears the call registers; the ND-500 domain is given by mon_config_set_domain. */
void mon_program_load(MonCpuKind cpu, const char* name, uint32_t start_address);

/* The dispatch: the registers of an ND-100 program at the call now being handled. */
void mon_program_note_nd100_call(uint16_t p, uint16_t a, uint16_t d, uint16_t t, uint16_t x,
                                 uint16_t l, uint16_t b);

#endif /* MON_SESSION_H */
