/* mon_mode.h - MODE, SINTRAN III's job of command lines from a file, shared by the shells
 * (nd100x, nd500x, sintranx).
 *
 * A port of the S3CP routines of SINTRAN III VSX/500 L as carved in NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/MODE-BATCH/ (MODE 102555B, GCOM 035567B,
 * TCI 027032B, NWBPA 042452B, JABOR 015772B); mon_mode.c cites the address of each step.
 *
 * The MODE row of the command list (mon_command_line.c) carries out MODE 102555B with mon_mode_enter,
 * mon_mode_set_input and mon_mode_set_output, and answers MON_COMMAND_MODE. The shell then installs
 * mon_mode_console(), takes the lines with mon_mode_next() and carries out each as if typed at the @ prompt, until
 * MON_MODE_END, and calls mon_mode_end(). A question of a command inside a job is answered with mon_mode_question,
 * which reads a command line of the job. A program started from the job reads the next lines of the file through
 * the same console.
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

/* The limit on the MODE stack, in words, 2 a level (M[145444B]): 20 on lane 2, so 11 jobs can be open and the 12th
 * MODE prints MODE STACK OVERFLOW and aborts (vector Q5). */
#define MON_MODE_STACK_LIMIT 20

/* A MODE parameter that is there and empty (AGPAR +0 return): the terminal at the terminal, the job's current file
 * in a job (102631B, 102660B). */
#define MON_MODE_EMPTY (-1)
/* The output parameter TERMINAL: the own terminal in a MODE job (102540B). */
#define MON_MODE_TERMINAL (-2)

/* MODE 102555B-102602B: in a job, MODE STACK OVERFLOW when the stack is full (the job is aborted, 1), else the
 * level being left is saved. 0 go on; 1 aborted; -1 no memory. */
int mon_mode_enter(void);

/* 102631B-102642B: RIFIL := the open input file (it stays open, its level reads it), or MON_MODE_EMPTY. From here a
 * question reads the NEW input (vector Q1). 0; -1 with why set (the file cannot be read). */
int mon_mode_set_input(int file, char* why, size_t why_max);

/* 102660B-102677B: ROFIL := the open output file, MON_MODE_EMPTY or MON_MODE_TERMINAL; the job runs. Writes the
 * empty line a job begins with. */
void mon_mode_set_output(int file);
/* The same for MODE through 70B from an ND-100 program: no empty line is written (lane 2, nd-lang probe MPDA). */
void mon_mode_set_output_from_program(int file);

/* 102705B: the output file did not open: the new input is closed. The caller prints the error and, in a job,
 * aborts (mon_mode_abort). */
void mon_mode_output_failed(void);

/* Takes back a MODE being carried out that ndmonlib stops by name (a form not measured): the saved level comes back
 * and the new input is closed. Not SINTRAN III; nothing is printed. */
void mon_mode_undo(void);

/* True between mon_mode_set_input and mon_mode_set_output. */
bool mon_mode_input_switched(void);

/* True once after mon_mode_question met an answer without @ and aborted the job: the command ends there. */
bool mon_mode_question_aborted(void);

/* MODE in one call: mon_mode_enter, mon_mode_set_input(input_file), mon_mode_set_output(output_file; 0 is the
 * terminal). 0; -1 with why set. */
int mon_mode_begin(int input_file, int output_file, char* why, size_t why_max);

/* The next command line of the job (GCOM 035567B), its echo written: CRs and spaces before it passed over, the first
 * other character must be @ (else ILLEGAL COMMAND and the abort), TAB made a space, small letters capitals. The end
 * of an inner level's file ends that level (NWBPA) and the outer job goes on; MON_MODE_END at the end of the
 * outermost file and after an abort. */
MonModeNext mon_mode_next(char* line, size_t max, char* why, size_t why_max);

/* A question of a command inside a job (the commands that ask there, HELP and MODE; the others ask
 * nothing, mon_command_line.c): the prompt is written, the answer is the job's next command line as
 * mon_mode_next reads it, without its @ ("OUTPUT FILE: @CC P3 END\r\r\n", lane 2). A line without @
 * is ILLEGAL COMMAND and aborts the job (vector Q1): then "" is returned and mon_mode_question_aborted
 * says so. A malloc'd copy; NULL when the job has no whole line left (not measured). */
char* mon_mode_question(const char* prompt);

/* A line for a program the job runs that reads its lines itself (the RT LOADER): the job's next
 * line, echoed as it stands with CR LF (lane 2, run RTL3: "*RELEASE-SEGMENT 2529\r\n" after the
 * loader's prompt; nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md section 4), to the job's
 * output whatever it is (the program's file 1 is RIFIL / ROFIL). The line ends at CR; an LF is left
 * out. 1: a line in `line`; 0: the file has no whole line left (what SINTRAN III does then was not
 * measured); -1: a line longer than `max`, why[] says so. */
int mon_mode_program_line(char* line, size_t max, char* why, size_t why_max);

/* After MON_MODE_END: the outermost job ends with its empty line and its files closed. After MON_MODE_STOP inside an
 * inner level: that level ends (NWBPA) and the outer job goes on. Nothing when no job runs (after an abort). */
void mon_mode_end(void);

/* JABOR: in a job, "\r\n *** BATCH JOB ABORTED ***\r\n" and one CR LF are written, every level ends at once and
 * every file of every level is closed; mon_mode_next then gives MON_MODE_END. Nothing at the terminal. */
void mon_mode_abort(void);

/* ESCAPE inside a job: the restart after an abort (CR LF, every level ended, their files closed) without the
 * BATCH JOB ABORTED text. Nothing when no job runs. */
void mon_mode_escape(void);

/* The number of job levels open: 0 at the terminal, 1 in a MODE given at the terminal. */
int mon_mode_depth(void);

/* Every function here works on the jobs of the session being served (mon_session()): each session
 * has its own, so a job at one terminal does not take the lines or the questions of another. */

/* True while a job runs in the session being served. */
bool mon_mode_running(void);

/* What kind of job runs in the session being served, as B-103 BCHFL holds it: 0 none, 2 a MODE job, 1 a batch
 * job; with its RIFIL and ROFIL: an open file number (a batch job's input: the batch-input file's number), or
 * MON_MODE_JOB_TERMINAL for the own terminal. input and output may be NULL. For 143B ExecutionInfo. */
#define MON_MODE_JOB_TERMINAL 0
int mon_mode_job_files(int* input, int* output);

/* The console of the job (file 1 of its programs): reads RIFIL's next bytes, writes to ROFIL.
 * NULL only when there is no memory for the session's job state. */
ConsoleIO* mon_mode_console(void);

/* The next line of the MODE jobs running, as a shell with a flat loop takes them one at a time (nd100x;
 * nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md step D): the console is the running job's while its line is
 * read; a job inside a job is taken first and the outer one goes on after it ends; a job that stops on a
 * form not measured gets "MODE: not carried out (<why>)" on out and ends. 1 and line: carry it out as
 * typed at the @ (a MODE in it begins a job, taken here next). 0: no job left, and the console is
 * console_after (NULL: left as it is). */
int mon_mode_shell_next(char* line, size_t max, ConsoleIO* console_after, FILE* out);

/**
 * @brief The next background termination command to run on the terminal (MonSystem.term_commands).
 *
 * They wait after a MODE job reached the end of its file with user break and fatal error both enabled, and after a
 * user break with user break enabled (nd-lang docs/measurements/termination-handling-lane2-2026-12-20.md sections 5
 * and 7). A host runs each one as typed at the @ prompt, without printing it. mon_mode_shell_next gives them too.
 *
 * @param line where the command goes.
 * @param max the size of line.
 * @param why the reason when -1.
 * @param why_max the size of why.
 * @return 1 and the command in line; 0 when none waits; -1 when the case was not measured (why says which).
 */
int mon_mode_termination_next(char *line, size_t max, char *why, size_t why_max);

/**
 * @brief Whether a background termination command waits to run (mon_mode_termination_next).
 * @return true when one waits.
 */
bool mon_mode_termination_waiting(void);

/**
 * @brief Make the background termination commands wait after a user break, when user break is enabled.
 */
void mon_mode_termination_user_break(void);

/* A batch job (B-103 = 1; mon_batch.h runs it): the batch-input file's bytes from `pos` (after the @ENTER line) are
 * the job's lines, read as a MODE job's are; two ESC end the job. input_file is the batch-input file's number, open
 * while the job runs (143B gives it as the job's input: nd-lang execution-info-kinds-lane2-2026-12-19.md). The
 * bytes and the two open files stay the caller's: nothing here frees or closes them. -1 when a job runs already, no
 * memory, or no input or output file. */
int mon_mode_begin_batch(uint8_t* text, size_t len, size_t pos, int input_file, int output_file);

/* Where the batch job's reading has got to in its batch-input file (after its two ESC when it ended there). */
size_t mon_mode_batch_pos(void);

/* True when the batch job ended at two ESC (not at the end of the file, nor by an abort). */
bool mon_mode_batch_esc_end(void);

/* True while a batch job (B-103 = 1) runs in the session being served. */
bool mon_mode_in_batch(void);

/* ILLEGAL COMMAND in a job: the text, then the abort (066755B, then JABOR). Nothing at the terminal. */
void mon_mode_illegal_command(void);

/* After the batch job's end: the batch-input bytes and the output file are no longer the job's. */
void mon_mode_batch_forget(void);

/* The session is gone (mon_session_end): its jobs end with it, their memory freed. Their files are
 * closed with the session's files. */
struct MonSession;
void mon_mode_session_gone(struct MonSession* s);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_MODE_H */
