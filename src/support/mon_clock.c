#define _DEFAULT_SOURCE /* timegm */
/*
 * mon_clock - Deterministic clock source for MON time/date calls.
 * See mon_clock.h for the contract.
 */
#include "mon_clock.h"
#include "mon_wait.h"
#include "mon_session.h"
#include "mon_timeq.h"
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif


/* TUSED session baseline (real-clock mode only). */

static void ensure_session(void) {
    if (!mon_session()->clock_started) {
        clock_gettime(CLOCK_MONOTONIC, &mon_session()->clock_start);
        mon_session()->clock_started = 1;
    }
}

void mon_clock_set_deterministic(time_t fixed_epoch_utc) {
    mon_system()->clock_pinned = 1;
    mon_system()->clock_pinned_epoch = fixed_epoch_utc;
}

void mon_clock_clear_deterministic(void) {
    mon_system()->clock_pinned = 0;
}

bool mon_clock_is_deterministic(void) {
    return mon_system()->clock_pinned != 0;
}

time_t mon_clock_now(void) {
    return mon_system()->clock_pinned ? mon_system()->clock_pinned_epoch
                                      : (time_t)((int64_t)time(NULL) + mon_system()->clock_offset);
}

/* UPDAT's limits, 025-S3IRPIT 041135B-041141B (lower) and 041142B-041146B (upper), in the order of the
 * parameters: minute, hour, day, month, year */
static const int s_updat_low[5]  = {0, 0, 1, 1, 1982};
static const int s_updat_high[5] = {59, 24, 31, 12, 2000};

/* MNTH1, the days of a month, negative: A the month, D the year; the answer in T. SINTRAN III K05
 * resident 014063B-014106B (NDInsight tools/sintran-segment-carver/versions/K-VSX-500/resident/
 * SINTRAN-DATA_commoncode.bin, K05 SYMBOL-1-LIST MNTH1=014063), word for word the code of NDInsight
 * SINTRAN/NPL-SOURCE/NPL/XC-P2-2.NPL 027223B-027246B. L07's own MNTH1 (027310B) reads 0 in the L07 and
 * M06 carves (filled at run time), so these are K05's bytes; L07's UPDAT uses T the same way (below).
 * The 16-bit register steps, in order: */
static int16_t mnth1(int16_t a, int16_t d) {
    int16_t t;
    a = (int16_t)(a - 014);                     /* 014063B AAA -14 */
    if (a <= 0) a = (int16_t)(a + 014);          /* 014064B SKP IF 0 GRE SA, JMP 2; AAA 14 */
    a = (int16_t)(a - 2);                        /* 014067B AAA -2 */
    if (a == 0) {                                /* 014070B JAF 7: February */
        t = -035;                                /* 014071B SAT -35 */
        if ((3 & d) == 0) t = (int16_t)(t - 1);  /* 014072B SAA 3, RAND SD DA, JAF 2, AAT -1 */
        return t;                                /* 014076B EXIT */
    }
    a = (int16_t)(a - 6);                        /* 014077B AAA -6 */
    if (a < 0) a = (int16_t)(a ^ 1);             /* 014100B JAP 2; BSET BCM 0 DA */
    t = -037;                                    /* 014102B SAT -37 */
    if ((a & 1) == 0) t = (int16_t)(t - 1);      /* 014103B BSKP ZRO 0 DA, JMP 2, AAT -1 */
    return t;                                    /* 014106B EXIT */
}

int mon_clock_set(int minute, int hour, int day, int month, int year) {
    const int v[5] = {minute, hour, day, month, year};
    for (int i = 0; i < 5; i++) {
        if (v[i] < s_updat_low[i] || v[i] > s_updat_high[i]) return MON_CLOCK_SET_OUT_OF_RANGE;
    }
    if (hour == 24 && minute != 0) return MON_CLOCK_SET_OUT_OF_RANGE;   /* 041162B-041172B */
    /* L07 UPDAT 041175B-041202B: LDD ,B 23 (A the month, D the year), JPL I to MNTH1 (cell 041223B
     * = 027310B), LDA ,B 22 (the day), RADD AD1 CM1 (A = -day), SKP IF DT LST SA: the day is taken
     * when T < -day, else JMP to the illegal-value exit 041214B. */
    if (!(mnth1((int16_t)month, (int16_t)year) < (int16_t)-day)) return MON_CLOCK_SET_OUT_OF_RANGE;
    struct tm s;
    time_t t;
    memset(&s, 0, sizeof s);
    s.tm_year = year - 1900;
    s.tm_mon = month - 1;
    s.tm_mday = day;
    s.tm_hour = hour;
    s.tm_min = minute;
    s.tm_sec = 0;   /* 9CLO1 := 0 (041211B); the units 9CLO0 too (041210B) */
    if (mon_date_sintran_to_host(&s, &t) != 0) return MON_CLOCK_SET_OUT_OF_RANGE;
    if (mon_system()->clock_pinned) {
        mon_system()->clock_pinned_epoch = t;
    } else {
        mon_system()->clock_offset = (int64_t)t - (int64_t)time(NULL);
    }
    /* Hour 24 (minute 0): the clock words hold 24 and the day set. The host time t is 00.00 of the next
     * day (mktime/timegm carry the hour); for the hour after it the readers show 24.mm of the day set
     * (mon_date_host_to_sintran), because SINTRAN III's KALDR (NDInsight SINTRAN/NPL-SOURCE/NPL/
     * XC-P2-2.NPL 027260B-027320B) tests a word against its limit only when the word below it carries:
     * the hour is tested when the minute goes from 59 to 60, and then 24 is taken off it (25 -> 1) and a
     * day added. Measured on lane 2: 24.00.01 12 DECEMBER, 24.01.05, then 01.06.11 13 DECEMBER (nd-lang
     * docs/measurements/round19-lane2-2026-12-13.md, command file U24A). */
    mon_system()->clock_hour24_end = (hour == 24) ? t + 3600 : 0;
    return MON_CLOCK_SET_DONE;
}

void mon_clock_set_offset_zero(void) {
    mon_system()->clock_offset = 0;
    mon_system()->clock_hour24_end = 0;
}

time_t mon_clock_now_units(uint32_t* units) {
    if (mon_system()->clock_pinned) {
        if (units) *units = 0u;
        return mon_system()->clock_pinned_epoch;
    }
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    if (units) *units = (uint32_t)(now.tv_nsec / 20000000L);   /* 20 ms a unit: 0..49 */
    return (time_t)((int64_t)now.tv_sec + mon_system()->clock_offset);
}

/* The host's calendar fields for t, as they are: UTC when the clock is pinned, else local. */
static struct tm* breakdown_host(time_t t, struct tm* out) {
    if (!out) return NULL;
    if (mon_system()->clock_pinned) {
        /* UTC, so the fields match the agreed UTC instant regardless of the
         * host timezone. */
#ifdef _WIN32
        return (gmtime_s(out, &t) == 0) ? out : NULL;
#else
        return gmtime_r(&t, out);
#endif
    }
#ifdef _WIN32
    return (localtime_s(out, &t) == 0) ? out : NULL;
#else
    return localtime_r(&t, out);
#endif
}

static int is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

/* Hour 24 (mon_clock_set): from 00.00 of the next day, for one hour, the clock words read 24.mm of the day
 * set. The day goes back one in SINTRAN's own calendar; a month's days from MNTH1 (T = -(days + 1)). */
static struct tm* hour24(time_t t, struct tm* out) {
    const time_t end = mon_system()->clock_hour24_end;
    if (end == 0 || t < end - 3600 || t >= end) return out;
    out->tm_hour += 24;
    if (out->tm_mday > 1) {
        out->tm_mday--;
        return out;
    }
    if (out->tm_mon > 0) {
        out->tm_mon--;
    } else {
        out->tm_mon = 11;
        out->tm_year--;
    }
    out->tm_mday = -mnth1((int16_t)(out->tm_mon + 1), (int16_t)(out->tm_year + 1900)) - 1;
    return out;
}

struct tm* mon_date_host_to_sintran(time_t t, struct tm* out) {
    if (!breakdown_host(t, out)) {
        return NULL;
    }
    if (mon_system()->clock_pinned) {
        return hour24(t, out);
    }
    out->tm_year -= MON_DATE_YEARS_BACK;
    if (out->tm_sec > 59) {
        out->tm_sec = 59;   /* a leap second of the host */
    }
    if (out->tm_year + 1900 < MON_DATE_FIRST_YEAR) {
        out->tm_year = MON_DATE_FIRST_YEAR - 1900;
        out->tm_mon = 0;
        out->tm_mday = 1;
        out->tm_hour = out->tm_min = out->tm_sec = 0;
    } else if (out->tm_mon == 1 && out->tm_mday == 29 && !is_leap_year(out->tm_year + 1900)) {
        out->tm_mday = 28;
    }
    return hour24(t, out);
}

int mon_date_sintran_to_host(const struct tm* sintran, time_t* t) {
    struct tm h;
    time_t r;
    if (!sintran || !t) {
        return -1;
    }
    memset(&h, 0, sizeof h);
    h.tm_year = sintran->tm_year;
    h.tm_mon = sintran->tm_mon;
    h.tm_mday = sintran->tm_mday;
    h.tm_hour = sintran->tm_hour;
    h.tm_min = sintran->tm_min;
    h.tm_sec = sintran->tm_sec;
    if (h.tm_mon < 0 || h.tm_mon > 11 || h.tm_mday < 1 || h.tm_mday > 31) {
        return -1;
    }
    if (mon_system()->clock_pinned) {
#ifdef _WIN32
        r = _mkgmtime(&h);
#else
        r = timegm(&h);
#endif
    } else {
        h.tm_year += MON_DATE_YEARS_BACK;
        if (h.tm_mon == 1 && h.tm_mday == 29 && !is_leap_year(h.tm_year + 1900)) {
            h.tm_mday = 28;
        }
        h.tm_isdst = -1;   /* the host's own rule for that day */
        r = mktime(&h);
    }
    if (r == (time_t)-1) {
        return -1;
    }
    *t = r;
    return 0;
}

uint32_t mon_clock_tused_basic_units(void) {
    if (mon_system()->clock_pinned) {
        return 0u;  /* No elapsed CPU time in reproducible runs. */
    }
    ensure_session();
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t elapsed_ns = (int64_t)(now.tv_sec - mon_session()->clock_start.tv_sec) * 1000000000LL
                       + (int64_t)(now.tv_nsec - mon_session()->clock_start.tv_nsec);
    int64_t basic_units = elapsed_ns / 20000000LL;  /* 20 ms per unit */
    if (basic_units < 0) basic_units = 0;
    if (basic_units > 0xFFFFFFFFLL) basic_units = 0xFFFFFFFFLL;
    return (uint32_t)basic_units;
}

/* Basic time units (1/50 s) since the emulated system started: mon_init, the start of the
 * monitor, stands for the SINTRAN III start ("The internal time is set to 0 each time
 * SINTRAN III is started", ND-860228.2 EN, 11B). It was the first 11B call, so the first
 * answer in every run was 0, where SINTRAN III gives the time since its start: the ND Linker
 * B01 wrote link lock 0 into each new :DOM under nd500x and 07A4H under SINTRAN III (nd-lang
 * docs/measurements/nc-hello-2026-11-30.md). 11B GetBasicTime. Measured
 * under SINTRAN III VSX/500 L (nd-lang probe MC29): 2916 about a minute after the boot,
 * then 3017 after a TimeOut (267B) of 2 seconds: 50 units a second. 0 in deterministic
 * runs, like the time used above. */

uint32_t mon_clock_system_basic_units(void) {
    if (mon_system()->clock_pinned) {
        return 0u;
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!mon_system()->system_started) {   /* a host that never called mon_init: its first use */
        mon_system()->system_start = now;
        mon_system()->system_started = 1;
    }
    int64_t elapsed_ns = (int64_t)(now.tv_sec - mon_system()->system_start.tv_sec) * 1000000000LL
                       + (int64_t)(now.tv_nsec - mon_system()->system_start.tv_nsec);
    int64_t basic_units = elapsed_ns / 20000000LL;  /* 20 ms per unit */
    if (basic_units < 0) basic_units = 0;
    if (basic_units > 0xFFFFFFFFLL) basic_units = 0xFFFFFFFFLL;
    return (uint32_t)basic_units;
}

void mon_clock_system_start(void) {
    clock_gettime(CLOCK_MONOTONIC, &mon_system()->system_start);
    mon_system()->system_started = 1;
}

int64_t mon_clock_hold_ms(int32_t count, int32_t unit) {
    static const int64_t unit_ms[5] = {0, 20, 1000, 60000, 3600000};
    if (unit < 1 || unit > 4 || count < 0) return -1;
    return (int64_t)count * unit_ms[unit];
}

/* The host thread sleeps. */
static void host_sleep(int64_t ms) {
#ifdef _WIN32
    while (ms > 0) {
        DWORD part = ms > 0x7FFFFFFFLL ? 0x7FFFFFFFu : (DWORD)ms;
        Sleep(part);
        ms -= part;
    }
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000);
    req.tv_nsec = (long)((ms % 1000) * 1000000L);
    while (nanosleep(&req, &req) != 0 && errno == EINTR) {
        /* interrupted by a signal: sleep the rest */
    }
#endif
}

void mon_clock_hold(int64_t ms) {
    host_sleep(ms);
}

/* The monotonic clock in nanoseconds. A deadline kept in whole milliseconds came back short: the start
 * read as x ms at x.999 ms ended the wait at x + ms, up to 1 ms early (CI run 49022861432, test
 * mon_handlers "never shorter than 20 ms"). */
/* The host's emulated clock (mon_clock_set_emulated), or NULL: the monotonic clock. */
static int64_t (*g_emulated_now)(void *);
static void *g_emulated_ctx;

void mon_clock_set_emulated(int64_t (*now_ns)(void *ctx), void *ctx)
{
    g_emulated_now = now_ns;
    g_emulated_ctx = ctx;
}

static int64_t monotonic_ns(void) {
    if (g_emulated_now)
        return g_emulated_now(g_emulated_ctx);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000LL + now.tv_nsec;
}

/* The time a wait still has, from SINTRAN's time queue (mon_timeq.h; owner decision 2026-12-20, nd-lang
 * docs/time-manager-host-time-2026-12-19.md section 4f). Each entry first steps the queue from the host clock
 * when the host gives no tick (nd100x, nd500x); the first entry of the call (first) then puts the program in for
 * ms, in whole ticks rounded up. The wait is over when the tick it waits for has come: it is taken out and 0
 * comes back. A wait of 0 ms or less is over at once and not put in. A call made again whose wait is no longer
 * in the queue is over too. No session (a host that serves none): the call's own time, as before the queue. */
static int64_t queue_left_ms(const MonContext* ctx, int64_t ms, int first) {
    MonSession* s = mon_session();
    if (!s) return first ? ms : ctx->wait_result == MON_WAIT_TIMEOUT ? 0 : ctx->wait_left_ms;
    (void)mon_timeq_step_host(monotonic_ns());
    if (first) {
        if (ms <= 0) return 0;
        mon_timeq_hold_begin(s, s->rt_program, (ms + MON_CLOCK_SLICE_MS - 1) / MON_CLOCK_SLICE_MS);
    }
    const int64_t ticks = mon_timeq_hold_left(s);
    if (ticks <= 0) {
        mon_timeq_hold_end(s);
        return 0;
    }
    return ticks * MON_CLOCK_SLICE_MS;
}

int mon_clock_hold_call_until(MonContext* ctx, int64_t ms, const char* reason, int (*early)(void)) {
    if (!early) return mon_clock_hold_call(ctx, ms, reason);
    if (!ctx->waits_made) {   /* no run library: the slices are slept here */
        int64_t left = queue_left_ms(ctx, ms, 1);
        for (;;) {
            if (early()) {
                mon_timeq_hold_end(mon_session());
                return 2;
            }
            if (left <= 0) return 0;
            mon_clock_hold(left < MON_CLOCK_SLICE_MS ? left : MON_CLOCK_SLICE_MS);
            left = queue_left_ms(ctx, ms, 0);
        }
    }
    const int64_t left = queue_left_ms(ctx, ms, !ctx->wait_retry);
    if (early()) {
        mon_timeq_hold_end(mon_session());
        return 2;
    }
    if (left <= 0) return 0;
    const MonCallWait w = {mon_wait_time, (void*)ctx->run_stop, 0, reason,
                           left < MON_CLOCK_SLICE_MS ? left : MON_CLOCK_SLICE_MS};
    mon_request_wait(ctx, &w);
    return 1;
}

int mon_clock_hold_call(MonContext* ctx, int64_t ms, const char* reason) {
    if (!ctx->waits_made) {   /* no run library: the host thread sleeps until the wait's tick has come */
        int64_t left = queue_left_ms(ctx, ms, 1);
        while (left > 0) {
            mon_clock_hold(left);
            left = queue_left_ms(ctx, ms, 0);
        }
        return 0;
    }
    /* The wait is made on the program's thread: this one serves every program. Made again after
     * it; woken before the time is up, it waits for what is left. */
    const int64_t left = queue_left_ms(ctx, ms, !ctx->wait_retry);
    if (left <= 0) return 0;
    const MonCallWait w = {mon_wait_time, (void*)ctx->run_stop, 0, reason, left};
    mon_request_wait(ctx, &w);
    return 1;
}

int mon_clock_hold_call_cut(MonContext* ctx, int64_t ms, const volatile int* cut, const char* reason) {
    if (!ctx->waits_made) return mon_clock_hold_call(ctx, ms, reason);
    const int64_t left = queue_left_ms(ctx, ms, !ctx->wait_retry);
    if (left <= 0) return 0;
    MonSession* s = mon_session();
    s->hold_cut_wait.stop = ctx->run_stop;
    s->hold_cut_wait.cut = cut;
    const MonCallWait w = {mon_wait_time_or_cut, (void*)&s->hold_cut_wait, 0, reason, left};
    mon_request_wait(ctx, &w);
    return 1;
}

/* The early end of mon_clock_hold_call_until for a background program without a typed console: its restart flag */
static int restart_flag_now(void) {
    const MonSession* s = mon_session();
    return s && s->hold_wait.restart && __atomic_load_n(s->hold_wait.restart, __ATOMIC_ACQUIRE) != 0u;
}

int mon_clock_hold_call_typed_or_restart(MonContext* ctx, int64_t ms, const char* reason, const volatile uint8_t* restart) {
    MonSession* s = mon_session();
    if (!restart || !s) return mon_clock_hold_call_typed(ctx, ms, reason);
    if (__atomic_load_n(restart, __ATOMIC_ACQUIRE) != 0u) return 0;
    s->hold_wait.restart = restart;
    const ConsoleIO* con = s->console;
    if (!ctx->waits_made) {   /* no run library: slices slept here, the flag looked at between them */
        const int r = mon_clock_hold_call_until(ctx, ms, reason, restart_flag_now);
        return r == 1 ? 1 : 0;
    }
    if (con && con->wait_for_input_until && con->peek_waiting && con->is_typed && con->is_typed(con->context))
        return mon_clock_hold_call_typed(ctx, ms, reason);
    /* one wait of the whole time, ended by the wake mon_xmsg gives when it sets the flag */
    const int64_t left = queue_left_ms(ctx, ms, !ctx->wait_retry);
    if (left <= 0) return 0;
    s->hold_restart_wait.stop = ctx->run_stop;
    s->hold_restart_wait.restart = restart;
    const MonCallWait w = {mon_wait_time_or_restart, (void*)&s->hold_restart_wait, 0, reason, left};
    mon_request_wait(ctx, &w);
    return 1;
}

int mon_clock_hold_call_typed(MonContext* ctx, int64_t ms, const char* reason) {
    MonSession* s = mon_session();
    const ConsoleIO* con = s ? s->console : NULL;
    if (!ctx->waits_made || !con || !con->wait_for_input_until || !con->peek_waiting || !con->is_typed ||
        !con->is_typed(con->context)) {
        return mon_clock_hold_call(ctx, ms, reason);
    }
    const int64_t left = queue_left_ms(ctx, ms, !ctx->wait_retry);
    if (left <= 0) return 0;
    /* The bytes waiting now are not new: the wait ends at the first byte typed after this. */
    s->hold_wait.stop = ctx->run_stop;
    s->hold_wait.console = con;
    s->hold_wait.seen = con->peek_waiting(con->context, NULL, 0);
    const MonCallWait w = {mon_wait_time_or_typed, (void*)&s->hold_wait, 0, reason, left};
    mon_request_wait(ctx, &w);
    return 1;
}

/* The wake of the waits (mon_wait_wake): one lock and one condition for the whole process. It holds
 * no SINTRAN state, only the means to end a wait early; a wake ends every wait that is made at that
 * moment, and each looks again at its own stop flag. */
#ifdef _WIN32
static SRWLOCK            s_wake_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_wake_cond = CONDITION_VARIABLE_INIT;
#else
static pthread_mutex_t s_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_wake_cond;
static pthread_once_t  s_wake_once = PTHREAD_ONCE_INIT;

static void wake_init(void) {
    pthread_condattr_t a;
    (void)pthread_condattr_init(&a);
#ifndef __APPLE__
    (void)pthread_condattr_setclock(&a, CLOCK_MONOTONIC);   /* macOS: a relative wait below */
#endif
    (void)pthread_cond_init(&s_wake_cond, &a);
    (void)pthread_condattr_destroy(&a);
}
#endif

void mon_wait_wake(void) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&s_wake_lock);
    WakeAllConditionVariable(&s_wake_cond);
    ReleaseSRWLockExclusive(&s_wake_lock);
#else
    (void)pthread_once(&s_wake_once, wake_init);
    (void)pthread_mutex_lock(&s_wake_lock);
    (void)pthread_cond_broadcast(&s_wake_cond);
    (void)pthread_mutex_unlock(&s_wake_lock);
#endif
}

void mon_wait_stop(volatile int* stop, int value) {
    if (stop) __atomic_store_n(stop, value, __ATOMIC_RELEASE);
    mon_wait_wake();
}

/* Waits on the wake condition for at most ms, the lock held. Returns at a wake, at the end of the
 * time or spuriously: the caller looks at its flag and the clock again. */
static void wake_wait_locked(int64_t ms) {
#ifdef _WIN32
    (void)SleepConditionVariableSRW(&s_wake_cond, &s_wake_lock, ms > 0x7FFFFFFELL ? 0x7FFFFFFEu : (DWORD)ms, 0);
#elif defined(__APPLE__)
    struct timespec rel;
    rel.tv_sec = (time_t)(ms / 1000);
    rel.tv_nsec = (long)((ms % 1000) * 1000000L);
    (void)pthread_cond_timedwait_relative_np(&s_wake_cond, &s_wake_lock, &rel);
#else
    struct timespec abs;
    (void)clock_gettime(CLOCK_MONOTONIC, &abs);
    abs.tv_sec += (time_t)(ms / 1000);
    abs.tv_nsec += (long)((ms % 1000) * 1000000L);
    if (abs.tv_nsec >= 1000000000L) {
        abs.tv_sec += 1;
        abs.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(&s_wake_cond, &s_wake_lock, &abs);
#endif
}

int mon_wait_for(int (*state)(void* ctx), void* ctx, int64_t timeout_ms) {
    struct timespec t0, t1;
    int r;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
#ifdef _WIN32
    AcquireSRWLockExclusive(&s_wake_lock);
#else
    (void)pthread_once(&s_wake_once, wake_init);
    (void)pthread_mutex_lock(&s_wake_lock);
#endif
    for (;;) {
        r = state(ctx);
        if (r != 0) break;
        int64_t left = 0x7FFFFFFELL;
        if (timeout_ms >= 0) {
            (void)clock_gettime(CLOCK_MONOTONIC, &t1);
            const int64_t gone = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
            if (gone >= timeout_ms) break;
            left = timeout_ms - gone;
        }
        wake_wait_locked(left);
    }
#ifdef _WIN32
    ReleaseSRWLockExclusive(&s_wake_lock);
#else
    (void)pthread_mutex_unlock(&s_wake_lock);
#endif
    return r;
}

/* 1 the run stops, 2 the wait is cut, 0 neither: looked at with the wake's lock held (mon_wait_for) */
static int hold_cut_state(void* context) {
    const struct MonHoldCutWait* hw = (const struct MonHoldCutWait*)context;
    if (hw->stop && __atomic_load_n(hw->stop, __ATOMIC_ACQUIRE)) return 1;
    if (hw->cut && __atomic_load_n(hw->cut, __ATOMIC_ACQUIRE)) return 2;
    return 0;
}

MonWaitResult mon_wait_time_or_cut(void* context, uint64_t ticket, int64_t timeout_ms) {
    (void)ticket;
    const int r = mon_wait_for(hold_cut_state, context, timeout_ms);
    return r == 1 ? MON_WAIT_ABORTED : r == 2 ? MON_WAIT_WOKEN : MON_WAIT_TIMEOUT;
}

static int hold_restart_state(void* context) {
    const struct MonHoldRestartWait* hw = (const struct MonHoldRestartWait*)context;
    if (hw->stop && __atomic_load_n(hw->stop, __ATOMIC_ACQUIRE)) return 1;
    if (hw->restart && __atomic_load_n(hw->restart, __ATOMIC_ACQUIRE) != 0u) return 2;
    return 0;
}

MonWaitResult mon_wait_time_or_restart(void* context, uint64_t ticket, int64_t timeout_ms) {
    (void)ticket;
    const int r = mon_wait_for(hold_restart_state, context, timeout_ms);
    return r == 1 ? MON_WAIT_ABORTED : r == 2 ? MON_WAIT_WOKEN : MON_WAIT_TIMEOUT;
}

MonWaitResult mon_wait_time_or_typed(void* context, uint64_t ticket, int64_t timeout_ms) {
    const struct MonHoldWait* hw = (const struct MonHoldWait*)context;
    struct timespec t0, t1;
    (void)ticket;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (hw->stop && __atomic_load_n(hw->stop, __ATOMIC_ACQUIRE)) return MON_WAIT_ABORTED;
        (void)clock_gettime(CLOCK_MONOTONIC, &t1);
        const int64_t gone = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
        if (gone >= timeout_ms) return MON_WAIT_TIMEOUT;
        /* The console's wait is given the whole time that is left, in one call. It returns at once
         * when a byte is typed; the host that sets the stop flag (mon_wait_stop) makes this wait
         * return too, as it is the host's own console. Back early with no byte: the flag and the
         * clock are looked at again. */
        /* a background program's restart flag ends the wait too: looked at between slices of one tick */
        if (hw->restart && __atomic_load_n(hw->restart, __ATOMIC_ACQUIRE) != 0u) return MON_WAIT_WOKEN;
        const int64_t give = hw->restart && timeout_ms - gone > MON_CLOCK_SLICE_MS ? MON_CLOCK_SLICE_MS : timeout_ms - gone;
        const int got = hw->console->wait_for_input_until(hw->console->context, hw->seen, give);
        if (got > 0) return MON_WAIT_WOKEN;   /* a byte typed: the call looks at it (an ESCAPE breaks) */
        if (got < 0) {                        /* no byte can come: the time only */
            return mon_wait_time((void*)hw->stop, ticket, timeout_ms - gone);
        }
    }
}

MonWaitResult mon_wait_time(void* context, uint64_t ticket, int64_t timeout_ms) {
    const volatile int* stop = (const volatile int*)context;
    struct timespec t0, t1;
    MonWaitResult r;
    (void)ticket;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
#ifdef _WIN32
    AcquireSRWLockExclusive(&s_wake_lock);
#else
    (void)pthread_once(&s_wake_once, wake_init);
    (void)pthread_mutex_lock(&s_wake_lock);
#endif
    /* The flag is looked at with the lock held: a host that sets it and then wakes (mon_wait_stop)
     * cannot slip its wake in between the look and the wait. */
    for (;;) {
        if (stop && __atomic_load_n(stop, __ATOMIC_ACQUIRE)) {
            r = MON_WAIT_ABORTED;
            break;
        }
        (void)clock_gettime(CLOCK_MONOTONIC, &t1);
        const int64_t gone = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
        if (gone >= timeout_ms) {
            r = MON_WAIT_TIMEOUT;
            break;
        }
        wake_wait_locked(timeout_ms - gone);   /* the whole time left, in one wait */
    }
#ifdef _WIN32
    ReleaseSRWLockExclusive(&s_wake_lock);
#else
    (void)pthread_mutex_unlock(&s_wake_lock);
#endif
    return r;
}

void mon_clock_reset_session(void) {
    clock_gettime(CLOCK_MONOTONIC, &mon_session()->clock_start);
    mon_session()->clock_started = 1;
}

/* Whole seconds since the log-in of the session being served (TIME-USED: TIME LOGGED ON). Time
 * logged on is time of day, not CPU time: the host's monotonic clock from the log-in
 * (mon_session_set_user) measures it. 0 in deterministic runs. */
int mon_clock_session_logged_on_seconds(const struct MonSession *s, uint32_t *seconds)
{
    if (s == NULL || seconds == NULL)
        return -1;
    if (mon_system()->clock_pinned)
    {
        *seconds = 0u;
        return 0;
    }
    if (!s->clock_started)
        return -1;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t d = (int64_t)(now.tv_sec - s->clock_start.tv_sec) -
                      (now.tv_nsec < s->clock_start.tv_nsec ? 1 : 0);
    *seconds = d < 0 ? 0u : (uint32_t)d;
    return 0;
}

uint32_t mon_clock_logged_on_seconds(void) {
    if (mon_system()->clock_pinned) return 0u;
    ensure_session();
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t s = (int64_t)(now.tv_sec - mon_session()->clock_start.tv_sec) -
                      (now.tv_nsec < mon_session()->clock_start.tv_nsec ? 1 : 0);
    return s < 0 ? 0u : (uint32_t)s;
}
