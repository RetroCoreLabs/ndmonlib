/*
 * MON 142B [ERMON/ToErrorDevice]
 *
 * Outputs a user-defined, real-time error. The error message is output on the
 * error device, i.e. normally the console.
 *
 * Example output format:
 *   "23.10.59 ERROR 59 AT XPROG AT 134562, USER ERROR, SUBERROR 4"
 *
 * Parameters (all are 32-bit WORD on ND-500):
 *   [I] ErrorNumber (W INTEGER): Error number (50-69). This number is output
 *       following "ERROR".
 *   [I] SubErrorNumber (W INTEGER): Suberror number.
 *
 * Note: On ND-500, INTEGER = 32-bit Word (W type).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"

/* SINTRAN III VSX/500 L refused 142B from an ND-500 program of a user, at the console and at
 * terminal 47B, logged in as LANE2 and as SYSTEM: 1013B "Illegal monitor call number", nothing
 * printed, the program went on (nd-lang probe GTOW, lane 2). From an ND-100 program of a user it
 * ended the program with "ILLEGAL MONITOR CALL 142" and logged it on the console (probe MONOU);
 * the ND-100 entry has no calling form and stops by name. The manual names RT programs only;
 * ndmonlib runs no RT programs, so every 142B it sees is a user's. */
MonResult mon_142B_ToErrorDevice(MonContext* ctx) {
    mon_log(MON_LOG_INFO, MON_ID_142B ": from a user's program: 1013B, as on lane 2");
    mon_set_error(ctx, MON_ERR_ND500_ILLEGAL_MON_CALL);   /* 1013B */
    return MON_ERROR;
}
