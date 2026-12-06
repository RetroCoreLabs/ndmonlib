/* mon_mode.h - MODE, SINTRAN III's batch job of command lines from a file, shared by the shells
 * (nd100x, nd500x, sintranx).
 *
 * The MODE row of the command list (mon_command_line.c) asks INPUT FILE: and OUTPUT FILE:, opens
 * both and answers MON_COMMAND_MODE. The shell then installs mon_mode_console(), takes the lines
 * with mon_mode_next() and carries out each as if typed at the @ prompt, until MON_MODE_END, and
 * calls mon_mode_end(). ndmonlib writes the echo of every line, the texts of the job (ILLEGAL
 * COMMAND, *** BATCH JOB ABORTED ***) and everything written to the job's console to the
 * terminal or to the output file. A program started from the job reads the next lines of the
 * file through the same console. A question of a command inside a job is not asked: its answer
 * is empty (mon_mode_running()).
 *
 * Measured on lane 2, SINTRAN III VSX/500 L (nd-lang docs/measurements/
 * sintran-command-lines-2026-12-02.md section 3).
 */
#ifndef NDMON_MON_MODE_H
#define NDMON_MON_MODE_H

#include <stdbool.h>
#include <stddef.h>
#include "mon_file_table.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MonModeNext {
    MON_MODE_RUN = 0,   /* line holds a command line (after the @): carry it out          */
    MON_MODE_END = 1,   /* the job has ended (end of the file, or aborted): mon_mode_end() */
    MON_MODE_STOP = 2   /* a form that was not measured: why says which; mon_mode_end()   */
} MonModeNext;

/* The deepest nesting carried out; SINTRAN III's limit was not measured, a deeper MODE stops by
 * name. */
#define MON_MODE_DEPTH_MAX 10

/* Begins a job on the open input file (read whole, then closed) with its output to output_file
 * (0: the terminal, that is the console installed now, or the terminal of the job around it).
 * Writes the empty line a job begins with. 0; -1 with why set (the file cannot be read, too deep). */
int mon_mode_begin(int input_file, int output_file, char* why, size_t why_max);

/* The next command line of the innermost job, its echo written. */
MonModeNext mon_mode_next(char* line, size_t max, char* why, size_t why_max);

/* A question of a command inside a job (the commands that ask there, HELP and MODE; the others ask
 * nothing, mon_command_line.c): the prompt is written, the job's next line is the answer, echoed
 * as it stands with its CR and CR LF ("OUTPUT FILE: @CC P3 END\r\r\n", lane 2). A malloc'd copy;
 * NULL when the file has no whole line left (not measured). */
char* mon_mode_question(const char* prompt);

/* A line for a program the job runs that reads its lines itself (the RT LOADER): the job's next
 * line, echoed as it stands with CR LF (lane 2, run RTL3: "*RELEASE-SEGMENT 2529\r\n" after the
 * loader's prompt; nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md section 4). The line
 * ends at CR; an LF is left out. 1: a line in `line`; 0: the file has no whole line left (what
 * SINTRAN III does then was not measured); -1: not measured, why[] says what (a job that writes to
 * an output file, a line longer than `max`). */
int mon_mode_program_line(char* line, size_t max, char* why, size_t why_max);

/* Ends the innermost job: writes the empty line it ends with, writes and closes the output file. */
void mon_mode_end(void);

/* Ends every job that is running: " *** BATCH JOB ABORTED ***" is written, and mon_mode_next
 * then gives MON_MODE_END at every level. */
void mon_mode_abort(void);

/* Every function here works on the jobs of the session being served (mon_session()): each session
 * has its own, so a job at one terminal does not take the lines or the questions of another. */

/* True while a job runs in the session being served. */
bool mon_mode_running(void);

/* The console of the innermost job: reads the file's next bytes, writes to the job's output.
 * NULL only when there is no memory for the session's job state. */
ConsoleIO* mon_mode_console(void);

/* The session is gone (mon_session_end): its jobs end with it, their memory freed. Their output
 * files are closed with the session's files; output not yet written is dropped. */
struct MonSession;
void mon_mode_session_gone(struct MonSession* s);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_MODE_H */
