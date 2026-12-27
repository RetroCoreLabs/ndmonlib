/*
 * mon_illegal_call.h - the end SINTRAN III gives an ND-100 background program for a monitor call it
 * refuses as illegal.
 *
 * Measured on lane 2 (SINTRAN III VSX/500 L on nd100x), user SYSTEM on terminal 1: the terminal got
 * CR LF, "  ERROR 00 AT <n>; ILLEGAL MONITOR CALL", CR LF, "    <number>", CR LF, CR LF, with <n> the
 * address after the MON in octal, and the program ended (nd-lang probes MONWG for 142B, MONGB and MONGI
 * for 342B, MONGD, MONGG and MONGH for 212B; docs/measurements/nd100-calling-forms-batch4-2026-12-09.md
 * and docs/measurements/moncall-334b-237b-nd100-2026-12-10.md). The report SINTRAN III also wrote on
 * the error device ("ERROR   * 15B:0B * <date> * BAK01.<n>B", "SINTRAN III Runtime System",
 * "Illegal monitor call", "Monitor call number...<number>B") is not written (ndmonlib BUGS M105).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef NDMON_MON_ILLEGAL_CALL_H
#define NDMON_MON_ILLEGAL_CALL_H

#include <stdbool.h>
#include <stddef.h>

struct MonContext;

/**
 * @brief The block SINTRAN III writes on the error device at a run-time error end, into report for
 * mon_error_report_set: CR LF, "ERROR   * <code> * <date> * BAKnn.<address>B", then "SINTRAN III Runtime System",
 * text and, when label is not NULL, label padded with dots to 22 characters and value in octal, each indented 10
 * and ending CR LF. Measured for a background program with error device 1 only (BUGS.md M105): otherwise report
 * gets why (what names the end) and the result is false.
 */
bool mon_runtime_error_block(const char* code, const char* text, unsigned address, const char* label,
                             unsigned value, const char* what, char* report, size_t report_max);

/**
 * @brief The error device's block after an ILLEGAL MONITOR CALL end ("ERROR   * 15B:0B * <date> * BAKnn.<the
 * address after the MON>B", "SINTRAN III Runtime System", "Illegal monitor call", "Monitor call number...<n>B"),
 * into report, for mon_error_report_set. Measured for a background program with error device 1 (BUGS.md M105);
 * anything else stops the program by name (mon_request_halt) and gives false: print nothing then.
 */
bool mon_illegal_call_report(struct MonContext* ctx, unsigned number, char* report, size_t report_max);

/* Print the two lines on terminal 1 and end the program; reason names the call for the log and the
 * program's end. number is the MON number (octal digits are printed). */
void mon_nd100_illegal_monitor_call(struct MonContext* ctx, unsigned number, const char* reason);

/* The run-time error of 104B with a count above 0 and a time unit not 1 to 4, from an ND-100 program
 * (nd-lang probes MONQW, MPAW on lane 2): CR LF, "  ERROR 12 AT <address>; ILLEGAL TIME PARAMETER",
 * CR LF, CR LF on terminal 1, and the program ends. address is the address after the MON 104B that
 * failed: the program's own (104B) or the HOLD command body's in S3CP (052024B, HOLD through 70B). */
void mon_nd100_illegal_time_parameter(struct MonContext* ctx, unsigned address, const char* reason);

/* 323B SegmentOverlay with SegmentNo 1 (LEGSEG to R15ERRD, 9ERRA #15), from an ND-100 background program. Lane 2
 * (MON lane low boots 68 and 69, nd-lang probe M2E15, ndmonlib BUGS M184): CR LF, "  ERROR 15 AT <address>;
 * ILLEGAL SEGMENT NUMBER", CR LF, "SEGMENT NO.:<segment, octal, 8 wide>", CR LF, CR LF on terminal 1; the error
 * device's report "ERROR   * 15B:17B * <date> * BAKnn.<address>B", "SINTRAN III Runtime System", "Illegal segment
 * number", "Segment...............<segment>B"; and the program ends. address is the address after the MON. */
void mon_nd100_illegal_segment_number(struct MonContext* ctx, unsigned segment, const char* reason);

#endif
