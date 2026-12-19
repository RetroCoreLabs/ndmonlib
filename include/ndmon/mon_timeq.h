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

/* The time queue: MonSystem.timeq */
typedef struct MonTimeQueue {
    MonTimeqEntry entries[MON_RT_PROGRAMS_MAX];   /* one per RT program at most */
    size_t used;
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

#ifdef __cplusplus
}
#endif

#endif
