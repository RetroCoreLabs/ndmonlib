/*
 * test_dates.c - the one date rule, host to SINTRAN III and back (include/ndmon/mon_clock.h;
 * nd-lang docs/analysis-sintran-dates.md section 6). Run with TZ=UTC.
 */
#define _DEFAULT_SOURCE
#include "ndmon/mon_clock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(int ok, const char* what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static time_t utc(int y, int mo, int d, int h, int m, int s)
{
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = m;
    t.tm_sec = s;
    return timegm(&t);
}

static int gives(time_t t, int y, int mo, int d, int h, int m, int s)
{
    struct tm r;
    return mon_date_host_to_sintran(t, &r) && r.tm_year + 1900 == y && r.tm_mon + 1 == mo && r.tm_mday == d &&
           r.tm_hour == h && r.tm_min == m && r.tm_sec == s;
}

static int back(int y, int mo, int d, int h, int m, int s, time_t want)
{
    struct tm r;
    time_t t = 0;
    memset(&r, 0, sizeof r);
    r.tm_year = y - 1900;
    r.tm_mon = mo - 1;
    r.tm_mday = d;
    r.tm_hour = h;
    r.tm_min = m;
    r.tm_sec = s;
    return mon_date_sintran_to_host(&r, &t) == 0 && t == want;
}

int main(void)
{
    struct tm bad;
    time_t t;
    setenv("TZ", "UTC", 1);
    tzset();
    check(gives(utc(2026, 12, 2, 11, 46, 1), 1996, 12, 2, 11, 46, 1), "2 December 2026: 1996");
    check(gives(utc(2030, 12, 31, 23, 59, 59), 2000, 12, 31, 23, 59, 59), "31 December 2030: 2000");
    check(gives(utc(2031, 1, 1, 0, 0, 0), 2001, 1, 1, 0, 0, 0), "1 January 2031: 2001, on past 2000");
    check(gives(utc(2043, 12, 31, 0, 0, 0), 2013, 12, 31, 0, 0, 0), "2043: 2013");
    check(gives(utc(2044, 1, 1, 0, 0, 0), 2014, 1, 1, 0, 0, 0), "2044: 2014 in the clock");
    check(gives(utc(2028, 2, 28, 12, 0, 0), 1998, 2, 28, 12, 0, 0), "28 February 2028: 28 February 1998");
    check(gives(utc(2028, 2, 29, 12, 0, 0), 1998, 2, 28, 12, 0, 0), "29 February 2028: the 28th a second time");
    check(gives(utc(2028, 3, 1, 0, 0, 0), 1998, 3, 1, 0, 0, 0), "1 March 2028: 1 March 1998");
    check(gives(utc(2012, 1, 1, 0, 0, 0), 1982, 1, 1, 0, 0, 0), "1 January 2012: 1 January 1982");
    check(gives(utc(2011, 12, 31, 23, 59, 59), 1982, 1, 1, 0, 0, 0), "a second before: 1 January 1982, 00.00.00");
    check(gives(utc(1975, 6, 7, 8, 9, 10), 1982, 1, 1, 0, 0, 0), "1975: 1 January 1982");
    check(back(1996, 12, 2, 11, 46, 1, utc(2026, 12, 2, 11, 46, 1)), "back: 2026");
    check(back(2013, 12, 31, 0, 0, 0, utc(2043, 12, 31, 0, 0, 0)), "back: 2043");
    check(back(1998, 2, 28, 12, 0, 0, utc(2028, 2, 28, 12, 0, 0)), "back: the 28th of February");
    check(back(1996, 2, 29, 1, 2, 3, utc(2026, 2, 28, 1, 2, 3)), "back: 29 February 1996, 28 February 2026");
    memset(&bad, 0, sizeof bad);
    bad.tm_mon = 12;
    bad.tm_mday = 1;
    check(mon_date_sintran_to_host(&bad, &t) == -1, "month 13 has no host time");
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    check(gives(MON_CLOCK_PINNED_EPOCH_DEFAULT, 1990, 1, 1, 12, 0, 0), "pinned: the instant as it is");
    check(back(1990, 1, 1, 12, 0, 0, MON_CLOCK_PINNED_EPOCH_DEFAULT), "pinned, back");
    mon_clock_clear_deterministic();
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
