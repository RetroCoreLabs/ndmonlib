/*
 * mon_wait.h - a monitor call's own wait (MonCallWait, mon_types.h): what a handler calls, and what
 * the run libraries (nd500x nd500_run, nd100x nd100_run) and their glues do with it.
 *
 * The state between the two entries of a call is in the glue of the run (MonWaitState), never in
 * the SINTRAN records. The program's thread and the thread the calls are made on touch it in
 * turn: the host hands each call over and waits for its end. These are inline so that the part
 * on the program's thread is no call into ndmonlib.
 */
#ifndef MON_WAIT_H
#define MON_WAIT_H

#include "mon_types.h"
#include <string.h>
#include <time.h>

/* A wait for time to pass (104B): MonCallWait.wait with context the run's stop flag, or NULL. Touches no
 * SINTRAN state. One host wait for the whole time: MON_WAIT_TIMEOUT after timeout_ms,
 * MON_WAIT_ABORTED when the flag is set and the wait is woken (mon_wait_stop, or the flag set and
 * then mon_wait_wake). A flag set with no wake is seen only at the end of the time. */
MonWaitResult mon_wait_time(void* context, uint64_t ticket, int64_t timeout_ms);

/* A wait for time to pass that RT of the waiting RT program ends (104B from an RT program, mon_clock_hold_call_cut):
 * context the served session's hold_cut_wait (MonSession.hold_cut_wait). MON_WAIT_WOKEN when the cut flag is set and
 * the waits are woken (mon_wait_wake), MON_WAIT_TIMEOUT after timeout_ms, MON_WAIT_ABORTED when the stop flag is set
 * and the waits are woken. Touches no SINTRAN state. */
MonWaitResult mon_wait_time_or_cut(void* context, uint64_t ticket, int64_t timeout_ms);
/* The wait of mon_clock_hold_call_typed_or_restart with no typed console: the time, the stop flag or the restart flag
 * (MON_WAIT_WOKEN). context: MonSession.hold_restart_wait. */
MonWaitResult mon_wait_time_or_restart(void* context, uint64_t ticket, int64_t timeout_ms);


/* For the host: ends every mon_wait_time made at this moment early, so that each looks at its stop
 * flag again. Any thread may call it. */
void mon_wait_wake(void);

/* For the host: sets a run's stop flag (stop may be NULL) to value and then wakes the waits
 * (mon_wait_wake). The way to stop a run that may be in a 104B wait. A console wait of the host's
 * own (ConsoleIO.wait_for_input_until) is the host's to end: mon_wait_time_or_typed gives it the
 * whole time left. */
void mon_wait_stop(volatile int* stop, int value);

/* For a console of ndmonlib's own whose bytes come from another thread (the TAD console,
 * mon_tad_driver.c): waits until state(ctx) is not 0 or timeout_ms has passed (timeout_ms < 0: no
 * end), on the same wake as mon_wait_time. state is looked at with the wake's lock held, so a writer
 * that changes what it looks at and then calls mon_wait_wake cannot slip in between. Returns what
 * state gave (not 0), or 0 when the time is up. */
int mon_wait_for(int (*state)(void* ctx), void* ctx, int64_t timeout_ms);

/* A wait for time to pass that a typed byte ends (104B, mon_clock_hold_call_typed): context the
 * served session's hold_wait (MonSession.hold_wait). Reads no byte and touches no other SINTRAN
 * state. MON_WAIT_WOKEN at once when a byte is typed (ConsoleIO.wait_for_input_until),
 * MON_WAIT_TIMEOUT after timeout_ms, MON_WAIT_ABORTED when the stop flag is set and the console's
 * wait returns (it is given the whole time left in one call; the host ends it when it stops the
 * run). */
MonWaitResult mon_wait_time_or_typed(void* context, uint64_t ticket, int64_t timeout_ms);

/* For a handler: the call cannot be answered yet. Nothing is committed; the handler returns
 * MON_SUCCESS and has set no result, error or register. */
static inline void mon_request_wait(MonContext* ctx, const MonCallWait* w)
{
    ctx->call_wait = *w;
    ctx->wait_requested = 1;
}

typedef struct MonWaitState {
    int           makes_waits;  /* a run library makes the waits of this glue (it sets this) */
    int           pending;      /* a call wants its wait made */
    volatile int* stop;         /* the run's stop flag (the run library sets it), or NULL */
    MonCallWait   wait;
    uint32_t      mon_number;   /* the call that waits, and where it is */
    uint32_t      at;
    int           retry;        /* the wait was made: result and left_ms are for the next entry */
    MonWaitResult result;
    int64_t       left_ms;
} MonWaitState;

/* The glue, before the dispatch: tells the call whether it is made again after its wait. Any
 * other call ends the mark. */
static inline void mon_wait_enter(MonWaitState* st, MonContext* ctx)
{
    if (!st) return;
    ctx->waits_made = st->makes_waits;
    ctx->run_stop = st->stop;
    if (st->retry && st->mon_number == ctx->mon_number && st->at == ctx->instruction_address) {
        ctx->wait_retry = 1;
        ctx->wait_result = st->result;
        ctx->wait_left_ms = st->left_ms;
    }
    st->retry = 0;
    st->pending = 0;
}

/* The glue, after the dispatch. 0: no wait of the call's own; 1: noted, the call is to be made
 * again; -1: nobody makes the wait (no glue, or not under a run library): stop by name. */
static inline int mon_wait_note(MonWaitState* st, const MonContext* ctx)
{
    if (!ctx->wait_requested || !ctx->call_wait.wait) return 0;
    if (!st || !st->makes_waits) return -1;
    st->wait = ctx->call_wait;
    st->mon_number = ctx->mon_number;
    st->at = ctx->instruction_address;
    st->pending = 1;
    return 1;
}

/* The run library, on the program's thread and with nothing held: makes the wait noted. */
static inline MonWaitResult mon_wait_make(MonWaitState* st)
{
    struct timespec t0, t1;
    const int64_t limit = st->wait.timeout_ms;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    st->result = st->wait.wait(st->wait.context, st->wait.ticket, limit);
    st->left_ms = -1;
    if (limit >= 0) {
        (void)clock_gettime(CLOCK_MONOTONIC, &t1);
        const int64_t gone = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
        st->left_ms = (st->result == MON_WAIT_TIMEOUT || gone >= limit) ? 0 : limit - gone;
    }
    st->pending = 0;
    st->retry = 1;
    return st->result;
}

#endif /* MON_WAIT_H */
