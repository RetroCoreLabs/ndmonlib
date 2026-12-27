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
#include <string.h>

/* The error device's block of a run-time error end, as lane 2 wrote it for ILLEGAL MONITOR CALL (15B:0B) and ILLEGAL
 * SEGMENT NUMBER (15B:17B): CR LF, "ERROR   * <code> * <date> * BAKnn.<the address after the MON>B", then "SINTRAN III
 * Runtime System", <text> and <label><value>B, each indented 10 and ending CR LF. label is padded with dots to 22
 * characters ("Monitor call number..." and "Segment..............."). Measured for a background program with error
 * device 1 only: the rest stops the program by name and gives false (BUGS.md M105). */
bool mon_runtime_error_block(const char* code, const char* text, unsigned address, const char* label,
                             unsigned value, const char* what, char* report, size_t report_max) {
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
        snprintf(report, report_max, "%s: the report on error device %oB is not measured", what, (unsigned)dev);
        return false;
    }
    if (s->rt_program != NULL || s->background_no == 0u) {
        snprintf(report, report_max, "%s from an RT program or a program with no "
                 "background program: the error device's report is not measured", what);
        return false;
    }
    if (mon_date_host_to_sintran(mon_clock_now(), &d) == NULL) {
        snprintf(report, report_max, "%s: no time of day for the error device's report", what);
        return false;
    }
    const int k = snprintf(report, report_max,
                           "\r\nERROR   * %s * %04d-%02d-%02d %02d:%02d:%02d * BAK%02u.%oB\r\n"
                           "          SINTRAN III Runtime System\r\n"
                           "          %s\r\n",
                           code, d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec,
                           (unsigned)s->background_no, (unsigned)(uint16_t)address, text);
    if (label == NULL || k < 0 || (size_t)k >= report_max) return true;
    char dots[24];
    size_t n = strlen(label);
    if (n > 22u) n = 22u;
    memcpy(dots, label, n);
    while (n < 22u) dots[n++] = '.';
    dots[n] = '\0';
    snprintf(report + k, report_max - (size_t)k, "          %s%oB\r\n", dots, value);
    return true;
}

/* As mon_runtime_error_block for a monitor call's error end: the address is the one after the MON; anything not
 * measured stops the program by name. */
static bool runtime_error_report(MonContext* ctx, const char* code, const char* text, const char* label,
                                 unsigned value, const char* what, char* report, size_t report_max) {
    if (mon_runtime_error_block(code, text, (unsigned)(uint16_t)ctx->return_address, label, value, what, report,
                                report_max))
        return true;
    mon_request_halt(ctx, report);
    return false;
}

bool mon_illegal_call_report(MonContext* ctx, unsigned number, char* report, size_t report_max) {
    char what[48];
    snprintf(what, sizeof what, "ILLEGAL MONITOR CALL (%oB)", number);
    return runtime_error_report(ctx, "15B:0B", "Illegal monitor call", "Monitor call number", number, what, report,
                                report_max);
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

void mon_nd100_illegal_segment_number(MonContext* ctx, unsigned segment, const char* reason) {
    char line[64];
    char report[320];
    if (!runtime_error_report(ctx, "15B:17B", "Illegal segment number", "Segment", segment,
                              "ILLEGAL SEGMENT NUMBER (323B)", report, sizeof report))
        return;
    snprintf(line, sizeof line, "  ERROR 15 AT%7o; ILLEGAL SEGMENT NUMBER", (unsigned)(uint16_t)ctx->return_address);
    mon_print_error_line(line);
    /* "SEGMENT NO.:       1", CR LF, CR LF (M2E15 on lane 2: 7 blanks before the 1, so the segment octal is 8 wide
     * after the colon, one wider than the address in the line above) */
    snprintf(line, sizeof line, "SEGMENT NO.:%8o\r\n\r\n", segment);
    for (const char* p = line; *p; p++) mon_terminal_put_byte(1u, (uint8_t)*p);
    mon_error_report_set(report);
    mon_last_error_end_tail_written(); /* the second CR LF is the command loop's: the host adds none */
    /* The next program's 321B function 7: the error number's two digits as text, 2 and the address, the rule
     * mon_last_error_runtime_error states, measured for ERROR 00, 12 and 24. ERROR 15 goes through the same
     * routine (R15ERRD to 9ERRA in the L07 carve); its own function 7 was not read on lane 2. */
    mon_last_error_runtime_error(030465u, (uint16_t)ctx->return_address);
    mon_end_program(ctx, reason);
}
