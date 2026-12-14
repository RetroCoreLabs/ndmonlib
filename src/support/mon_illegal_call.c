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

#include <stdio.h>

void mon_nd100_illegal_monitor_call(MonContext* ctx, unsigned number, const char* reason) {
    char line[64];
    char num[24];
    /* "  ERROR 00 AT     54; ILLEGAL MONITOR CALL": the address after the MON, octal, 7 wide */
    snprintf(line, sizeof line, "  ERROR 00 AT%7o; ILLEGAL MONITOR CALL", (unsigned)(uint16_t)ctx->return_address);
    mon_print_error_line(line);
    /* "    342", CR LF, CR LF */
    snprintf(num, sizeof num, "    %o\r\n\r\n", number);
    for (const char* p = num; *p; p++) mon_terminal_put_byte(1u, (uint8_t)*p);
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
