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

struct MonContext;

/* Print the two lines on terminal 1 and end the program; reason names the call for the log and the
 * program's end. number is the MON number (octal digits are printed). */
void mon_nd100_illegal_monitor_call(struct MonContext* ctx, unsigned number, const char* reason);

#endif
