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

    /* mon_clock_set, the clock part of 111B SetClock (worker UPDAT, 025-S3IRPIT 041147B): limits from the
     * tables at 041135B-041146B, seconds and units to 0 (9CLO0, 9CLO1 cleared at 041210B-041211B). */
    check(mon_clock_set(30, 14, 5, 6, 1990) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1990, 6, 5, 14, 30, 0),
          "pinned: set to 5 June 1990 14.30, seconds 0");
    check(mon_clock_set(60, 14, 5, 6, 1990) == MON_CLOCK_SET_OUT_OF_RANGE && gives(mon_clock_now(), 1990, 6, 5, 14, 30, 0),
          "minute 60: refused, clock as it was");
    check(mon_clock_set(0, 25, 5, 6, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "hour 25: refused");
    check(mon_clock_set(1, 24, 5, 6, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "hour 24 with a minute: refused (041162B-041172B)");
    /* Hour 24 minute 0: UPDAT takes it; the clock reads 24.00 on the day set and runs on in hour 24; KALDR
     * (XC-P2-2.NPL 027260B-027320B) looks at the hour only when the minute carries, and then takes 24 off
     * it and adds a day, so 24.59 is followed by 01.00 of the next day. Measured on lane 2 (nd-lang
     * docs/measurements/round19-lane2-2026-12-13.md, command file U24A): UPDAT 0,24,12,12,1988 gives
     * 24.00.01 12 DECEMBER, 24.01.05 after HOLD 1,3, 01.06.11 13 DECEMBER after HOLD 65,3. */
    check(mon_clock_set(0, 24, 5, 6, 1990) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1990, 6, 5, 24, 0, 0),
          "hour 24 minute 0: taken, reads 24.00 on 5 June");
    mon_clock_set_deterministic(mon_clock_now() + 59 * 60 + 59);
    check(gives(mon_clock_now(), 1990, 6, 5, 24, 59, 59), "hour 24: 24.59.59 still on 5 June");
    mon_clock_set_deterministic(mon_clock_now() + 1);
    check(gives(mon_clock_now(), 1990, 6, 6, 1, 0, 0), "hour 24: then 01.00.00 on 6 June (KALDR takes 24 off)");
    check(mon_clock_set(0, 24, 31, 12, 1990) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1990, 12, 31, 24, 0, 0),
          "hour 24 on 31 December: 24.00 on 31 December 1990");
    mon_clock_set_deterministic(mon_clock_now() + 3600);
    check(gives(mon_clock_now(), 1991, 1, 1, 1, 0, 0), "an hour on: 01.00 on 1 January 1991");
    check(mon_clock_set(0, 24, 29, 2, 1988) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1988, 2, 29, 24, 0, 0),
          "hour 24 on 29 February 1988");
    check(mon_clock_set(30, 10, 5, 6, 1990) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1990, 6, 5, 10, 30, 0),
          "a later set ends hour 24");
    check(mon_clock_set(0, 0, 0, 6, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "day 0: refused");
    check(mon_clock_set(0, 0, 1, 13, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "month 13: refused");
    check(mon_clock_set(0, 0, 1, 1, 1981) == MON_CLOCK_SET_OUT_OF_RANGE, "year 1981: refused (lower limit 1982)");
    check(mon_clock_set(0, 0, 1, 1, 2001) == MON_CLOCK_SET_OUT_OF_RANGE, "year 2001: refused (upper limit 2000)");
    /* Days 29-31: UPDAT gives month and year to MNTH1 and takes the day when T < -day (041175B-041202B);
     * MNTH1's bytes from the K05 carve (014063B), the same as XC-P2-2.NPL: T = -(days in the month + 1). */
    check(mon_clock_set(0, 0, 31, 4, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "31 April: refused (MNTH1 T -31)");
    check(mon_clock_set(0, 0, 30, 4, 1990) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1990, 4, 30, 0, 0, 0),
          "30 April: taken");
    check(mon_clock_set(0, 0, 31, 1, 1990) == MON_CLOCK_SET_DONE, "31 January: taken (MNTH1 T -32)");
    check(mon_clock_set(0, 0, 31, 8, 1990) == MON_CLOCK_SET_DONE, "31 August: taken");
    check(mon_clock_set(0, 0, 31, 9, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "31 September: refused");
    check(mon_clock_set(0, 0, 31, 12, 1990) == MON_CLOCK_SET_DONE, "31 December: taken");
    check(mon_clock_set(0, 0, 29, 2, 1990) == MON_CLOCK_SET_OUT_OF_RANGE, "29 February 1990: refused (MNTH1 T -29)");
    check(mon_clock_set(0, 0, 29, 2, 1988) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 1988, 2, 29, 0, 0, 0),
          "29 February 1988: taken (year AND 3 = 0, T -30)");
    check(mon_clock_set(0, 0, 30, 2, 1988) == MON_CLOCK_SET_OUT_OF_RANGE, "30 February 1988: refused");
    check(mon_clock_set(0, 0, 29, 2, 2000) == MON_CLOCK_SET_DONE, "29 February 2000: taken (2000 AND 3 = 0)");
    check(mon_clock_set(59, 23, 28, 12, 2000) == MON_CLOCK_SET_DONE && gives(mon_clock_now(), 2000, 12, 28, 23, 59, 0),
          "pinned: the last minute the limits take");
    mon_clock_clear_deterministic();
    {
        /* Not pinned: the host clock goes on from the value set */
        check(mon_clock_set(0, 12, 1, 3, 1995) == MON_CLOCK_SET_DONE, "real clock: set to 1 March 1995 12.00");
        struct tm r;
        const int ok = mon_date_host_to_sintran(mon_clock_now(), &r) != NULL && r.tm_year == 95 && r.tm_mon == 2 &&
                       r.tm_mday == 1 && r.tm_hour == 12 && r.tm_min == 0 && r.tm_sec < 5;
        check(ok, "real clock: reads 1 March 1995 12.00, a few seconds on at most");
        mon_clock_set_offset_zero();
        check(labs((long)(mon_clock_now() - time(NULL))) < 2,
              "offset taken away: the host clock again");
    }
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
