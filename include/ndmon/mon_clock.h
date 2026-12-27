/*
 * mon_clock - Deterministic clock source for MON time/date calls
 *
 * By default all MON time/date calls report the host clock, 30 years back
 * (mon_date_host_to_sintran below). For reproducible runs (cross-emulator PC-diff, regression traces)
 * the clock can be pinned to a fixed UTC instant. When pinned:
 *   - MON 113B CLOCK / 142B error timestamps return the fixed instant (UTC).
 *   - MON 114B TUSED returns 0 basic time units (no elapsed CPU time).
 *   - 41B ROBJE object-entry file dates return the fixed instant.
 *
 * The pinned instant is shared with the RetroCore (C#) emulator so both produce
 * an identical MON time stream; the agreed value is 1990-01-01 12:00:00 UTC
 * (Unix epoch 631195200). See docs/NC_CRASH_0x08023EA4_ROOTCAUSE.md.
 */
#ifndef MON_CLOCK_H
#define MON_CLOCK_H

#include <time.h>
#include <stdbool.h>
#include <stdint.h>

/* Agreed cross-emulator fixed instant: 1990-01-01 12:00:00 UTC. */
#define MON_CLOCK_PINNED_EPOCH_DEFAULT ((time_t)631195200)

/* Pin the clock to a fixed UTC instant (deterministic mode ON). */
void mon_clock_set_deterministic(time_t fixed_epoch_utc);

/* Return to real host clock (deterministic mode OFF). */
void mon_clock_clear_deterministic(void);

/* True when the clock is pinned. */
bool mon_clock_is_deterministic(void);

/* Current time_t: the pinned instant when deterministic, else time(NULL) plus the offset that
 * mon_clock_set gave (0 until then). */
time_t mon_clock_now(void);

/* The answers of mon_clock_set */
#define MON_CLOCK_SET_DONE          0    /* the clock now reads the given minute, seconds 0 */
#define MON_CLOCK_SET_OUT_OF_RANGE  (-1) /* a value outside UPDAT's limits: SINTRAN III stops the program
                                            with a message (manual 111B); the clock is not changed */
#define MON_CLOCK_SET_NOT_CARVED    (-2) /* passes the carved checks, but what SINTRAN III then does is not
                                            carved (below); the clock is not changed */

/* Sets SINTRAN III's clock and calendar: the clock part of MON 111B SetClock, for the call and for a
 * host (a desktop's "set the clock"). Values are SINTRAN III's own: year 1982-2000, month 1-12.
 * From the carve of the worker UPDAT (SINTRAN III VSX/500 L07 025-S3IRPIT 041147B; MCTAB[111B]
 * 044-S3IDPIT 005731B = 041147B; limits read from the bytes at 041135B-041146B):
 *   minute 0-59, hour 0-24, day 1-31, month 1-12, year 1982-2000, else OUT_OF_RANGE;
 *   hour 24 with a minute other than 0: OUT_OF_RANGE (041162B-041172B);
 *   the clock words 9CLO2-9CLO6 get the values, 9CLO0 and 9CLO1 (units and seconds) 0.
 * Hour 24 with minute 0 is taken: the clock reads 24.00 on the day set for an hour, then 01.00 of the next
 * day (KALDR, XC-P2-2.NPL 027260B; measured on lane 2, nd-lang round19-lane2-2026-12-13.md). No case
 * gives NOT_CARVED today. A day longer than the month: OUT_OF_RANGE; UPDAT takes the day when MNTH1's T < -day
 * (041175B-041202B), MNTH1 from the K05 carve (mon_clock.c mnth1). Legal values set the clock (manual 111B). The host clock runs on from the value set: the
 * difference is kept in MonSystem.clock_offset; a pinned clock is pinned at the new instant. */
int mon_clock_set(int minute, int hour, int day, int month, int year);

/* Takes the offset of mon_clock_set away: the host's clock again (a new system, a test). */
void mon_clock_set_offset_zero(void);

/* Current time_t as mon_clock_now, and in *units the basic time units (1/50 s, 0 to 49) passed
 * within that second, the first of the seven clock words of 113B GetCurrentTime (SINTRAN III
 * gave 46B, below 50, with the seconds in the next word: nd-lang probe MONPA case 07). 0 when
 * the clock is pinned. Both from one reading of the host clock, so they belong together. */
time_t mon_clock_now_units(uint32_t* units);

/* The one date rule of ndmonlib (owner's decision 2026-12-02; the rule as written in new-planc
 * docs/measurements/dates-built-2026-12-02.md, "The rule:"; the lane-2 readings in sintranx
 * src/docs/analysis-sintran-dates.md, the sections named below), for the clock calls, the stored file dates and 41B:
 *   - SINTRAN III's date is the host's local date MON_DATE_YEARS_BACK years back, fixed;
 *   - it runs on past 2000 as SINTRAN III's own clock does (2001, 2013 and 2014 seen on lane 2,
 *     section 1; only UPDAT, 111B, refuses a year outside 1982 to 2000);
 *   - 29 February becomes 28 February, the 28th a second time (a leap year less 30 is none);
 *   - a date that would fall before 1 January MON_DATE_FIRST_YEAR is that day, 00.00.00.
 * The limit: a 32-bit file date holds year - 1950 in 6 bits, so from SINTRAN's 2014 (the host's
 * 2044) it starts again at 1950, as SINTRAN III's does (measured, section 1). The seven clock
 * words of 113B hold the full year. */
#define MON_DATE_YEARS_BACK 30
#define MON_DATE_FIRST_YEAR 1982

/* Host time to SINTRAN III's date and time. With the clock pinned: the UTC fields of t as they
 * are, for the pinned instant is SINTRAN III's date already. tm_wday and tm_yday are the host's.
 * Returns out, or NULL when the host cannot break t down. */
struct tm* mon_date_host_to_sintran(time_t t, struct tm* out);

/* SINTRAN III's date and time (year, month, day, hour, minute, second) to host time: 30 years on
 * (pinned: as UTC). 0 and *t, or -1 for a date the host has no time for. Dates the first function
 * cannot keep apart come back as one of them: 28 February as the 28th, 1 January 1982 as 1 January
 * 2012; 29 February of a year whose host year has none is the 28th. */
int mon_date_sintran_to_host(const struct tm* sintran, time_t* t);

/* MON 114B TUSED value in basic time units (1/50 s). Returns 0 when pinned. */
uint32_t mon_clock_tused_basic_units(void);
uint32_t mon_clock_logged_on_seconds(void);

struct MonSession;

/**
 * @brief The seconds a session (another terminal's too) has been logged on, as mon_clock_logged_on_seconds gives
 *        them for the session served.
 * @param s        the session
 * @param seconds  out: 0 when the clock is pinned, else the whole seconds since its clock started
 * @return 0; -1 when the session's clock has not started (nothing is known), *seconds left as it is
 */
int mon_clock_session_logged_on_seconds(const struct MonSession *s, uint32_t *seconds);

/* Reset the TUSED session baseline to "now" (real-clock mode only). */
void mon_clock_reset_session(void);

/* Basic time units (1/50 s) since the emulated system started (11B GetBasicTime). */
uint32_t mon_clock_system_basic_units(void);

/* Mark the emulated system start (mon_init): 11B counts from here. */
void mon_clock_system_start(void);

/* The milliseconds of count time units of the given SINTRAN unit type: 1 basic time units (1/50 s),
 * 2 seconds, 3 minutes, 4 hours (ND-860228.2 EN, 104B SuspendProgram). -1 for a unit type outside
 * 1..4 or a negative count. */
int64_t mon_clock_hold_ms(int32_t count, int32_t unit);

/* The emulated clock (Ronny's answer to question 24, 2026-12-22: count emulated time). A host whose run library
 * keeps a clock of emulated time (the instructions run at the machine's rate, plus the time its devices take)
 * gives it here; the calls that wait for time (104B, 267B and the rest through mon_clock_hold_call) then step
 * SINTRAN's time queue from it instead of the host's own monotonic clock, when the host gives no 20 ms tick of its
 * own (mon_timeq_step_host). now_ns gives the emulated time in nanoseconds, never going back; it is called on the
 * thread that owns the SINTRAN records. Give it before the first wait (the queue notes the first time it reads);
 * NULL goes back to the host's clock. The waits themselves are still made by the run library for the time asked;
 * a wait that ends before the emulated time has come is made again for what is left. */
void mon_clock_set_emulated(int64_t (*now_ns)(void *ctx), void *ctx);

/* The host thread sleeps; the clock calls then show the time gone by, as SINTRAN III's did (nd-lang
 * probe G104 on lane 2). Only for a host with no run library to make the wait (mon_wait.h). */
void mon_clock_hold(int64_t ms);

struct MonContext;
/* The one wait for time to pass, for every call that suspends a program for a time (104B
 * SuspendProgram, 267B TimeOut): under a run library the wait is asked for (mon_wait_time, made
 * on the program's thread) and the call is made again after it, waiting for what is left when it
 * was woken early; with no run library the host thread sleeps (mon_clock_hold). reason names the
 * call (a text that stays). Returns 1 when a wait was asked for (the handler returns MON_SUCCESS
 * with nothing set), 0 when the time has gone by and the call is to be answered. */
int mon_clock_hold_call(struct MonContext* ctx, int64_t ms, const char* reason);

/* The same wait, which also ends at the first byte typed on the own terminal during it
 * (mon_wait_time_or_typed, ConsoleIO.wait_for_input_until): the call is then made again with
 * MonContext.wait_result MON_WAIT_WOKEN and wait_left_ms the time still to wait, looks at what was
 * typed (an ESCAPE is a user break) and otherwise waits for the rest. A console without
 * wait_for_input_until, a console that is a script, or no run library: mon_clock_hold_call. */
/* As mon_clock_hold_call, for an RT program: the wait also ends when *cut is set and the waits are woken (RT of the
 * program while it holds, nd-lang probe RTWT). 1 when the wait is asked for (the call is made again), 0 when the time
 * is up. With no run library making waits: the plain hold (nothing can cut it then). */
int mon_clock_hold_call_cut(struct MonContext* ctx, int64_t ms, const volatile int* cut, const char* reason);

int mon_clock_hold_call_typed(struct MonContext* ctx, int64_t ms, const char* reason);

/* As mon_clock_hold_call_typed, for a background program: the wait also ends when *restart (its restart flag,
 * MonSystem.background_restart) is set, which mon_xmsg does when a message reaches a port the program armed with
 * XFWAK. Lane 2: probes XWTB with XWTS and XWTM with XWRP (nd-lang docs/measurements/bg-hold-letter-lane2-2026-12-19.md,
 * bg-hold-answer-lane2-2026-12-19.md): the HOLD ended at once. The flag is looked at between slices of at most
 * MON_CLOCK_SLICE_MS (one 20 ms tick, as SINTRAN sees a wake-up on its next tick). 1 waiting (the call is made
 * again), 0 the time is up or the flag is set (the caller looks at the flag). restart NULL: mon_clock_hold_call_typed. */
int mon_clock_hold_call_typed_or_restart(struct MonContext* ctx, int64_t ms, const char* reason,
                                         const volatile uint8_t* restart);

/* The same wait, ended early as soon as early() answers 1. early is looked at on the thread that
 * makes the calls (it may look at SINTRAN state and the console), before the wait and between
 * slices of at most MON_CLOCK_SLICE_MS; under a run library each slice is a wait of the program's
 * thread and the call is made again after it. 0 the time is up, 1 waiting (return MON_SUCCESS, the
 * call is made again), 2 ended early. early NULL: mon_clock_hold_call. */
#define MON_CLOCK_SLICE_MS 20
int mon_clock_hold_call_until(struct MonContext* ctx, int64_t ms, const char* reason, int (*early)(void));

#endif /* MON_CLOCK_H */
