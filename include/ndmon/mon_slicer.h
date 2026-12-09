/*
 * mon_slicer.h - RTSLI, SINTRAN III's ND-100 time slicer, for the terminals' background programs.
 *
 * Carved from the L07 segments (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/RTSLI/
 * README.md) and checked against lane 2 (nd-lang docs/measurements/rtsli-time-slicer-2026-12-09.md):
 *   - the tables TSLTU .. TSLNE, 044-S3IDPIT 006635B-007153B (mon_slicer.c);
 *   - one run of RTSLI, 025-S3IRPIT 042107B-042332B (mon_slicer_run);
 *   - RTSLI is started every 25 basic time units of 20 ms (S3CP 106260B: MON 103B on PARSL 146101B),
 *     also on an idle machine (the time queue is stepped from the clock, ICLK 033100B);
 *   - the CPU-time count CPUTI: +1 on each 20 ms tick that interrupts level 1 or 4, for the program
 *     in CURPR (ENT13 071153B); cleared at each start of the program (RTENT 011703B-011726B);
 *   - the break bit: TSTBA 005177B sets status bit 4 only when datafield word 4 (ISTAT) is not 0,
 *     i.e. a program waits for input on the terminal, and only when the program is time-sliced;
 *     the input driver calls it (BFULL 055276B) after a byte that breaks while the driver has echo
 *     control (055204B DFLAG bit 0 test, 055253B BRECHOFL bit 1), see mon_terminal_input.c;
 *   - the escape bit: S5ESC 005223B sets status bit 3, only when the program is time-sliced;
 *   - log-in puts the program in the slicer's list with status bits 2 and 3 set (OVFILL, [S] in the
 *     NPL source only), and starts it (RTENT: priority := word 2 = 100B, CPUTI := 0).
 *
 * Who calls what: everything on the one thread that runs the SINTRAN core (sintranx's kernel thread).
 * The host says what each logged-in terminal's program does now through mon_slicer_set_host (a host
 * that gives none: the session being served runs, every other logged-in one waits for input).
 */
#ifndef MON_SLICER_H
#define MON_SLICER_H

#include <stdbool.h>
#include <stdint.h>

/* Status-word (RT description word 1) bits the slicer uses (symbols 5TSLI=2 5ESCF=3 5BRKF=4 5SPRF=5) */
#define MON_SLICER_SLICED 0004u /* bit 2: time-sliced */
#define MON_SLICER_ESCF   0010u /* bit 3: escape priority wanted */
#define MON_SLICER_BRKF   0020u /* bit 4: break priority wanted */
#define MON_SLICER_SPRF   0040u /* bit 5: owns a waited-for system resource (never set here) */

/* What LIST-RT-PROGRAMS prints in STATUS for the program (state texts of S3CP 031522B). */
typedef enum {
    MON_SLICER_PASSIVE = 0, /* not started, or logged out */
    MON_SLICER_READY,       /* in the execution queue: runs or may run */
    MON_SLICER_IO_WAIT      /* waits for input */
} MonSlicerState;

/* The slicer's part of one background program's RT description and its slicer record
 * (GTSLT + 5 x number: TSLST, TSLCO, CPUTI double, TSLNT). */
typedef struct MonSlicerRecord {
    bool     in_list;  /* put in the slicer's list (DTSLP) at its first log-in; never taken out */
    uint16_t status;   /* the slicer bits of word 1 (MON_SLICER_*) */
    uint16_t inpri;    /* word 2: own priority, 100B as generated */
    uint16_t prity;    /* word 3: the priority LIST-RT-PROGRAMS prints */
    uint16_t tslst;    /* record word 0: class in bits 8-11, element in bits 0-5 */
    int16_t  tslco;    /* record word 1: slice counter, negative */
    uint32_t cputi;    /* record words 2-3: CPU time in 20 ms ticks */
    uint16_t tslnt;    /* record word 4: low word of CPUTI when the slice started */
    MonSlicerState state;
    uint16_t p;        /* the P register LIST-RT-PROGRAMS prints */
    uint16_t act1s;    /* actual segments (words 14B, 15B) */
    uint16_t act2s;
} MonSlicerRecord;

struct MonSession;
struct MonRtDescription;

/* What a logged-in terminal's program does now, as the host knows it. */
typedef struct MonSlicerNow {
    MonSlicerState state; /* READY or IO_WAIT */
    bool     on_cpu;      /* an ND-100 program of the terminal executes now (counts a CPU tick) */
    bool     p_known;     /* p, act1s, act2s are the program's own */
    uint16_t p;
    uint16_t act1s;
    uint16_t act2s;
} MonSlicerNow;

typedef void (*MonSlicerHostFn)(void* ctx, struct MonSession* s, MonSlicerNow* out);

/* The host's answer for each session; NULL: no host (see the top). */
void mon_slicer_set_host(MonSlicerHostFn fn, void* ctx);

/* One 20 ms basic time unit: CPUTI of every program on the CPU + 1; RTSLI on every 25th. */
void mon_slicer_tick(void);
/* One run of RTSLI over the list, now. */
void mon_slicer_run(void);
/* Ticks made since the system started (for tests). */
uint32_t mon_slicer_ticks(void);

/* Log-in on a terminal: into the list, class 0, status bits 2 and 3, then RTENT's start. */
void mon_slicer_log_in(struct MonRtDescription* rt);
/* Log-out: PASSIVE; the priority and the record stay (lane 2: BAK01 stayed 55B after LOGOUT). */
void mon_slicer_log_out(struct MonRtDescription* rt);
/* RTENT's part: priority := low byte of word 2, CPUTI := 0. */
void mon_slicer_start(struct MonRtDescription* rt);
/* TSTBA: status bit 4 when the program is time-sliced (the caller has checked a reader waits). */
void mon_slicer_break(struct MonRtDescription* rt);
/* S5ESC: status bit 3 when the program is time-sliced. */
void mon_slicer_escape(struct MonRtDescription* rt);
/* The command processor of the session's terminal waited for a line and got it with its break
 * character (the RETURN at the @ prompt): TSTBA for the session's background program. */
void mon_slicer_line_typed(struct MonSession* s);

/* The record's values for LIST-RT-PROGRAMS, the host asked first for a logged-in session. */
void mon_slicer_refresh(struct MonRtDescription* rt);

/* Back to the start: every record as generated, the tick count 0 (tests). */
void mon_slicer_reset(void);

#endif /* MON_SLICER_H */
