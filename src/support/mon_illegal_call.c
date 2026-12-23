/*
 * mon_illegal_call.c - the end SINTRAN III gives an ND-100 background program for a monitor call it
 * refuses as illegal (include/ndmon/mon_illegal_call.h has the measurements).
 *
 * SPDX-License-Identifier: MIT
 */

#include "mon.h"
#include "mon_illegal_call.h"
#include "mon_file_table.h"       /* mon_end_program */
#include "mon_terminal_state.h"   /* mon_terminal_put_byte */
#include "ndmon/mon_error_text.h" /* mon_print_error_line */
#include "ndmon/mon_clock.h"      /* mon_clock_now, mon_date_host_to_sintran */
#include "mon_batch.h"            /* mon_error_device_get */
#include "mon_session.h"

#include <stdio.h>

bool mon_illegal_call_report(MonContext* ctx, unsigned number, char* report, size_t report_max) {
    /* The block SINTRAN III then writes on the error device, for the host to print after its @
     * (mon_error_report_take), as for 65B and 205B: CR LF, "ERROR   * 15B:0B * <date> * BAKnn.<the address
     * after the MON>B", "SINTRAN III Runtime System", "Illegal monitor call", "Monitor call number...<n>B",
     * each indented 10 and ending CR LF. Lane 2: 142B (nd-lang probe MONWG, docs/measurements/
     * nd100-calling-forms-batch4-2026-12-09.md) and 105B (UE-PSERVER-C03 on terminal 1, BAK01.146252B,
     * 2026-12-23); from terminal 39 the console got it named BAK02 (215b-105b-other-user-2026-12-18.md, OTH5).
     * Measured for a background program with error device 1 only: the rest stops by name (BUGS.md M105). */
    const MonSession* s = mon_session();
    uint16_t dev = 1u;
    struct tm d;
    if (mon_error_device_get(&dev) && dev != 1u) {
        snprintf(report, report_max, "ILLEGAL MONITOR CALL (%oB): the report on error device %oB is not measured",
                 number, (unsigned)dev);
        mon_request_halt(ctx, report);
        return false;
    }
    if (s->rt_program != NULL || s->background_no == 0u) {
        snprintf(report, report_max, "ILLEGAL MONITOR CALL (%oB) from an RT program or a program with no "
                 "background program: the error device's report is not measured", number);
        mon_request_halt(ctx, report);
        return false;
    }
    if (mon_date_host_to_sintran(mon_clock_now(), &d) == NULL) {
        mon_request_halt(ctx, "ILLEGAL MONITOR CALL: no time of day for the error device's report");
        return false;
    }
    snprintf(report, report_max,
             "\r\nERROR   * 15B:0B * %04d-%02d-%02d %02d:%02d:%02d * BAK%02u.%oB\r\n"
             "          SINTRAN III Runtime System\r\n"
             "          Illegal monitor call\r\n"
             "          Monitor call number...%oB\r\n",
             d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec,
             (unsigned)s->background_no, (unsigned)(uint16_t)ctx->return_address, number);
    return true;
}

void mon_nd100_illegal_monitor_call(MonContext* ctx, unsigned number, const char* reason) {
    char line[64];
    char num[24];
    char report[320];
    if (!mon_illegal_call_report(ctx, number, report, sizeof report)) return;
    /* "  ERROR 00 AT     54; ILLEGAL MONITOR CALL": the address after the MON, octal, 7 wide */
    snprintf(line, sizeof line, "  ERROR 00 AT%7o; ILLEGAL MONITOR CALL", (unsigned)(uint16_t)ctx->return_address);
    mon_print_error_line(line);
    /* "    342", CR LF, CR LF */
    snprintf(num, sizeof num, "    %o\r\n\r\n", number);
    for (const char* p = num; *p; p++) mon_terminal_put_byte(1u, (uint8_t)*p);
    mon_error_report_set(report);
    mon_last_error_end_tail_written(); /* the second CR LF is the command loop's: the host adds none */
    /* the next program's 321B function 7: "00", 2, the address printed (mon_terminal_state.c) */
    mon_last_error_runtime_error(030060u, (uint16_t)ctx->return_address);
    mon_end_program(ctx, reason);
}

void mon_nd100_illegal_time_parameter(MonContext* ctx, unsigned address, const char* reason) {
    char line[64];
    snprintf(line, sizeof line, "  ERROR 12 AT%7o; ILLEGAL TIME PARAMETER", (unsigned)(uint16_t)address);
    mon_print_error_line(line);
    mon_terminal_put_byte(1u, '\r');
    mon_terminal_put_byte(1u, '\n');
    /* the next program's 321B function 7: "12" (030462B), 2, the address printed (nd-lang probes
     * MOZR then MOZU, command file UE7, lane 2; docs/measurements/round19-lane2-2026-12-13.md section 7) */
    mon_last_error_runtime_error(030462u, (uint16_t)address);
    mon_end_program(ctx, reason);
}
