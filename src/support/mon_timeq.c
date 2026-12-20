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
    /* the HOLDs whose tick has come: their calls, made again, find no ticks left */
    for (size_t i = 0; i < q()->holds_used; i++) {
        MonTimeqHold* h = &q()->holds[i];
        if (h->queued && h->due <= q()->now) h->queued = 0;
    }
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

/* The wait of session s, NULL when it has none */
static MonTimeqHold* hold_of(const MonSession* s) {
    MonTimeQueue* t = q();
    for (size_t i = 0; i < t->holds_used; i++)
        if (t->holds[i].s == s) return &t->holds[i];
    return NULL;
}

void mon_timeq_hold_begin(MonSession* s, MonRtProgram* p, int64_t ticks) {
    if (!s) return;
    MonTimeQueue* t = q();
    MonTimeqHold* h = hold_of(s);
    if (!h) {
        if (t->holds_used >= MON_TIMEQ_HOLDS_MAX) return;   /* one per terminal and per RT program: cannot be full */
        h = &t->holds[t->holds_used++];
    }
    memset(h, 0, sizeof *h);
    h->s = s;
    h->p = p;
    h->due = t->now + (uint64_t)(ticks > 0 ? ticks : 1);
    h->order = ++t->order;
    h->queued = 1;
}

void mon_timeq_hold_end(MonSession* s) {
    MonTimeQueue* t = q();
    MonTimeqHold* h = hold_of(s);
    if (!h) return;
    *h = t->holds[--t->holds_used];   /* the last one fills the place; the order is kept in each entry */
}

void mon_timeq_hold_end_rt(const MonRtProgram *p)
{
    MonTimeQueue *t = q();
    for (size_t i = 0; i < t->holds_used; i++)
    {
        if (p && t->holds[i].p == p)
        {
            t->holds[i] = t->holds[--t->holds_used];
            return;
        }
    }
}

int64_t mon_timeq_hold_left(const MonSession* s) {
    const MonTimeqHold* h = hold_of(s);
    if (!h) return -1;
    if (!h->queued || h->due <= q()->now) return 0;
    return (int64_t)(h->due - q()->now);
}

int mon_timeq_step_host(int64_t now_ns) {
    static const int64_t tick_ns = 20000000LL;   /* one basic time unit, 1/50 s */
    MonTimeQueue* t = q();
    if (t->host_ticks) return 0;
    if (t->own_tick_ns == 0) {
        t->own_tick_ns = now_ns;
        return 0;
    }
    int made = 0;
    while (now_ns - t->own_tick_ns >= tick_ns) {
        (void)mon_timeq_tick();
        t->own_tick_ns += tick_ns;
        made++;
    }
    /* Nobody waits: the next tick is counted from now, so a HOLD of n ticks made next lasts n whole ticks of the
     * host clock (these hosts run one program, so no other wait has a phase to keep) */
    if (mon_timeq_hold_count() == 0u) t->own_tick_ns = now_ns;
    return made;
}

int mon_timeq_host_tick(void) {
    q()->host_ticks = 1;
    return mon_timeq_tick();
}

int mon_timeq_host_ticks(void) {
    return q()->host_ticks;
}

size_t mon_timeq_hold_count(void) {
    size_t n = 0;
    for (size_t i = 0; i < q()->holds_used; i++) n += q()->holds[i].queued ? 1u : 0u;
    return n;
}

/* One line of the list: what is due when, and its name */
typedef struct ListItem
{
    uint64_t due;
    uint64_t order;
    const char *name;
} ListItem;

static int item_before(const ListItem *a, const ListItem *b)
{
    return a->due < b->due || (a->due == b->due && a->order < b->order);
}

size_t mon_timeq_list(const char **names, size_t max)
{
    static ListItem items[MON_RT_PROGRAMS_MAX + MON_TIMEQ_HOLDS_MAX];
    size_t count = 0;
    const MonTimeQueue *t = q();
    for (size_t i = 0; i < t->used; i++)
    {
        const MonTimeqEntry *e = &t->entries[i];
        if (!e->queued)
            continue;
        items[count].due = e->due;
        items[count].order = e->order;
        items[count].name = e->p->name;
        count++;
    }
    for (size_t i = 0; i < t->holds_used; i++)
    {
        const MonTimeqHold *h = &t->holds[i];
        if (!h->queued)
            continue;
        const MonRtDescription *rt = h->p ? NULL : mon_session_rt(h->s);
        items[count].due = h->due;
        items[count].order = h->order;
        items[count].name = h->p ? h->p->name : rt ? rt->name : NULL;
        count++;
    }
    /* insertion sort: due time, then the order they were put in */
    for (size_t i = 1; i < count; i++)
    {
        const ListItem x = items[i];
        size_t j = i;
        while (j > 0 && item_before(&x, &items[j - 1]))
        {
            items[j] = items[j - 1];
            j--;
        }
        items[j] = x;
    }
    for (size_t i = 0; i < count && i < max; i++)
        names[i] = items[i].name;
    return count;
}
