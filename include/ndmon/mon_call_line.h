/*
 * mon_call_line.h - one line read from the own terminal inside a monitor call.
 *
 * MIT License - see the LICENSE file in the repository root.
 *
 * SINTRAN III asks a question inside some monitor calls and reads the answer from the terminal
 * while the calling program waits. The case built today: a command given through 70B from an
 * ND-100 program that asks for a parameter left out (OPERATOR, HOLD). The command processor's
 * parameter reader prints the question and reads a whole new line with GCOM, and at the terminal
 * GCOM reads it with EDIT (NDInsight L07 carve, tools/sintran-segment-carver/versions/L-VSX-500/re/
 * command-processor/S3CP-PARSER/GPAR.md section 3, 035727B-035750B; GCOM.md, 035573B JPL I 51 to
 * EDIT 026060B). The editing is EDIT's own port (mon_line_edit.h) on the session's one old line,
 * started as EDIT starts (026103B-026107B: break strategy 1 and echo 1 on the own terminal).
 *
 * The call that reads is made again until the line is there: each entry takes the bytes typed so
 * far; with no byte left the caller sets the console wait and returns without committing the call.
 */
#ifndef MON_CALL_LINE_H
#define MON_CALL_LINE_H

#include "mon_types.h"
#include <stdbool.h>
#include <stddef.h>

#define MON_CALL_LINE_DONE    1   /* the line is in out, without its CR, NUL-ended */
#define MON_CALL_LINE_WAIT    0   /* no byte now: the call waits for the next and is made again */
#define MON_CALL_LINE_STOP   (-1) /* stopped by name (mon_request_halt made, reason given) */
#define MON_CALL_LINE_ESCAPE (-2) /* ESCAPE was typed (the user break noted); the reading is over */

/* Reads on from where the last entry stopped (or begins a new line). call names the monitor call
 * in a stop's reason. */
int mon_call_line_read(MonContext* ctx, const char* call, char* out, size_t out_max);

/* True while a line is being read (begun, not finished): the terminal driver leaves typed bytes
 * on the console for the reader, as for MONED (mon_terminal_input.c). */
bool mon_call_line_on(void);

/* Ends a reading that was begun (the program ended while it waited). */
void mon_call_line_cancel(void);

#endif /* MON_CALL_LINE_H */
