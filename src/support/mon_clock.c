/*
 * mon_clock - Deterministic clock source for MON time/date calls.
 * See mon_clock.h for the contract.
 */
#include "mon_clock.h"
#include "mon_session.h"
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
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
    return mon_system()->clock_pinned ? mon_system()->clock_pinned_epoch : time(NULL);
}

time_t mon_clock_now_units(uint32_t* units) {
    if (mon_system()->clock_pinned) {
        if (units) *units = 0u;
        return mon_system()->clock_pinned_epoch;
    }
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    if (units) *units = (uint32_t)(now.tv_nsec / 20000000L);   /* 20 ms a unit: 0..49 */
    return (time_t)now.tv_sec;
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

int mon_clock_decade_shift_for(int year, int month, int day) {
    int shift = 0;
    if (year < MON_CLOCK_SINTRAN_FIRST_YEAR) {
        return -1;   /* moving back cannot reach the window */
    }
    while (year - shift >= MON_CLOCK_SINTRAN_FIRST_YEAR) {
        int y = year - shift;
        if (y <= MON_CLOCK_SINTRAN_LAST_YEAR && !(month == 2 && day == 29 && !is_leap_year(y))) {
            return shift;
        }
        shift += 10;
    }
    return -1;
}

int mon_clock_decade_shift(void) {
    struct tm today;
    if (!breakdown_host(mon_clock_now(), &today)) {
        return 0;
    }
    int year = today.tm_year + 1900;
    int shift = mon_clock_decade_shift_for(year, today.tm_mon + 1, today.tm_mday);
    if (shift < 0) {
        fprintf(stderr,
                "The host date %04d-%02d-%02d cannot be moved back by whole decades into the "
                "years SINTRAN III takes (%d to %d). Set the host clock to a later date.\n",
                year, today.tm_mon + 1, today.tm_mday,
                MON_CLOCK_SINTRAN_FIRST_YEAR, MON_CLOCK_SINTRAN_LAST_YEAR);
        exit(EXIT_FAILURE);
    }
    return shift;
}

struct tm* mon_clock_breakdown(time_t t, struct tm* out) {
    if (!breakdown_host(t, out)) {
        return NULL;
    }
    out->tm_year -= mon_clock_decade_shift();
    return out;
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

int mon_clock_hold(int32_t count, int32_t unit) {
    static const int64_t unit_ms[5] = {0, 20, 1000, 60000, 3600000};
    if (unit < 1 || unit > 4 || count < 0) return -1;
    int64_t ms = (int64_t)count * unit_ms[unit];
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
    return 0;
}

void mon_clock_reset_session(void) {
    clock_gettime(CLOCK_MONOTONIC, &mon_session()->clock_start);
    mon_session()->clock_started = 1;
}
