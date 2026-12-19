/*
 * mon_timeq - SINTRAN III's time queue, for waking RT programs (mon_timeq.h).
 */
#include "mon_timeq.h"

#include <stdio.h>
#include <string.h>

#include "mon_session.h"

static MonTimeQueue* q(void) {
    return &mon_system()->timeq;
}

static MonTimeqEntry* entry_of(MonRtProgram* p, int make) {
    MonTimeQueue* t = q();
    for (size_t i = 0; i < t->used; i++)
        if (t->entries[i].p == p) return &t->entries[i];
    if (!make || t->used >= MON_RT_PROGRAMS_MAX) return NULL;
    MonTimeqEntry* e = &t->entries[t->used++];
    memset(e, 0, sizeof *e);
    e->p = p;
    return e;
}

/* TTIMQ: in, due at now + ticks (0 or less: the next tick) */
static void put_in(MonRtProgram* p, int64_t ticks, int clock_time) {
    MonTimeqEntry* e = entry_of(p, 1);
    if (!e) return;   /* one entry per program: MON_RT_PROGRAMS_MAX is the RT table's size, so it cannot be full */
    e->due = q()->now + (uint64_t)(ticks > 0 ? ticks : 1);
    e->queued = 1;
    e->clock_time = clock_time;
    e->order = ++q()->order;
    p->state = MON_RT_IN_TIME_QUEUE;
}

int64_t mon_timeq_unit_ticks(unsigned unit) {
    /* CLCON 041235B: basic units (one tick, 1/50 s), seconds, minutes, hours */
    switch (unit) {
        case 1u: return 1;
        case 2u: return 50;
        case 3u: return 50 * 60;
        case 4u: return 50 * 60 * 60;
        default: return -1;
    }
}

void mon_timeq_set(MonRtProgram* p, int64_t ticks) {
    if (p) put_in(p, ticks, 0);
}

void mon_timeq_set_clock_time(MonRtProgram* p, int64_t ticks) {
    if (p) put_in(p, ticks, 1);
}

void mon_timeq_interval(MonRtProgram* p, int64_t ticks) {
    MonTimeqEntry* e = p ? entry_of(p, 1) : NULL;
    if (e) e->interval = ticks;
}

void mon_timeq_remove(MonRtProgram* p) {
    MonTimeqEntry* e = p ? entry_of(p, 0) : NULL;
    if (!e) return;
    e->queued = 0;
    e->interval = 0;
    p->state = MON_RT_PASSIVE;
}

void mon_timeq_clock_moved(int64_t ticks) {
    /* CLADJ 041037B: only the waits with status bit 11 (a clock time) move; the clock went on by ticks, so the
     * clock time they wait for comes that much sooner */
    for (size_t i = 0; i < q()->used; i++) {
        MonTimeqEntry* e = &q()->entries[i];
        if (!e->queued || !e->clock_time) continue;
        const int64_t due = (int64_t)e->due - ticks;
        e->due = due > (int64_t)q()->now ? (uint64_t)due : q()->now + 1u;
    }
}

/* The queued entry due first; among equal due times the one put in first */
static MonTimeqEntry* first_due(void) {
    MonTimeqEntry* best = NULL;
    for (size_t i = 0; i < q()->used; i++) {
        MonTimeqEntry* e = &q()->entries[i];
        if (!e->queued) continue;
        if (!best || e->due < best->due || (e->due == best->due && e->order < best->order)) best = e;
    }
    return best;
}

int mon_timeq_tick(void) {
    int started = 0;
    q()->now++;
    /* ICLK 033073B: every program due now, in queue order, through RTENT */
    for (;;) {
        MonTimeqEntry* e = first_due();
        if (!e || e->due > q()->now) break;
        MonRtProgram* p = e->p;
        const uint64_t due = e->due;
        e->queued = 0;
        p->state = MON_RT_PASSIVE;
        char why[120] = "";
        if (mon_rt_start_from_queue(p, why, sizeof why) != 0) {
            /* What SINTRAN does when a due program cannot be started here (it runs already, or the host runs
             * no RT programs) is not measured: it is left out of the queue and the reason kept (BUGS.md) */
            snprintf(q()->failure, sizeof q()->failure, "the time queue could not start %s: %s", p->name, why);
            e->interval = 0;
            continue;
        }
        started++;
        if (e->interval > 0) {
            /* INTV: back in, the interval after the due time it was started for */
            e->due = due + (uint64_t)e->interval;
            e->queued = 1;
            e->order = ++q()->order;
            p->state = MON_RT_IN_TIME_QUEUE;
        }
    }
    return started;
}

uint64_t mon_timeq_now(void) {
    return q()->now;
}

int mon_timeq_queued(const MonRtProgram* p) {
    for (size_t i = 0; i < q()->used; i++)
        if (q()->entries[i].p == p) return q()->entries[i].queued;
    return 0;
}

size_t mon_timeq_count(void) {
    size_t n = 0;
    for (size_t i = 0; i < q()->used; i++) n += q()->entries[i].queued ? 1u : 0u;
    return n;
}

MonRtProgram* mon_timeq_at(size_t i) {
    /* queue order: due time, then the order put in */
    uint64_t last_due = 0, last_order = 0;
    int have = 0;
    for (size_t k = 0; k <= i; k++) {
        MonTimeqEntry* best = NULL;
        for (size_t j = 0; j < q()->used; j++) {
            MonTimeqEntry* e = &q()->entries[j];
            if (!e->queued) continue;
            if (have && (e->due < last_due || (e->due == last_due && e->order <= last_order))) continue;
            if (!best || e->due < best->due || (e->due == best->due && e->order < best->order)) best = e;
        }
        if (!best) return NULL;
        last_due = best->due;
        last_order = best->order;
        have = 1;
        if (k == i) return best->p;
    }
    return NULL;
}

const char* mon_timeq_failure(void) {
    return q()->failure;
}

void mon_timeq_reset(void) {
    MonTimeQueue* t = q();
    for (size_t i = 0; i < t->used; i++)
        if (t->entries[i].queued && t->entries[i].p) t->entries[i].p->state = MON_RT_PASSIVE;
    memset(t, 0, sizeof *t);
}
