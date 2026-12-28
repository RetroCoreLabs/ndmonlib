/*
 * mon_session.h - the state SINTRAN III keeps for the monitor calls, in three records.
 *
 *   MonSystem   one per emulated SINTRAN III (one shell process). The shared part: the
 *               reservations, the SINTRAN root and its files, the clock base, the terminal
 *               type list, the RT descriptions of the terminals' background programs.
 *   MonSession  one per connected user (a shell's terminal, a window, a telnet line). The user, the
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

#include "mon_call_log.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "mon_types.h"
#include "mon_config.h"          /* MonDomainInfo */
#include "mon_file_table.h"      /* OpenFileEntry, ReservationEntry, ConsoleIO */
#include "mon_terminal_state.h"  /* TerminalState, MonTermFlags, MON_UE_DATA_WORDS */
#include "mon_terminal_types.h"  /* MonVtmList */
#include "mon_nd500_state.h"     /* MonNd500Cpu */
#include "mon_device_records.h" /* MonDeviceRecord */
#include "mon_line_edit.h"     /* MonLineEdit */
#include "mon_segments.h"     /* MonSegmentTable */
#include "mon_timeq.h"
#include "mon_rt.h"           /* MonRtTable */
#include "mon_slicer.h"       /* MonSlicerRecord */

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
 * The core keeps the words in w[], as SINTRAN III keeps them, and 27B copies from w[]
 * (mon_27B_GetRTDescr.c; the copy carved from RDSC 037404B in 016-S3SRPIT). A word is kept only
 * where the shell has the state SINTRAN III keeps in it; bit n of `kept` says word n is. Kept:
 *   RSEGM (21B)  the reentrant segment: 0, none. The shells load no reentrant segment, and
 *                SINTRAN III gave 0 to PLANC-100-A-I01 and to probe MONRA on lane 2, neither of
 *                them started as a reentrant subsystem (that 0 means "none" is inference from
 *                those two runs; ND-60.062.01 Fig. 3.3 gives the name only).
 *   STATU, INIPR, ACTPR  000007B, 045616B, 045616B: an active BAKnn on lane 2 (mon_session.c, q27).
 * Not kept (BUGS.md M43): TLINK, INPRI, PRITY, DTIM1/2, DTIN1/2, STADR, SEGM1/2, WLINK,
 * ACT1S/2S, BRESL, BUFWI, TRMWI, N5WIN, RTDLG. They are SINTRAN III's own state of
 * BAKnn, not of the program the shell loaded: STADR was 042105B and SEGM 000403B for two
 * different programs on lane 2 (MONRA and PLANC-100-A-I01), so they are not the loader's start
 * address and segments; the links and RTDLG are addresses in SINTRAN III's memory, which the
 * shells do not have. No SINTRAN code was found that zeroes them when a program starts.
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
 * are never set. They are NOT the registers at a monitor call: 27B words 8..15 were the same in
 * two calls with other registers loaded (MONRA, MONRB on lane 2). */
#define MON_RT_REGISTER_WORDS 8u

/* `left`: w holds the registers an ND-100 program had at its MON 0 (mon_work_0B_ExitFromProgram), which
 * the next program of the terminal starts with (mon_nd100_start_registers). Lane 2 (nd-lang
 * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5, probe REGSA): after a program
 * ended with MON 0 and X 11 T 22 A 44 D 33 L 64 B 55, both the next :PROG file and the next reentrant
 * subsystem started with exactly those. `saved` stays as it is, so 27B is not changed by this (what 27B
 * gives for these words in the next program was not measured). */
typedef struct MonRtRegisterBlock {
    bool     saved;
    bool     left;
    uint16_t w[MON_RT_REGISTER_WORDS];
} MonRtRegisterBlock;


typedef struct MonRtDescription {
    uint16_t           terminal;  /* the terminal whose background RT program it is; 0: given to none yet */
    uint16_t           background_no; /* nn of BAKnn */
    uint16_t           address;   /* its address in SINTRAN III's memory, what 30B gives */
    const char*        name;      /* the RT program's name in SINTRAN III (BAK01) */
    uint16_t           w[MON_RT_WORDS]; /* the internal words, MON_RT_* offsets */
    uint32_t           kept;      /* bit n set: w[n] holds SINTRAN III's value (see above) */
    /* Devices connected to the RT program by 106B StartOnInterrupt: what 27B gives in A
     * (ND-860228.2 page 271; the carve: CNCNT 037350B walks two device tables and counts the
     * datafields whose owner word is this RT description). 106B has no ND-100 form and only a
     * failing ND-500 stub in ndmonlib, so nothing connects a device and the count stays 0. */
    uint16_t           connected_devices;
    MonRtRegisterBlock registers; /* the block RTDLG points at */
    /* The time slicer RTSLI's words of this program: status bits 2-5, words 2 and 3 (own priority,
     * priority), its slicer record and what LIST-RT-PROGRAMS prints (mon_slicer.h). Kept apart from
     * w[], which 27B copies: what 27B gives for these words is not measured. */
    MonSlicerRecord    slicer;
} MonRtDescription;

#define MON_RT_KEPT(n) (1u << (n))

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

/* MonProgram.name holds the host path the loader gives: the root (at most MON_ROOT_PATH_MAX,
 * 512) and the user's folder and file name after it. It was 64 bytes, which cut the path on
 * macOS, whose temporary folder alone is some 50 characters, so the dump was named after a
 * piece of "SYSTEM/" (sintranx BUGS S100). */
#define MON_PROGRAM_NAME_MAX 640u

typedef struct MonProgram {
    MonCpuKind       cpu;
    bool             loaded;          /* a loader has given the fields below */
    char             name[MON_PROGRAM_NAME_MAX]; /* the file it was loaded from, as the loader
                                          names it: a host path, root first */
    uint32_t         start_address;   /* ND-100: the :PROG start word; ND-500: not set */
    MonDomainInfo    domain;          /* ND-500: the domain placed (421B GetActiveSegment) */
    uint32_t         scratch_segments; /* ND-500: bit s set when 422B gave segment s (421B
                                          names it "(USER)SCRATCH-SEGMENT'") */
    MonCallRegisters call;            /* registers at the call now being handled */
    int64_t          started;         /* when it was loaded: Unix seconds */
    uint64_t         cpu_instructions; /* instructions its CPU executed for it (mon_cpu_executed) */
    bool
        alternative_page_table; /* ND-100: the program runs on its alternative page table (MON 33B),
                                          as the host says through mon_program_page_table_switched; false after
                                          34B and at every load */
    char             command_line[256]; /* the command buffer as it was then (12B and the lines
                                         * typed later overwrite the buffer itself) */
    uint32_t         input_taken;     /* goes up when a call gave the program terminal input or
                                         bytes of a file (mon_program_input_taken) */
    /* ND-100, 323B SegmentOverlay: the two areas (first page, page count) of the reentrant segment
     * now over the program (SPLRE keeps them in the page-owner table entry, 071271B), and whether
     * its swap copy was written (SPLRE WSEGX, 071134B: SegmentNo 0 and RSEGM 0). */
    uint16_t         overlay_area[4];
    bool             swap_written;
    /* ND-100: the segment of the reentrant subsystem the program was started as from @
     * (mon_nd100_reentrant_enter); 0 for a program started from a file. */
    uint16_t         subsystem_segment;
    /* ND-100: true from mon_nd100_reentrant_enter (the subsystem's segment over every page of it)
     * until the program's first 323B SegmentOverlay. */
    bool             subsystem_whole;
    /* ND-100, 323B: for each call page (0-177B), the reentrant segment the program's own copy of
     * that page was made from (mon_nd100_protect_violation, WREENT); 0 for none. The copy is kept
     * when that segment comes over the page again, also after another segment, and forgotten when
     * the program goes back to SegmentNo 0 (nd-lang docs/measurements/
     * reentrant-subsystem-start-2026-12-09.md section 8, probes MONSY and MONSW). */
    uint16_t         own_copy_of[0200];
    /* ND-100, 205B DEBUG function 0 (NPL GETDSEG; NDInsight L07 carve mon-analysis/205B-Debug): the
     * call makes the debugger data segment SGNUM + slot (1062B + slot) the program's first active
     * segment, RT word 14B through M1MEXY 4735B, and keeps the old one in OLDSEG. debug_act1seg is
     * that new segment number, 0 while the call was not made. debug_old_pt1_pages: bit n set for each
     * page n of page table 1 the old first segment had (the pages the run library mapped for the
     * program, read from the page table at the call); the call takes them out of the page table, as
     * lane 2 showed for page 0 (no word at 0-37B through the instruction page table at P+2, nd-lang
     * docs/measurements/round28-lane2-2026-12-13.md section 1). mon_nd100_page_fault reads both. */
    uint16_t         debug_act1seg;
    uint64_t         debug_old_pt1_pages;
} MonProgram;

/* =========================================================================
 * SESSION
 * ========================================================================= */

#define MON_STDIO_AHEAD_MAX  4096u  /* bytes 313B and 66B can see waiting (BUGS.md M7) */
#define MON_PROGRAM_DEPTH    8u     /* programs one session keeps under the running one */
#define MON_TERM_INPUT_MAX   4096u  /* room in the session record; the buffer takes MON_TERM_INPUT_TERMINAL */
/* The bytes the own terminal's input buffer takes: the input datafield's MAX, set per terminal at
 * generation (ND-60.112.01 appendix A, words 15B MAX and 20B CFREE). A typed byte that comes in when
 * CFREE is 0 is thrown away, with no BEL (MP-P2-TERM-DRIV.NPL 055000B: TINFO BONE 5BFUL; GO BFULL).
 * 72 is measured on lane 2, terminal 1 (nd-lang docs/measurements/type-ahead-2026-12-09.md). */
#define MON_TERM_INPUT_TERMINAL 72u
#define MON_COMMAND_BUFFER   256u
#define MON_USER_NAME_MAX    32u
#define MON_COMMAND_RECORDS  128u

/* What the host does for the programs of one session. Each function as the process-wide one of the
 * same name (mon.h: mon_set_execute_command, mon_set_call_command, mon_set_start_program), with the
 * host's own pointer first; NULL: the process-wide one is used. Called on the thread that makes the
 * session's calls, with the session served. */
typedef struct MonSessionHooks {
    void* host;
    int (*execute_command)(void* host, void* cpu, void* machine, const char* dom_path, const char* args);
    int (*call_command)(void* host, void* cpu, void* machine, const char* command, char* why,
                        size_t why_max);
    int (*start_program)(void* host, const char* name, const char* args);
    /* Bytes for THIS session's terminal from a program of another session (mon.h,
     * mon_set_terminal_output): called with the writer's session served; must not wait. */
    void (*terminal_output)(void* host, uint16_t terminal_no, const uint8_t* bytes, size_t count);
} MonSessionHooks;

/* One line of the record of 70B and 317B commands (mon_command_summary). */
typedef struct MonCommandRecord {
    char     asked[48];  /* the matched command, or the given name and why it did not match */
    char     action[24]; /* carried out / refused 174B / stopped */
    unsigned count;
} MonCommandRecord;

/* One monitor call, kept for a dump (mon_dump.h): written around the call, with no read of the
 * program's memory and no text. ND-100: the registers T A D X L B before and after. ND-500: the
 * addresses of the arguments, and the values of the word arguments the generated fetch read. */
#define MON_CALL_RING    64u
#define MON_CALL_ARGS    8
#define MON_CONSOLE_RING 4096u
typedef struct MonCallRecord {
    uint32_t number;
    uint32_t at;         /* ND-100: the address after the MON; ND-500: of the CALLG */
    uint32_t program_no; /* MonSession.program_no */
    bool     nd100, done, waited, halted;
    uint8_t  count;      /* of in */
    uint32_t in[MON_CALL_ARGS];
    uint32_t value[MON_CALL_ARGS];
    uint32_t value_set;  /* bit n: value[n] */
    uint16_t out[6];
    int      result;
    int32_t  error;
} MonCallRecord;

/* A terminal reached over XMSG (a TAD) has a driver that sends, beside the text, messages of its own
 * to the partner: 7SYCN, 7CESC, 7ECKM and 7BMMX (nd-lang docs/measurements/tad-driver-wire-2026-12-07.md
 * section 6; RP-P2-TAD.NPL CTOBAD, CCESC, BDECHO, BDBREA). The code that changes what they carry (the
 * log-in, the commands) calls these at the places the measurement shows; NULL on every other terminal,
 * which then prints exactly what it printed before. All on the thread that owns the SINTRAN state. */
typedef struct MonTerminalLink {
    void *ctx;
    void (*sync)(void *ctx, uint16_t word);                    /* 7SYCN with this data word */
    void (*escape_enable)(void *ctx, bool on);                 /* 7CESC 01 (on) or 00 (off) */
    void (*echo)(void *ctx, uint8_t strategy);                 /* 7ECKM with this echo strategy */
    void (*brk)(void *ctx, uint8_t strategy, uint16_t brkmax); /* 7BMMX */
    void (*flush)(void *ctx); /* what is written so far goes to the partner now (the log-out's end) */
    bool partner_echoes; /* the partner echoes what is typed (after 7ECKM 01): SINTRAN does not */
} MonTerminalLink;

typedef struct MonSession {
    /* The user (LOGIN in the shell, mon_config_set_current_user) */
    char user[MON_USER_NAME_MAX];

    /* The terminal: modes per device number (mon_terminal_state.c) */
    TerminalState terminals[MAX_TERMINAL_DEVICES];
    bool          input_no_wait[MAX_TERMINAL_DEVICES];
    MonTermFlags  no_terminal_flags;   /* the two words of a device with no terminal state */
    uint16_t      ue_data[MON_UE_DATA_WORDS];  /* UEDAT, 321B */
    /* Bits 0 to 3 of UEFLG: 321B function 3 sets the bits of the word at X, function 4 clears
     * them (UEADM 065641B in 003-S3CP; nd-lang probe MONKB on lane 2). Nothing here reads them yet. */
    uint16_t      ue_flags;
    /* The five user parameters (USPAR in SINTRAN III; 56B sets them, 57B gets them). Zero after
     * log-in and kept between the programs of a log-in: nd-lang probes MONUP, MONUQ on lane 2. */
    uint16_t      user_param[5];
    MonLastError  last_error;          /* what 321B function 7 gives (mon_terminal_state.h) */
    /* The report SINTRAN III writes on the error device after the program's run-time error (65B,
     * mon_error_report_take), for the host to print after its @; "" none. Cleared at program start. */
    char error_report[512];
    uint16_t      terminal_no;         /* the terminal's number in SINTRAN III (1: the console) */
    uint16_t      background_no;       /* nn of its background program BAKnn (mon_session_set_terminal) */
    /* The terminal's scratch file, "(SCRATCH)SCRATCHnn" (type DATA), nn background_no: opened as
     * 100B for each program and kept, pages and all, between programs and log-ins, as SINTRAN III
     * keeps it (mon_open_terminal_scratch_file). Set by mon_session_set_terminal. */
    char          scratch_file[32];
    bool          scratch_written;     /* a program of this log-in wrote it (mon_session_logout) */
    /* A program of this log-in closed it itself (43B with its number): it is not opened again before the
     * next programs of the log-in, only at the next log-in (mon_ensure_scratch_file; lane 2, probe MSCL). */
    bool          scratch_closed_by_program;

    /* Open files (mon_file_table.c) */
    OpenFileEntry open_files[FILE_TABLE_SIZE];
    int           file_generation;     /* nesting of programs started by 317B or 70B */
    int           scratch_counter;
    bool          terminal_file_open;  /* a second TERMINAL open holds 130B */

    /* Console: the transport of the terminal bytes and the type-ahead of the standard input */
    ConsoleIO*    console;
    MonTerminalLink* link;             /* NULL but on a TAD (mon_tad_driver.h) */
    int           console_wait_new;
    /* The read that found nothing typed and waits (BUGS.md M35): the address of its MON. Each
     * session has its own; a read of one terminal must not end the wait of another. */
    bool          read_wait_on;
    uint32_t      read_wait_at;
    /* 267B TimeOut and the No Wait input of the own terminal (BUGS.md M68; nd-lang probe MONTO on
     * lane 2): 0 no 1B of device 1 has found the buffer empty under No Wait in this program; 1 the
     * last such 1B did, and no 267B and no byte read since (a 267B then ends at the first byte
     * typed, RestartReason 1); 2 something came after that miss whose effect is not measured; 3 a 267B
     * after the miss ended at a typed byte; 4 then a byte was read: a 267B waits its whole time and a
     * typed byte does not end it (nd-lang probe MONZB). */
    uint8_t       tmout_arm;
    /* The end of the time a 104B or 267B waits for, made again in slices (mon_clock_hold_call_until):
     * monotonic nanoseconds (mon_clock.c monotonic_ns). Valid while the same call is made again (MonContext.wait_retry). */
    int64_t       hold_deadline_ns;
    /* A HOLD given through 70B from an ND-100 program waits in that 70B call (mon_command_line_nd100):
     * true from the HOLD's first entry until the wait is over, so the call made again after a slice of the
     * wait goes on waiting instead of reading the line again. */
    bool          command_hold_on;
    /* A command given through 70B from an ND-100 program that asks a question (OPERATOR with no text, HOLD
     * with a parameter left out; mon_command_line_nd100): true from the question until the command is carried
     * out. command_ask_at is the 70B's address, so the call made again while the answer is typed goes on
     * reading; command_ask_name the command, command_ask_params the parameters given and answered so far. */
    bool          command_ask_on;
    uint32_t      command_ask_at;
    char          command_ask_name[32];
    char          command_ask_params[160];
    /* TERMINAL-STATUS's LAST COMMAND: "last SINTRAN command or last input line entered on terminal (only first 20
     * characters)" (ND-60.128.5, @TERMINAL-STATUS). Lane 2 showed the 70B line of the program itself, as given
     * (TERM-STAT,,,,; nd-lang probe MPEB, docs/measurements/lane-b-round12-2026-12-14.md section 2). Set by the
     * 70B door of an ND-100 program (mon_command_line_nd100) and by a line given at the @ prompt
     * (mon_command_begin): another terminal that typed WHO-IS-ON at @ showed WHO-IS-ON in its row (nd-lang probe
     * TSTA, command file TST2, docs/measurements/test-system-layout-2026-12-13.md round 28). */
    char          last_command[21];
    /* A question of that command was answered (mon_command_answer, which also puts the answer in last_command): the
     * manual names "last input line entered" too; the own row after TERMINAL-STATUS's questions answered with RETURN
     * showed an empty LAST COMMAND (TSTA case 02), and another terminal after CREATE-FILE answered QQT:DATA and 0
     * showed 0 (nd-lang probe MTS1 c). */
    bool last_command_answered;
    /* A line being read inside a monitor call (mon_call_line.c): EDIT begun on the own terminal and the
     * line not ended yet; kept across the waits for the next byte. */
    bool          call_line_on;
    /* What the wait of a 104B looks at on the program's thread (mon_clock_hold_call,
     * mon_wait_time_or_typed): the run's stop flag, the own terminal's console and the number of
     * input bytes waiting when the wait was asked for. Written on the thread that makes the calls
     * just before the wait is asked for; read only by that wait, while the program waits. */
    struct MonHoldWait {
        const volatile int* stop;
        const ConsoleIO*    console;
        size_t              seen;
        /* a background program's restart flag (MonSystem.background_restart), NULL for none: set during the wait,
         * it ends the wait (mon_clock_hold_call_typed_or_restart) */
        const volatile uint8_t* restart;
    } hold_wait;
    /* A background program's 104B wait with no typed console (mon_clock_hold_call_typed_or_restart): the run's stop
     * flag and its restart flag; mon_xmsg wakes the waits when it sets the flag. */
    struct MonHoldRestartWait {
        const volatile int*     stop;
        const volatile uint8_t* restart;
    } hold_restart_wait;
    /* An RT program's 104B wait (mon_clock_hold_call_cut): the run's stop flag and the program's hold_cut, which RT of it
     * sets (MonRtProgram.hold_cut; nd-lang probe RTWT). */
    struct MonHoldCutWait {
        const volatile int* stop;
        const volatile int* cut;
    } hold_cut_wait;
    /* The host's program thread does the input waits (mon_console_wait_begin), so that the
     * thread that owns the SINTRAN state never waits for a key: a read of a whole line from a
     * typed console (503B, 511B) then waits, not committed, until the line is there, in place
     * of a console read that waits inside the call. Set by the run libraries. */
    bool          reads_wait_outside;
    /* A read that waits, not committed (nothing typed yet, or part of its line): the address
     * of its MON. 511B writes its prompt once for it (BUGS.md M242). */
    bool          part_line_on;
    uint32_t      part_line_at;
    unsigned char stdio_ahead[MON_STDIO_AHEAD_MAX];
    size_t        stdio_ahead_head;
    size_t        stdio_ahead_count;
    bool          stdio_eof;

    /* The terminal input buffer (mon_terminal_input.c, BUGS.md M36): the bytes that went
     * through the terminal driver step when they came in (echoed then, dropped ones never
     * stored), each with its break bit, oldest first. Every terminal read takes from here. */
    uint8_t       tin_byte[MON_TERM_INPUT_MAX];
    uint8_t       tin_brk[MON_TERM_INPUT_MAX];
    /* 1: the byte came in while the driver did not have echo control (DFLAG 5ECHO off): stored
     * without the echo and break tests (MP-P2-TERM-DRIV 055026B..055050B), which the read that
     * takes it does, with the tables then in force (TTGET). Its tin_brk is not set yet. */
    uint8_t       tin_untested[MON_TERM_INPUT_MAX];
    size_t        tin_head;
    size_t        tin_count;
    /* The line to the own terminal is gone (SINTRAN III's FLAGB bit 5LSTA, "line dead",
     * set at a hang-up in MP-P2-TERM-DRIV): every terminal read gives 316B. Set by
     * mon_tin_line_dead, cleared when the session gets a new console. */
    bool          tin_line_dead;
    /* DFLAG bit 5ECHO of the own terminal: while on, a typed byte goes through the driver
     * step (echo, drop, break) when it comes in; the driver turns it off at the first break
     * (MP-P2-TERM-DRIV 055025B..055100B) and the bytes after it are stored untested
     * (tin_untested), to get the same step from the read that takes them, with the reader's tables (TTGET,
     * 13-MRES-SINI 110652B..110671B). On when a read finds nothing waiting (TTGET 110616B,
     * MP-P2-N500 141402B). Starts off: inference - the line before the program (the command
     * that started it) ended at its break, which turned 5ECHO off. */
    bool          tin_driver_echo;   /* only for a session whose terminal has no record: else the
                                        record's DFLAG bit 0 (mon_driver_echo, BUGS M125) */
    /* A program waits for input on the own terminal (the input datafield's word 4, ISTAT, not 0):
     * set when a read found the buffer empty and goes to wait, cleared when a read takes a byte.
     * TSTBA gives the time slicer's break bit only while it is set (mon_slicer.h). */
    bool          tin_reader_waits;
    /* The program is inside a monitor call that waits (Ronny's answer to question 30, 2026-12-22): set
     * when a call of this session asked for a wait (mon_request_wait), cleared by the next call taken
     * (the call made again after its wait, or any other) and when a program is loaded. TERMINAL-STATUS
     * for another terminal tells "running" (USER) from "inside such a wait" with it. */
    bool mon_call_waits;
    uint32_t mon_call_waits_number; /* the monitor call that waits, while mon_call_waits */
    /* An escape character typed while 5IESC was clear (escape on) that is still in the console when
     * 5IESC is set: SINTRAN III decided break when it was typed (CALL ESCAPE, MP-P2-TERM-DRIV 054756B,
     * on every byte as it comes in), so it stays a break whatever 5IESC is when it is taken (BUGS M128).
     * Set by mon_escape_enabled_of, cleared when the escape character is taken. */
    bool          tin_escape_typed_on;
    /* An ESCAPE typed while 303B ELOFF had escape and local off (FLAGB 5ESCLOFF): kept, not a break,
     * and carried out by the next 302B ELON (SINTRAN's FLAGB 5WESC, NPL RP-P2-MONCALLS.NPL; nd-lang
     * probe M2EL on lane 2). Set by mon_console_poll_user_break, cleared by 302B. */
    bool escape_kept;
    /* The LOCAL character typed while 303B ELOFF had escape and local off, with a 276B handler on: kept,
     * not taken, and carried out by the next 302B ELON, which goes on at the handler (SINTRAN's FLAGB 5WLOC,
     * NPL RP-P2-MONCALLS.NPL; nd-lang probe M2LO on lane 2, boot 532). Set by
     * mon_console_computing_to_handler, cleared by 302B. */
    bool local_kept;
    /* DFLAG bit 5ALEC of the own terminal, "whole buffer is echoed by driver": set by the driver
     * at a break that leaves the buffer full (FYLLE = HENTE after the byte is put), cleared at
     * any other break by the driver (13-MRES-SINI.NPL lines 89-95) and by a read that finds the
     * buffer empty (line 247). While set, a byte the driver did not test gets no echo test when
     * a read takes it (TTGET, lines 260-264). */
    bool          tin_all_echoed;

    /* Command buffer (12B, the command line a program was started with) */
    char command_buffer[MON_COMMAND_BUFFER];
    int  command_buffer_pos;
    /* The terminal's line editor, SINTRAN III's EDIT 026060 (mon_line_edit.h): the @ prompt of a
     * front end that has one (sintranx) and MONED (013-S3SCP 026056B, EDIT with T 1), which reads
     * the line for 1B on device 0 from an ND-100 program once its command line is read
     * (mon_1B_InByte.c), edit against its one old line, as on lane 2 (a CTRL-D at a program's
     * device-0 read copied the @ line). moned_on: 4B and 3B made and the reading begun; kept
     * across the waits for the next byte. A front end touches line_edit only while no program of
     * the session runs. */
    MonLineEdit line_edit;
    bool moned_on;

    /* Clock: the logged-in time, the start of 114B GetTimeUsed */
    bool            clock_started;
    struct timespec clock_start;

    /* The session list (mon_session_add), and the log-in */
    struct MonSession* next;
    bool     listed;
    bool     logged_in;       /* a user is logged in: a line in WHO-IS-ON */
    uint32_t log_in_failures; /* wrong attempts since the last log-in (mon_login.h) */
    bool     logging_in;      /* at ENTER or PASSWORD (mon_login.h) */
    char     old_user[MON_USER_NAME_MAX]; /* the user logged in, while 241B NewUser has set another */
    char     entered_user[MON_USER_NAME_MAX]; /* whose enter count this session's log-in raised
                                                 (mon_config_user_entered); empty: none */

    /* The RT program this session runs (mon_rt.h; the host sets it, MonRtHost): a session of an RT
     * program has no terminal of its own. Device 1 to it, measured on lane 2 with the console
     * logged in (nd-lang docs/measurements/rt-loading-lane2-2026-12-05.md section 4, DEV1A, DEV1B):
     * OUTBT writes on the console (the host's ConsoleIO of this session takes the bytes), INBT gives
     * error 5, RESRV gives -1. NULL: a terminal's session. */
    MonRtProgram* rt_program;

    /* Programs: a number that goes up with each domain set (mon_config_get_run_number) */
    unsigned   run_number;
    MonProgram program;    /* the program running now */
    /* CPU used since the log-in, per machine (MonCpuKind): the instructions the run libraries
     * reported (mon_cpu_executed) and whether one was ever reported (TIME-USED prints the ND-500
     * line only for a user who has used it, nd-lang sintran-command-lines-2026-12-02.md section 4). */
    uint64_t   cpu_instructions[3];
    bool       cpu_used[3];
    MonProgram callers[MON_PROGRAM_DEPTH]; /* the programs under it, the first one first */
    unsigned   caller_count;
    uint32_t   program_no; /* programs loaded in this session */
    MonSessionHooks hooks; /* the host's, for this session (mon_session_set_hooks) */
    bool       ended;      /* mon_session_end: a call still made for it is refused by name */
    /* GOTO-USER's default address: SINTRAN III's word 144330B, written by every program start
     * (S3CP 014217B), by LOAD-BINARY's preamble (071036B) and by GOTO-USER's own number (070545B,
     * 035705B into 144330B). goto_known false: nothing of this session wrote it. */
    bool       goto_known;
    uint16_t   goto_address;
    /* 325B BatchModeEcho (mon_325B_BatchModeEcho.c, BUGS.md M115): the mask set in the last job (0 at a job's
     * start; a mask set at @ before any job is not kept, probe Q325), whether a MODE or batch job has started in
     * this session (mon_mode_begin, mon_mode_begin_batch), and whether the last one was a batch job (in one the mask is not
     * kept, probe Q325E). What the mask does to the echo was not measured. */
    uint16_t   batch_echo_mask;
    bool       mode_job_started;
    bool       echo_job_batch;


    /* The monitor-call log (mon_call_log.h): on while call_log_write is set */
    MonCallLogWrite call_log_write;
    void          *call_log_host;
    char           call_log_machine[16];
    uint32_t       call_log_count;

    /* For a dump (mon_dump.h): the last monitor calls, and the last bytes written to the
     * terminal */
    MonCallRecord calls[MON_CALL_RING];
    uint32_t      call_count;
    uint32_t      call_now;
    uint8_t       console_out[MON_CONSOLE_RING];
    uint32_t      console_out_count;

    /* The record of 70B and 317B commands (mon_command.c) */
    MonCommandRecord commands[MON_COMMAND_RECORDS];
    size_t           command_count;
    unsigned         commands_lost;

    /* FLBGTERM, the background termination handling of this terminal: bit 0 user break, bit 1 fatal error. Set by
     * ENABLE-TERMINATION-HANDLING B and by MON 206B (EnDisFlag 1 sets the Flag's bits, 0 clears them); kept after
     * the program ends (lane 2, nd-lang command file TRM2). Nothing runs the termination commands yet (BUGS.md). */
    uint16_t bg_term;
    /* The termination commands waiting to run on this terminal (mon_mode_termination_next): 0 none, 1 after a MODE
     * job ended, 2 after a user break; term_run_at is the next one. */
    uint8_t term_run;
    uint16_t term_run_at;

    /* The question a command at the @ prompt has open (mon_command_line.h), or NULL */
    struct MonCommandPending* pending_command;
    /* The RT LOADER running in this session (mon_rt_loader.h); NULL: none */
    struct MonRtLoader* rt_loader;

    /* The MODE jobs running in this session, or NULL (mon_mode.c; freed by mon_session_end) */
    struct MonModeState* mode;

    /* What the program's XFRCV with XFWTF waits on (mon_xmsg.h MonXmsgWait: the run's stop flag
     * and MonSystem.xmsg_events), set by the 200B door before it asks for the wait; read on the
     * program's thread until the wait returns. */
    struct { const volatile int* stop; const uint64_t* events; } xmsg_wait;

    /* XFSMC (200B T 44B, start multi-call): the last list of calls the program gave, as the XMSG
     * kernel keeps it in its own area for the task (L03 MFSMC 124033B copies 8*NCALLS bytes there
     * through XCOPY and ends them with -1; NCALLS 0 or -1 runs that copy again). task: the XMSG
     * task it was given by (0: none yet); n: how many calls; words: T, A, D, X of each. At most
     * 10B calls (X4MCB: nd-lang probe MONZZ on lane 2; the D100 dump of segments 33/34 holds 5). */
    struct { uint32_t task; uint16_t n; uint16_t words[010u * 4u]; } xmsg_multicall;
} MonSession;

/* =========================================================================
 * SYSTEM
 * ========================================================================= */

#define MON_ROOT_PATH_MAX 512u
#define MON_TERMINALS_MAX 256u
#define MON_BACKGROUND_MAX 99u      /* two digits in SCRATCHnn; the pack's own count not measured */

/* =========================================================================
 * TAD RECORDS (mon_tad.h)
 *
 * One record per TAD (a terminal reached over XMSG), logical device numbers 1400B (768) and up.
 * SINTRAN III has as many as its generation built (one generated entry each, NDInsight
 * SINTRAN/NPL-SOURCE-2/NPL-CLEAN/03-SIN3-GEN.NPL lines 444-491); here they are the TAD numbers of
 * the terminal list (mon_system_set_terminals; lane 2 has ten, 768-777). TADADM looks up 768 to
 * 863 (L image 113276-113277), so 96 at most.
 *
 * The fields are the datafield words measured on lane 2 (nd-lang docs/measurements/
 * tad-login-lane2-2026-12-07.md section 3), names from the M release information ND-860230-7A
 * pages 87-89. Only words measured to change in a step, and the ones TADADM reads, are kept.
 * ========================================================================= */

#define MON_TAD_FIRST 01400u /* 768 */
#define MON_TAD_MAX 96u

typedef struct MonTad {
    uint16_t lu;     /* logical device number, 768 and up */
    uint16_t portno; /* input -3B PORTNO: the TAD's XMSG port, 0 = free */
    uint16_t dflag;  /* input -12B DFLAG: 40B from ESCAPE to log-out */
    uint16_t flagb;  /* input 42B FLAGB: 40B bound, 2B logged in, 100000B disconnected */
    uint16_t bstate; /* input 22B BSTATE: 11B at ENTER, 1B logged in, 0 after log-out */
    uint16_t dbprog; /* input 24B DBPROG: RT description of the background program; kept after
                        log-out and disconnect */
    uint16_t tinfo;  /* input -45B TINFO: 0 in every measured step */
    uint16_t tadtyp; /* input -21B TADTYP: 0 on lane 2 (@TADADM TYP 0) */
    uint16_t fbsiz;  /* input -13B FBSIZ: 410B on lane 2 */
    /* The partner: output -2B/-1B PRTN1/PRTN2 = its system and port magic number; and the port
       number XFM2P gives for that magic number (the partner PORTNO column of @TADADM). */
    uint16_t partner_system;
    uint32_t partner_magic;
    uint16_t partner_port;
    /* From the 28h record after the log-in: @TADADM's USER, SYSTEM and TERMNO. */
    char user[17];
    char system[33];
    uint16_t termno;
} MonTad;

/* MonSystem.initial_friend_access after a start: READ */
#define MON_INITIAL_FRIEND_ACCESS_DEFAULT 0x01u

/** At most this many background termination commands (MonSystem.term_commands); not measured. */
#define MON_TERM_COMMANDS_MAX 8
/** The longest background termination command kept, with its NUL; not measured. */
#define MON_TERM_COMMAND_LEN 120

typedef struct MonSystem {
    /* Configuration */
    char sintran_root[MON_ROOT_PATH_MAX];
    int  auto_scratch_64;

    /* The ND-100 machine this SINTRAN runs on, as the host set it (mon_config_set_nd100_machine): the CPU
     * (100 = ND-100/CX, 110 = ND-110/CX, 120 = ND-120/CX) and the floating point (32 or 48 bits). 262B gives
     * the bytes SINTRAN III gave on that machine. Default 100 and 48, the lane-2 machine. */
    int  nd100_cpu;
    int  nd100_fpu;
    /* The ND-500 machine (mon_config_set_nd500_machine): model and microprogram number. Default 5800 and 11930. */
    int      nd500_model;
    unsigned nd500_micro;

    /* Reservations of devices: shared by every user, as in SINTRAN III */
    ReservationEntry reservations[MAX_DEVICES];

    /* The files open in any session (mon_file_table.c share_answer) */
    MonOpenFile* open_list;
    /* Opens by an RT program that are not on open_list (an ND-500 extend open holds no record): LIST-RTOPEN-FILES
     * cannot name them, so it stops while there are any. */
    unsigned rt_opens_unlisted;

    /* Clock base: 11B counts from the system start; a pinned clock for reproducible runs */
    bool            clock_pinned;
    time_t          clock_pinned_epoch;
    int64_t         clock_offset;   /* seconds added to the host clock by mon_clock_set (111B) */
    time_t          clock_hour24_end; /* 0, or the clock time (as mon_clock_now) at which an hour 24 set by
                                         mon_clock_set ends: in the hour before it the clock reads 24.mm of
                                         the day set (KALDR tests the hour only when the minute carries) */
    bool            system_started;
    struct timespec system_start;

    /* The terminal type list read from the VTM file (mon_terminal_types.c) */
    MonVtmList vtm;
    bool       vtm_loaded;

    /* The RT descriptions of the terminals' background RT programs whose address is known */
    MonRtDescription background_rt[MON_BACKGROUND_MAX];
    size_t           background_rt_count;

    /* SINTRAN III's own RT programs (not the background programs, not the RT LOADER's) are in
     * mon_rt_table (mon_rt_table.h): every generated program at its carved address, its words as
     * carved (owner decision 2026-12-19, replacing the one-at-a-time list of 2026-12-18). Measured on
     * lane 2: DUMMY: 151B gave 012071B (nd-lang probe MONMC A); LIST-RT-DESCRIPTION DUMMY showed ACTIVE,
     * segments 0 and 0, NPIT 10B, APIT 7B, ring 2, priority 0, START ADDRESS 40441B, P 040442B, the rest
     * 0 (nd-lang tools/image/lane2-commands/RTDUMMY.cmds, 2026-12-18); DUMMY is also RT index 0
     * (XMSG_RT_INDEX_0 in mon_200B_XMSGFunction.c). STSIN: 151B gave 012117B (nd-lang probe RTA151);
     * LIST-RT-DESCRIPTION STSIN showed BACKGROUND PROGRAM, PASSIVE, segments 27B and 5B, START ADDRESS
     * 6101B, its X and T 012117B. */

    /* The terminal each background program is given to, by nn - 1 (0: none yet). A terminal keeps
     * its program, also after the log-out (measured; mon_session_set_terminal). */
    uint16_t background_terminal[MON_BACKGROUND_MAX];

    /* The restart flag of each background program BAKnn, by nn - 1: 1 when an XMSG message reached
     * a port whose wake-up bit it set (mon_xmsg_send); its next 104B SuspendProgram then comes back
     * at once and clears it (nd-lang probes MONYL, MONYM, MONYP on lane 2, nd-lang docs/measurements/xmsg-background-wake-2026-12-06.md
     * there). 2: left set when the program ended (MONYO: it was not started again); what a later
     * program's 104B does then is not measured and stops by name. 0: clear. */
    uint8_t  background_restart[MON_BACKGROUND_MAX];

    /* The logical device numbers of the terminals this SINTRAN has, in terminal order, TADs last
     * (mon_system_set_terminals) */
    uint16_t terminals[MON_TERMINALS_MAX];
    size_t   terminal_count;
    /* The logical-device database (mon_device_records.h): one datafield record per terminal of the list,
     * in list order, with the terminal type CTTYP and the 52B mode. Filled from DEVICES.JSON of devices_root
     * at the first lookup (mon_device_record). They replace the per-terminal mode and the "type of a free
     * terminal" arrays: the type and the mode stay with the terminal over log-outs and log-ins (nd-lang
     * probe GTOT; commands TTL and TML on lane 2). */
    MonDeviceRecord devices[MON_TERMINALS_MAX];
    size_t          devices_count;
    char            devices_root[MON_ROOT_PATH_MAX];
    /* SET-INITIAL-FRIEND-ACCESS: the access the next CREATE-FRIEND of any user gives, R=1 W=2 A=4 C=8 D=16. One
     * value for every user (lane 2: a friend made by FRX got what SYSTEM had set). Kept in memory only, as
     * SINTRAN III does: after a new start of the lane-2 pack a new friend got READ again (nd-lang
     * docs/measurements/per-user-settings-2026-12-09.md). READ at start, what CREATE-FRIEND gave after a boot
     * with no SET-INITIAL-FRIEND-ACCESS (friends-2026-12-09.md section 2; the manual says RWA). */
    unsigned initial_friend_access;

    /* What the line after the version line says at a log-in (mon_login.h); empty: no such line. The
     * lane-2 pack has "--- RETROCORE EMULATED L ---": it is the system's own text. */
    char system_name[64];

    /* SET-UNAVAILABLE and SET-AVAILABLE (SINTRAN III's UNAFL, word 004107B of segment 23 on lane 2; nd-lang
     * docs/measurements/tad-login-lane2-2026-12-07.md section 1 and log-in-out-2026-12-02.md): while set, ESCAPE on
     * every terminal but terminal 1 answers "SYSTEM UNAVAILABLE" and unavailable_text instead of the log-in
     * (mon_login_begin). A booted lane-2 pack starts with UNAFL set until a SET-AVAILABLE; ndmonlib starts with it
     * clear, as the host gives no start-up MODE file that would give SET-AVAILABLE. unavailable_text is the text as
     * typed, each '$' a line end. */
    bool unavailable;
    char unavailable_text[128];

    /* The session whose monitor call is being handled; the console session, on the list from the start
     * (mon_session_remove); the list. */
    MonSession* serving;
    MonSession  console;
    MonSession* sessions;

    /* Instructions a second of each machine's CPU (MonCpuKind), as its run library's own model of
     * the machine gives it (mon_cpu_rate_set); 0: not given, and CPU time cannot be told. */
    uint64_t cpu_per_second[3];

    /* The named segments and reentrant subsystems (mon_segments.h); read from SEGMENTS.JSON at the
     * first lookup in a SINTRAN root */
    MonSegmentTable segment_table;

    /* The RT LOADER's segments and the RT descriptions of RT programs (mon_rt.h); memory only */
    MonRtTable rt;
    /* SINTRAN's time queue (mon_timeq.h): the programs waiting for a time, stepped by the 20 ms tick */
    MonTimeQueue timeq;

    /* XMSG (mon_xmsg.h, docs/plan-xmsg.md): the starts of XMSG since the system start, as XFDUM
     * gives them in X (1 on lane 2 after its boot, nd-lang probe MONXA); 0: not started. */
    uint16_t xmsg_starts;
    /* The XMSG system number (mon_xmsg_system_set_number): the high word of every local magic
     * number. Given by the host (sintranx: a named setting, default 900; lane 2: 100); 0 = not
     * given, and XFP2M stops by name. */
    uint16_t xmsg_system_number;
    /* The local XMSG system name (mon_xmsg_system_set_name), as XMSG-COMMAND DEFINE-LOCAL-SYSTEM
     * and DEFINE-REMOTE-NAME give it on SINTRAN III: XROUT's XSGNI shows it as the system row
     * (port word 1). Empty = none given. */
    char     xmsg_system_name[16];
    /* The XMSG tables (ports, message elements, tasks) while XMSG runs; NULL otherwise. Owned by
     * the central SINTRAN thread, as every part of this record. */
    struct MonXmsg *xmsg;
    /* Messages queued on ports since the system start (mon_xmsg_set_events): written by the
     * central thread only, atomically; read by a program's thread while it waits in XFRCV with
     * XFWTF (mon_xmsg_wait). Outlives the tables, so a wait never reads freed memory. */
    uint64_t xmsg_events;

    /* The TADs (mon_tad.h), made from the terminal list. */
    MonTad tads[MON_TAD_MAX];
    size_t tad_count;
    /* TADADM's round-robin place: the TAD index its next free-TAD search starts at. */
    uint16_t tad_next;
    /* UNAFL (segment 23 word 004107B on lane 2): non-zero = the system is unavailable, and ESCAPE on
     * any terminal but 1 is refused (SET-UNAVAILABLE / SET-AVAILABLE, mon_tad.h). */
    uint16_t unafl;

    /* The batch processes, the initial commands and the error device (mon_batch.h). A running batch
     * process has its own session on the session list (WHO-IS-ON); 5 processes as on lane 2. */
    MonSession batch[5];
    bool       batch_running[5];
    /* Each process's INLOG word (L07 145461B, the datafield word TERMINAL-STATUS tests) as not 0, and its TIMON
     * (144115B, the time OUT OF counts from), as mon_batch_start sets them: only for a process the initial
     * commands start; kept over ABORT-BATCH and a typed BATCH (lane 2 TSB2, TSB4, TSB5). */
    bool            batch_inlog[5];
    struct timespec batch_timon[5];
    /* True while the host carries out the initial commands (mon_initial_commands_set_running). */
    bool       initial_running;
    char       initial_commands[32][120];
    size_t     initial_count;
    uint16_t   error_device;
    bool       error_device_set;

    /* The background termination commands: DEFINE-TERMINATION-HANDLING B,<command> makes the first one,
     * NEXT-TERMINATION-COMMAND adds one (manual ND-60.128.5 page 81: one global set, as INITIAL-COMMAND).
     * term_count 0: none defined (TRMDEF 0, so MON 206B from a background program gives 174B). How many lines
     * SINTRAN keeps and how long one may be were not measured: more stops by name. */
    char       term_commands[MON_TERM_COMMANDS_MAX][MON_TERM_COMMAND_LEN];
    size_t     term_count;

    /* 205B DEBUG: the debugger slots, NPL DBGPROGS (L07 DBGPR 114064B, indexed 1..MXSDB): the RT
     * description each slot was given to by function 0 (RTREF), NULL for a free slot; [0] is slot 1.
     * Slots 1 and 2 are kept, the two measured on lane 2 (two terminals, nd-lang LB7S): MXSDB (the word
     * at 5114B) was not read, so a third slot stops by name (BUGS.md M113). Freed only by function 5. */
    const MonRtDescription* debug_programs[2];

    /* The ND-500 CPUs of this system: started since the system start, and their 60B reservation
     * (mon_nd500_state.h). */
    MonNd500Cpu nd500_cpu[MON_ND500_CPUS];
} MonSystem;

/* The host checks, before mon_init, that it was compiled against the same records as the library:
 * MON_LAYOUT_CHECK(why, why_max) gives the host's own sizeof of MonSystem, MonSession and MonProgram to
 * mon_layout_check, which compares them with the sizes compiled into the library. 0 and why "" when they
 * are the same; -1 and why naming the record and both sizes when one differs, and the host stops.
 * Why (sintranx BUGS S108): a host and a library built from two versions of this header read every
 * field after the change at the wrong place, with no error. */
int mon_layout_check(size_t system_size, size_t session_size, size_t program_size, char* why, size_t why_max);
#define MON_LAYOUT_CHECK(why, why_max) \
    mon_layout_check(sizeof(MonSystem), sizeof(MonSession), sizeof(MonProgram), (why), (why_max))

/* The start of ndmonlib for a host that runs programs on it (the nd100x shell, nd-lang
 * docs/ndmon-to-ndmonlib-2026-12-19.md step C): the SINTRAN root (when root is given and not empty; else it
 * stays), the current user (user, or SYSTEM), the layout check (as MON_LAYOUT_CHECK, with the host's own
 * sizes), mon_init, the file table emptied, the terminal-type file looked for again under the root and
 * user, console as the console (NULL: none), and the summary of 70B commands at the process's end
 * (mon_command_summary, registered once). The root and the user come first: mon_init opens the terminal's
 * scratch file under the root. 0, or -1 with why when the layout differs; nothing is started then. Use
 * MON_HOST_START, which gives the sizes as the host was built. */
int mon_host_start(size_t system_size, size_t session_size, size_t program_size, const char* root, const char* user,
                   ConsoleIO* console, char* why, size_t why_max);
#define MON_HOST_START(root, user, console, why, why_max)                                                    \
    mon_host_start(sizeof(MonSystem), sizeof(MonSession), sizeof(MonProgram), (root), (user), (console), (why), \
                   (why_max))

/* The emulated SINTRAN III. */
MonSystem* mon_system(void);

/* The session whose call is being handled; outside a call, the console session. */
MonSession* mon_session(void);

/* The user whose rights session s has: "RT" for an RT program (MonSession.rt_program), whatever user the session
 * holds, else the session's user. Lane 2: nd-lang probes MONDA and MONDB (an RT program opens files as user RT,
 * docs/measurements/moncall-220b-access-rt-2026-12-10.md) and NOTIS lane row RT44 (MON lane low boot 767: 44B of
 * SYSTEM's and RT's entries took the skip return). The user an RT session holds is not measured (BUGS.md M265). */
const char* mon_session_rights_user(const MonSession* s);

/* The program now running in the session being served. */
MonProgram* mon_program(void);

/* A host that keeps the caller while another program runs in the same session (SINTRAN III ends the
 * caller of 317B and 70B: no push there). push: the running program's record is kept and an empty one
 * takes its place; files opened from now on are the new program's (mon_file_table_push_generation).
 * Gives 0, or -1 and does nothing when MON_PROGRAM_DEPTH records are kept. pop, after the new
 * program's end: the caller's record is back; -1 when none is kept. In the session being served. */
int mon_program_push(void);
int mon_program_pop(void);

/* The host's functions for session s (NULL: the console session); hooks NULL: none of its own. */
void mon_session_set_hooks(MonSession* s, const MonSessionHooks* hooks);

/* A session as it is before anybody logs in (user GUEST, nothing open, terminal 1). */
void mon_session_init(MonSession* s);

/* Gives session s its terminal number, and the terminal's background program and scratch file with
 * it. Measured on lane 2 (SINTRAN III VSX/500 L on nd100x; nd-lang docs/measurements/
 * sessions-2026-12-02.md): the console (terminal 1) has BAK01 and SCRATCH01; another terminal gets
 * the lowest number no terminal has had at its first ESCAPE (not at the log-in), and keeps it after
 * the log-out, while other terminals come and go, until the system stops. With no number left
 * background_no is 0 and scratch_file empty. */
void mon_session_set_terminal(MonSession* s, uint16_t terminal_no);

/* Which terminals this SINTRAN has: their logical device numbers in terminal order, a host's setting (the
 * generation decides it in SINTRAN III). numbers NULL: the lane-2 pack's (SINTRAN III VSX/500 L; read with
 * @TERMINAL-STATUS, nd-lang docs/measurements/terminal-numbers-2026-12-02.md): 1, 44B to 47B, 60B to 67B, 7, 17B,
 * 52B to 57B, 70B to 77B, 1040B to 1052B, and the TADs 1400B to 1411B. 0; or -1 and why, with nothing changed:
 * no number, more than MON_TERMINALS_MAX, one twice, one that is 0, a file number (100B to 177B) or above
 * 3777B. At the start of the host: a session on the list keeps the number it has. */
int mon_system_set_terminals(const uint16_t* numbers, size_t count, char* why, size_t why_max);

/* A terminal access device (1400B to 1537B, appendix B): for log-ins over XMSG, never given by
 * mon_session_add(s, 0). */
bool mon_terminal_is_tad(uint32_t dev);
/* An MTAD line of the lane-2 pack (CHMTA; nd-lang probes M2DT and M2DU): 263B gives DevAttr bit 1000B for it. */
bool mon_terminal_is_mtad(uint32_t dev);

/* The background program BAKnn of a terminal: the one it has, else the lowest free one, given to it
 * from now on (as at a log-in); 0: none left. */
uint16_t mon_background_give(uint16_t terminal_no);

/* dev is another terminal of the list than the own one of the session served. */
bool mon_is_other_terminal(uint32_t dev);

/* dev is another terminal of the list: *other its session, or NULL and true when nobody has it. Otherwise *other
 * is left as it is, and false. */
bool mon_terminal_other_session(uint32_t dev, MonSession** other);

/* dev is a number with no device (11B and the like by the table of 0 to 77B; 777B): what the calls answer was
 * measured for 11B and 777B on lane 2 (nd-lang probes MONTN, GTNA). Not a number an ND-500 program gave a
 * file. */
bool mon_is_no_device(uint32_t dev);

/* dev is a character device 3 to 77B of the table of 0 to 77B that is no terminal: on the lane-2 pack only 3, paper
 * tape punch 1. What 2B, 22B, 24B, 162B and 504B answer for it was measured on lane 2 (nd-lang probes DEV502, DEV503,
 * DEV504; BUGS.md H19). Not a number an ND-500 program gave a file. */
bool mon_is_plain_char_device(uint32_t dev);

/* A user is logged in, or logging in, at the console (terminal 1): the case in which device 1 of an
 * RT program was measured (MonSession.rt_program; nd-lang rt-loading-lane2-2026-12-05.md section 4). */
bool mon_console_user_on(void);

/* Puts s on the list of sessions with a terminal, as terminal_no, the logical device number; 0: the first
 * terminal of the system's list that no session has, a TAD never. Gives the number (mon_session_set_terminal),
 * or 0 and does nothing: the number is not on the system's list, is taken, or none is free, or no background
 * program is left, or s is on the list; mon_session_add_why says which. A session without a
 * terminal (only mon_file_ calls) is not put on it: no number, no line in WHO-IS-ON; the file rules
 * hold for it all the same. On the thread that owns the SINTRAN state. */
uint16_t mon_session_add(MonSession* s, uint16_t terminal_no);
uint16_t mon_session_add_why(MonSession* s, uint16_t terminal_no, char* why, size_t why_max);

/* Takes s off the list (nothing when it is not on it), before its record is freed. Releases nothing:
 * mon_session_end does that. NULL: the console session. A host at whose console nobody sits takes it
 * off at its start; number 1, BAK01 and SCRATCH01 are then free for its first terminal
 * (mon_session_add with 0 or 1). mon_session_init of the console session puts it back. */
void mon_session_remove(MonSession* s);

/* Closes the terminal scratch file the session holds open, content and length kept (no log-out); in
 * mon_file_table.c. For mon_session_remove: a session off the list has no terminal and holds none
 * (sintranx BUGS S43). */
void mon_file_table_close_terminal_scratch(MonSession* session);

/* What a LOGOUT typed by the user releases in the session being served: what mon_session_end gives
 * back (files, reservations, the scratch file this log-in wrote), but the session goes on, its console
 * is still there. The log-out itself, its text and the user's log-in are the shell's. */
void mon_session_logout(void);

/* The console of session s (NULL: the console session) is gone: its window closed, its telnet line
 * dropped, its shell process ends - normally or not. Gives back what the session holds, and nothing more:
 * its open files are closed, its device reservations given back, the terminal's scratch file set to 0 if this
 * session wrote it, and its program is taken as ended: a monitor call still made for the session stops
 * the program by name and reaches no table (until mon_program_load or mon_session_init). Other sessions
 * of the same user keep their files and reservations. Not a log-out: no text, the user stays as it is.
 * On the thread that owns the SINTRAN state; twice is harmless, so is a session that never ran a program,
 * or whose program died by a fault. The host stops a running program itself (its stop flag first,
 * then its wait counter); only after the program's thread has ended may the record be freed. The written
 * pages of a file connected as a segment (412B) are brought back only by a close made while the
 * program's CPU can be read: end the program before the session to keep them. */
void mon_session_end(MonSession* s);

/* The dispatch: 1 when the session served has ended; the program is then stopped by name. */
int mon_session_call_refused(struct MonContext* ctx);

/* Makes s the session being served (NULL: the console session) and returns the one served
 * before. mon_dispatch and mon_nd100_dispatch call it around every call with ctx->session. */
MonSession* mon_session_serve(MonSession* s);

/* The RT description a program of session s runs under: the background RT program of its
 * terminal. NULL for a terminal whose BAKnn address is not known. */
MonRtDescription* mon_session_rt(MonSession* s);

/* The loader: a program is loaded into the session being served and starts now. name may be
 * NULL. Clears the call registers; the ND-500 domain is given by mon_config_set_domain. */
void mon_program_load(MonCpuKind cpu, const char* name, uint32_t start_address);

/* The page-table switch (Ronny's answer to question 38, 2026-12-22). The host that keeps an ND-100 program's page
 * tables (nd100x) calls this for the program of the session being served when the program switches: true after MON
 * 33B (to the alternative page table), false after MON 34B (back to the normal one). ndmonlib does not switch
 * anything; calls that SINTRAN refuses after 33B stop by name until each is measured (BUGS M183). Call it on the
 * thread that runs ndmonlib's calls (sintranx: the kernel thread). */
void mon_program_page_table_switched(bool alternative);

/* CPU time. A run library reports the instructions its CPU executed for the program of the session
 * being served (mon_session()), as they run: at each monitor call and at the end of the program.
 * They count for the program and for the user since the log-in. mon_cpu_rate_set gives how many
 * instructions are one second of that machine; the run library takes it from its own model of the
 * machine and never from a host clock. mon_cpu_time_units gives the time in basic time units
 * (1/50 s): 0, or -1 when instructions ran and no rate was given (TIME-USED and 114B then stop by
 * name); with no instructions it is 0 whatever the rate. */
void mon_cpu_executed(MonCpuKind cpu, uint64_t instructions);
void mon_cpu_rate_set(MonCpuKind cpu, uint64_t instructions_per_second);
int  mon_cpu_time_units(const MonSession* s, MonCpuKind cpu, bool program_only, uint64_t* units);

/* How often a call has given the program of session s (NULL: the console session) terminal input
 * or bytes of a file: changed means progress (nd500x ends a program that faults without end).
 * Output is not counted, nor is a file connected as a segment (412B). */
uint32_t mon_program_input_taken(const MonSession* s);

/* The dispatch: the registers of an ND-100 program at the call now being handled. */
void mon_program_note_nd100_call(uint16_t p, uint16_t a, uint16_t d, uint16_t t, uint16_t x,
                                 uint16_t l, uint16_t b);

/* DFLAG bit 5ECHO of s's own terminal (MON_DFLAG_5ECHO, mon_device_records.h): in the terminal's record,
 * or in s->tin_driver_echo when the terminal has none. */
bool mon_driver_echo(const MonSession* s);
void mon_driver_echo_set(MonSession* s, bool on);
/* 5ECHO off for a session that starts on its terminal; reads no file (the record only when it is read already, else
 * the session's field, which the record takes over when it is read). */
void mon_driver_echo_start_off(MonSession* s);

#endif /* MON_SESSION_H */
