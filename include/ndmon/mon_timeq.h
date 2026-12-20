/*
 * mon_timeq - SINTRAN III's time queue, for waking RT programs (owner decision 2026-12-19).
 *
 * SINTRAN keeps one time queue in due-time order (TTIMQ 011100B puts a program in, FTIMQ 011144B takes it
 * out). On each tick of the clock (level 13, 20 ms) the monitor level (ICLK 033073B) steps MTIME up to ATIME
 * one tick at a time and starts every program whose due time has come, in queue order, through RTENT.
 * Carve and pseudo-code: nd-lang docs/time-manager-host-time-2026-12-19.md section 1, NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/time-manager/.
 *
 * Here the queue is stepped by the host's 20 ms tick (sintranx's kernel thread calls mon_slicer_tick, which
 * calls mon_timeq_tick first). It only wakes: a started program runs on its own CPU and host thread, so
 * priority decides nothing about who runs. Where that and the rest can differ from SINTRAN: the same page,
 * section 4c.
 *
 * Due times are in ticks of mon_timeq_now(), which counts the ticks made (MTIME). A wait of n ticks set at tick
 * t starts the program on tick t + n. Equal due times keep the order they were put in (first in, first out):
 * SINTRAN's tie order is NOT VALIDATED.
 *
 * Every function runs on the thread that owns the SINTRAN records.
 */
#ifndef MON_TIMEQ_H
#define MON_TIMEQ_H

#include <stddef.h>
#include <stdint.h>

#include "mon_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One program in the queue, or one with an interval (INTV) */
typedef struct MonTimeqEntry {
    MonRtProgram* p;
    uint64_t due;        /* DTIME, in ticks of MonTimeQueue.now */
    int64_t interval;    /* RT description words 6-7; 0: not periodic */
    int queued;          /* in the time queue */
    int clock_time;      /* status bit 11: waits for a clock time (ABSET) */
    uint64_t order;      /* when it was put in: equal due times keep this order */
} MonTimeqEntry;

struct MonSession;

/* One program that waits in the queue until a tick (104B HOLD, 267B TimeOut, the HOLD command; owner decision
 * 2026-12-20): a terminal's background program or an RT program, by the session it runs in */
typedef struct MonTimeqHold {
    struct MonSession* s;
    MonRtProgram* p;     /* the RT program, NULL for a background program */
    uint64_t due;        /* in ticks of MonTimeQueue.now */
    uint64_t order;
    int queued;          /* waits now; 0 once the tick it waits for has come */
} MonTimeqHold;

/* Waits in the queue at once: one per terminal (256u is MON_TERMINALS_MAX of mon_session.h, which includes this
 * file) and one per RT program at most */
#define MON_TIMEQ_HOLDS_MAX (256u + MON_RT_PROGRAMS_MAX)

/* The time queue: MonSystem.timeq */
typedef struct MonTimeQueue {
    MonTimeqEntry entries[MON_RT_PROGRAMS_MAX];   /* one per RT program at most */
    size_t used;
    MonTimeqHold holds[MON_TIMEQ_HOLDS_MAX];
    size_t holds_used;
    int host_ticks;      /* the host steps the queue (mon_slicer_tick was called) */
    int64_t own_tick_ns; /* with no host tick: the host clock (monotonic ns) of the last tick made here, 0 none */
    uint64_t now;        /* MTIME: ticks made */
    uint64_t order;
    char failure[200];   /* the name (16) and a reason of up to 119 */   /* mon_timeq_failure */
} MonTimeQueue;

/* Starts p as RT does (mon_command_line.c rt_start): 0 started, -1 with why when not. */
int mon_rt_start_from_queue(MonRtProgram* p, char* why, size_t why_max);

/* Ticks in one unit of a time call: unit 1 basic units (1/50 s), 2 seconds, 3 minutes, 4 hours (CLCON 041235B).
 * -1 for any other unit. */
int64_t mon_timeq_unit_ticks(unsigned unit);

/* SET (101B, SET 040470B): the program's due time := now + ticks (0 or less: the next tick), a relative wait
 * (status bit 11 := 0); a program already in the queue is put in again with the new time. */
void mon_timeq_set(MonRtProgram* p, int64_t ticks);

/* ABSET (102B, ABSET 040527B): due := now + ticks to the clock time, a clock-time wait (status bit 11 := 1),
 * which CLADJ and a host calendar jump move. */
void mon_timeq_set_clock_time(MonRtProgram* p, int64_t ticks);

/* INTV (103B, INTV 040444B): the program's interval (RT description words 6-7) := ticks and it is periodic
 * (status bit 12 := 1). It is not put in the queue: the next SET or ABSET does that. After each start it
 * goes back in with due := its last due time + the interval. */
void mon_timeq_interval(MonRtProgram* p, int64_t ticks);

/* FTIMQ: takes p out of the queue and clears its interval (ABORT). */
void mon_timeq_remove(MonRtProgram* p);

/* CLADJ (112B) or a host calendar jump: every clock-time wait moves by -ticks (the clock moved on by ticks, so
 * the clock time comes that much sooner); relative waits stay. */
void mon_timeq_clock_moved(int64_t ticks);

/* One tick: now + 1, then every program due starts, in queue order. A program that cannot be started is left
 * out of the queue and its reason kept (mon_timeq_failure): what SINTRAN does then is not measured. Returns the
 * number of programs started. */
int mon_timeq_tick(void);

/* Ticks made since the system started (MTIME) */
uint64_t mon_timeq_now(void);

/* 1 when p is in the queue */
int mon_timeq_queued(const MonRtProgram* p);

/* Programs in the queue */
size_t mon_timeq_count(void);

/* The i-th program in queue order, NULL past the end */
MonRtProgram* mon_timeq_at(size_t i);

/* The reason the last due program could not be started, "" when none failed */
const char* mon_timeq_failure(void);

/* Empties the queue and the intervals and sets now to 0 (tests, a new system) */
void mon_timeq_reset(void);

/**
 * @brief Puts the program of session s in the queue until ticks from now (a HOLD).
 *
 * A wait the session had already is replaced. 0 ticks or less: the next tick, as SET. Made on the thread that
 * owns the SINTRAN records.
 * @param s     the session the program runs in; NULL does nothing
 * @param p     its RT program, NULL for a terminal's background program
 * @param ticks the wait in basic time units (20 ms)
 */
void mon_timeq_hold_begin(struct MonSession* s, MonRtProgram* p, int64_t ticks);

/**
 * @brief Takes the wait of session s out of the queue (the wait ended early, or was answered).
 * @param s the session; one with no wait is left as it is
 */
void mon_timeq_hold_end(struct MonSession* s);

/**
 * @brief The ticks the wait of session s still has.
 * @param s the session
 * @return the ticks left, 0 when its tick has come, -1 when the session has no wait in the queue
 */
int64_t mon_timeq_hold_left(const struct MonSession* s);

/**
 * @brief Takes the wait of RT program p out of the queue: its run ended while it waited (mon_rt_run_ended).
 * @param p the RT program; one with no wait is left as it is
 */
void mon_timeq_hold_end_rt(const MonRtProgram *p);

/**
 * @brief Steps the queue to the host clock when the host gives no tick (nd100x and nd500x run no 20 ms tick).
 *
 * The first call only notes the clock; each later one makes one tick for each whole 20 ms since the last tick
 * made here. Does nothing once the host has stepped the queue (mon_timeq_host_tick). Made on the thread that owns
 * the SINTRAN records, by the waiting call itself (nd-lang docs/time-manager-host-time-2026-12-19.md section 4f).
 * @param now_ns the host's monotonic clock in nanoseconds
 * @return the ticks made
 */
int mon_timeq_step_host(int64_t now_ns);

/**
 * @brief The host's own 20 ms tick (mon_slicer_tick): marks the host as the one that steps the queue, and ticks.
 * @return the number of programs started, as mon_timeq_tick
 */
int mon_timeq_host_tick(void);

/**
 * @brief Whether the host steps the queue.
 * @return 1 after mon_timeq_host_tick, 0 before it or after mon_timeq_reset
 */
int mon_timeq_host_ticks(void);

/**
 * @brief The number of programs that wait in the queue until a tick (the holds).
 * @return the count
 */
size_t mon_timeq_hold_count(void);

/**
 * @brief The names of everything that waits in the queue, in the order it is due (LIST-TIME-QUEUE).
 *
 * RT programs started by SET, ABSET or INTV, and programs in a HOLD: an RT program by its name, a terminal's
 * background program by its background description's name (BAKnn, nd-lang run TQ6). Equal due times keep the order
 * they were put in. A background program whose session has no background description gets NULL.
 * @param names gets up to max names; they stay valid until the queue changes
 * @param max   the size of names
 * @return the number waiting, which can be more than max
 */
size_t mon_timeq_list(const char **names, size_t max);

#ifdef __cplusplus
}
#endif

#endif
