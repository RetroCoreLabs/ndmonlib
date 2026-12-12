/*
 * MON 111B (73 decimal): SetClock (UPDAT)
 *
 * Gives new values to the computer's clock and calendar. If the computer panel has a clock, it is updated.
 *
 * - The startup time for RT programs can be set by StartupTime. Such RT programs start according to the new time.
 * - Illegal time values, e.g. 61 minutes, stop the program and output a message.
 *
 * Parameters:
 *   [I] Minute (INTEGER): input
 *   [I] Hour (INTEGER): input
 *   [I] Day (INTEGER): input
 *   [I] Month (INTEGER): input
 *   [I] Year (INTEGER): input
 *
 * Built from the carve of the worker UPDAT (SINTRAN III VSX/500 L07 025-S3IRPIT 041147B, MCTAB[111B]
 * 044-S3IDPIT 005731B = 041147B): GET5 (000362B) fetches the five values; the limits and the clock words
 * are in mon_clock_set (mon_clock.h). An illegal value goes to 9ERRA (012201B) and RETXI (010325B): the
 * program stops with a message (manual); the message is not carved, so ndmonlib stops it by name.
 * Not carved or measured, so not done: the ND-100 form, who may call it (manual: user RT and user SYSTEM;
 * the worker checks no user), the panel clock, RT programs started by the new time.
 */

#include "mon.h"
#include "mon_clock.h"
#include <stdio.h>

MonResult mon_111B_SetClock(MonContext* ctx) {
    static const char* const names[5] = {"Minute", "Hour", "Day", "Month", "Year"};
    int v[5];
    char why[200];
    if (ctx->arg_count < 5) {
        mon_request_halt(ctx, "SetClock (111B) with fewer than five parameters was not measured");
        return MON_ERROR;
    }
    for (uint32_t i = 0; i < 5u; i++) {
        v[i] = (int)(int32_t)mon_read_param_word(ctx, i);
        MON_LOG_IN_WORD(ctx, i, names[i]);
    }
    const int r = mon_clock_set(v[0], v[1], v[2], v[3], v[4]);
    if (r == MON_CLOCK_SET_DONE) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (r == MON_CLOCK_SET_OUT_OF_RANGE) {
        (void)snprintf(why, sizeof why,
                       "SetClock (111B) %d.%d %d/%d %d: an illegal value; SINTRAN III stops the program with a "
                       "message (UPDAT 041214B, 9ERRA) whose text is not carved",
                       v[1], v[0], v[2], v[3], v[4]);
    } else {
        (void)snprintf(why, sizeof why,
                       "SetClock (111B) %d.%d %d/%d %d: hour 24 with minute 0 is taken by UPDAT, what the clock "
                       "then reads is not carved (073625B)",
                       v[1], v[0], v[2], v[3], v[4]);
    }
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
