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
#include "mon_file_table.h"       /* mon_end_program */
#include "mon_terminal_state.h"   /* mon_terminal_put_byte */
#include "mon_calling_gen.h"
#include "ndmon/mon_error_text.h" /* mon_print_error_line */
#include "mon_illegal_call.h"     /* mon_illegal_call_report */
#include <stdio.h>

/* SINTRAN III VSX/500 L refused 142B from an ND-500 program of a user, at the console and at
 * terminal 47B, logged in as LANE2 and as SYSTEM: 1013B "Illegal monitor call number", nothing
 * printed, the program went on (nd-lang probe GTOW, lane 2). From an ND-100 program of a user it
 * ended the program with "ILLEGAL MONITOR CALL 142" and logged it on the console (probe MONOU);
 * nd-lang probe MONWG (batch 4) gave the bytes, built below. The manual names RT programs only;
 * ndmonlib runs no RT programs, so every 142B it sees is a user's. */
MonResult mon_142B_ToErrorDevice(MonContext* ctx) {
    mon_log(MON_LOG_INFO, MON_ID_142B ": from a user's program: 1013B, as on lane 2");
    mon_set_error(ctx, MON_ERR_ND500_ILLEGAL_MON_CALL);   /* 1013B */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): A the error number, T the suberror number; the call
 * does not come back. Measured on lane 2 with nd-lang probe MONWG (docs/measurements/
 * nd100-calling-forms-batch4-2026-12-09.md), A 032463B T 000064B as XMSG-XROU-CX-J00 had them, from
 * a background program of SYSTEM on terminal 1: the terminal got CR LF, "  ERROR 00 AT     10;
 * ILLEGAL MONITOR CALL", CR LF, "    142", CR LF, CR LF, with 10 the address after the MON (the MON
 * was at 7, as for ERROR 24, nd100x nd100_run.c), and the program ended; probe MONOU had the same
 * end for LANE2 and SYSTEM at the console and at terminal 47B. The two numbers do not show. The
 * report SINTRAN III then wrote on the error device ("ERROR   * 15B:0B * <date> * BAK01.10B",
 * "SINTRAN III Runtime System", "Illegal monitor call", "Monitor call number...142B") is left for
 * the host to print after its @ (mon_illegal_call_report, BUGS M105). How the next program's 321B function 7 sees this end was
 * not measured: the last-error record is left as a program not ended in a measured way, so
 * function 7 stops by name. */
MonResult mon_work_142B_ToErrorDevice(MonContext* ctx, MonArgs_142B* a) {
    char line[64];
    static const char number_line[] = "    142\r\n\r\n";
    char report[320];
    mon_log(MON_LOG_INFO, MON_ID_142B ": from an ND-100 program, A %06oB T %06oB: ILLEGAL MONITOR CALL, as on lane 2",
            (unsigned)a->ErrorNumber, (unsigned)a->SubErrorNumber);
    if (!mon_illegal_call_report(ctx, 0142u, report, sizeof report)) return MON_ERROR;
    snprintf(line, sizeof line, "  ERROR 00 AT%7o; ILLEGAL MONITOR CALL",
             (unsigned)(uint16_t)ctx->return_address);
    mon_print_error_line(line);
    for (const char* p = number_line; *p; p++) mon_terminal_put_byte(1u, (uint8_t)*p);
    mon_error_report_set(report);
    mon_last_error_end_tail_written(); /* the second CR LF is the command loop's: the host adds none */
    mon_end_program(ctx, "ToErrorDevice (142B) from an ND-100 program: ILLEGAL MONITOR CALL, the program ends");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
