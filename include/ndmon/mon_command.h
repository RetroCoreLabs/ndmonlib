/*
 * mon_command.h - the SINTRAN III commands ndmonlib can carry out itself, as SINTRAN III
 * carries them out, for MON 70B CallCommand and for a frontend's own command line.
 *
 * Only what was measured under SINTRAN III is here (lane 2: SINTRAN III VSX/500 L on the
 * nd100x emulator with its emulated ND-5000; nd-lang docs/measurements/
 * moncalls-m10-2026-11-30.md, probes MC41 to MC44). A form that was not measured is not
 * guessed: the functions say so and the caller stops by name.
 */
#ifndef NDMON_MON_COMMAND_H
#define NDMON_MON_COMMAND_H

#include <stddef.h>
#include "mon_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Result of mon_command_run and mon_command_create_file. */
enum {
    MON_COMMAND_DONE = 0,           /* carried out as SINTRAN III does; any message is printed */
    MON_COMMAND_NOT_SUPPORTED = -1, /* a command, or a form of it, that was not measured     */
    MON_COMMAND_NO_SUCH = -2,       /* the name is no SINTRAN III command and no shortened
                                     * form of one; nothing was done and nothing printed      */
    MON_COMMAND_AMBIGUOUS = -3,     /* the shortened name fits more than one command; nothing
                                     * was done and nothing printed                           */
    MON_COMMAND_START_PROGRAM = 1,  /* 317B: a program is started in the caller's place       */
};

/* A list of commands, in order. nd500 = 0: every SINTRAN III command as HELP,,, listed them
 * (metadata/sintran_commands.txt, measured 2026-11-30 on SINTRAN III VSX/500 L; nd-lang
 * docs/measurements/sintran-commands-2026-11-30.md), 252. nd500 = 1: the 29 an ND-500
 * program may give with 70B (the manual, ND-860228.2 EN page 99). Returns the count. */
size_t mon_command_names(int nd500, const char* const** names);

/* Finds the command a name stands for in one of the two lists, the way SINTRAN III matched it
 * (measured 2026-11-30 at the console of the ND-100 and through 70B from both CPUs, nd-lang
 * tests/moncall M70 cases 05 to 12):
 *   - the name and each command are split into parts at '-';
 *   - a name equal to a command is that command, even when it is also the start of others
 *     (at the console COPY ran COPY, not AMBIGUOUS COMMAND, though COPY-FILE and COPY-DEVICE
 *     are there too; measured at the console only, not through 70B);
 *   - otherwise a command fits when the name has no more parts than the command and each part
 *     of the name is the start of the same part of the command: W-I-O and WHO fit WHO-IS-ON,
 *     CR-FIL fits CREATE-FILE; CREATE-FILES (a longer part) and CRE-FI-X (one part more) fit
 *     nothing;
 *   - one command fits: that one; none: MON_COMMAND_NO_SUCH; more: MON_COMMAND_AMBIGUOUS.
 * The ND-500 list is searched for an ND-500 program: there CRE is CREATE-FILE (case 08).
 * What SINTRAN III answered, through 70B:
 *   ND-500 program: no fit and more than one fit both gave the error return 174B (cases 05,
 *                   06, 09 to 12);
 *   ND-100 program: more than one fit printed an empty line and AMBIGUOUS COMMAND, normal
 *                   return (06, 08, 12); no fit ran the word as a program: "NAME" and
 *                   NO SUCH FILE NAME, normal return (05, 09, 10, 11).
 * `name` is `len` characters, not ended by NUL. On 0 (found) *command is the full name. */
int mon_command_find(int nd500, const char* name, size_t len, const char** command);

/* Runs one SINTRAN III command line as an ND-500 program's 70B CallCommand does (the text
 * without the closing apostrophe): the name is looked up in the ND-500 list with
 * mon_command_find. Only CREATE-FILE is carried out; every other command gives
 * MON_COMMAND_NOT_SUPPORTED. Messages go to the installed console
 * (mon_file_table_get_console) with the line ends SINTRAN III gave. On any result other than
 * MON_COMMAND_DONE nothing was done and nothing printed, and `why` (when not NULL) says why;
 * 70B gives 174B for MON_COMMAND_NO_SUCH and MON_COMMAND_AMBIGUOUS. */
int mon_command_run(const char* line, char* why, size_t why_max);

/* CREATE-FILE with its parameter text (what follows the command name), as SINTRAN III
 * answered it (probes MC41, MC42, MC44, lane 2):
 *   NAME[:TYPE],PAGES  - makes the file, prints nothing. TYPE defaults to DATA. PAGES 0 is
 *                        an indexed file, more is a contiguous file of that many pages; both
 *                        hold 0 bytes. A host file has no pages, so the host file is empty
 *                        either way (the page count is not kept).
 *   the file is there  - prints FILE ALREADY EXISTS, changes nothing.
 *   "NAME..."          - prints ILLEGAL CHARACTER IN PARAMETER, makes nothing.
 *   PAGES not digits   - prints NOT DECIMAL NUMBER, makes nothing.
 * Every other form (a user in brackets, a missing or extra parameter, lower case, other
 * characters in the name) was not measured and gives MON_COMMAND_NOT_SUPPORTED.
 * None of these answers is an error return of 70B, and the program goes on. */
int mon_command_create_file(const char* params, char* why, size_t why_max);

/* DELETE-FILE <file name> from 70B: the file layer's delete routine (mon_file_delete, the one
 * 54B uses), and SINTRAN III's text printed for each refusal, after an empty line, with no
 * error return (nd-lang tests/moncall M70 cases 13 to 28). What was not measured gives
 * MON_COMMAND_NOT_SUPPORTED with why set. */
int mon_command_delete_file(const char* params, char* why, size_t why_max);

/* TERMINAL-MODE <capital letters>,<delay after CR>,<stop on full page> (the order SINTRAN III
 * VSX/500 L asked the three questions in at the @ prompt; ND-60.050.06 section 3.3.12). params
 * is the text after the command name. An empty answer changes nothing; N or NO asks for no
 * conversion, no delay and no stop, which is what ndmonlib's terminal does: MON_COMMAND_DONE,
 * nothing printed, as SINTRAN III did for TERMINAL-MODE,,N,N,, through 317B from an ND-500
 * program and at the prompt, and for TERMINAL-MODE,,,,,,, at the prompt (nd-lang
 * docs/measurements/moncall-317b-terminal-mode-2026-12-01.md). Any other answer, text after the
 * third, or no answers at all: MON_COMMAND_NOT_SUPPORTED with why set. */
int mon_command_terminal_mode(const char* params, char* why, size_t why_max);

/* The command a 70B line names, looked up in the ND-500 list as mon_command_run does (the
 * name is the first word, up to a space or a comma). Returns 0, MON_COMMAND_NO_SUCH or
 * MON_COMMAND_AMBIGUOUS; on 0 *command is the full name, otherwise NULL. */
int mon_command_match(const char* line, const char** command);

/* One 317B ExecuteCommand line from an ND-500 program, as SINTRAN III VSX/500 L answered it
 * (lane 2, nd-lang docs/measurements/moncall-317b-2026-11-30.md, probes Q31A to Q31O):
 *   - the first word is a SINTRAN III command (all-commands list): TERMINAL-MODE is carried
 *     out by mon_command_terminal_mode; every other command gives MON_COMMAND_NOT_SUPPORTED
 *     (SINTRAN III carried out WHO-IS-ON with the normal return; ndmonlib does not);
 *   - the first word shortens one :DOM of user SYSTEM and is not its full name:
 *     MON_COMMAND_START_PROGRAM, dom_path is that file and *args the rest of the line.
 *     SINTRAN III started that program with the rest of the line as its command buffer and
 *     did NOT go back to the caller: when the started program ended, the terminal was at "@";
 *   - every other name measured: prints "" and AMBIGUOUS FILE NAME (CR LF after each) and
 *     returns MON_COMMAND_DONE; the caller goes on after the normal return;
 *   - forms not measured (a name that fits several commands or several SYSTEM :DOM files,
 *     an empty line): MON_COMMAND_NOT_SUPPORTED with why set. */
int mon_command_execute_317(const char* line, char* dom_path, size_t dom_path_max,
                            const char** args, char* why, size_t why_max);

/* One 70B or 317B line from an ND-100 program, as SINTRAN III VSX/500 L answered it (lane 2,
 * nd-lang probes MONPU, NQA to NQD, and tests/moncall M70 on the ND-100):
 *   - the first word is a SINTRAN III command: carried out by the frontend's command runner
 *     (mon_set_call_command, 70B only; CREATE-FILE and DELETE-FILE were measured from the
 *     ND-100), else the program stops by name (WHO-IS-ON printed the user list on lane 2);
 *   - a name that fits several commands: stops by name (SINTRAN printed AMBIGUOUS COMMAND;
 *     the exact bytes were not kept);
 *   - else a program name: the frontend's starter (mon_set_start_program) starts it once the
 *     caller has ended, with the rest of the line as its device 0 (MONPU 03: PMONPV got
 *     " A1,B2  -X" CR, the two spaces kept), and the caller does not come back (MONPU 03,
 *     NQB, NQD); when no program has that name: "NAME" and NO SUCH FILE NAME, CR LF after
 *     each, and the normal return (MONPU 01, NQA, M70 cases 04 and 10 to 12).
 * Every return was at P+1. A afterwards held 26B (no such name) and 34B (WHO-IS-ON) on lane 2;
 * what those are is not known, so A is left as loaded. Returns MON_SUCCESS (the caller goes
 * on, or has ended with ctx->program_ended set) or MON_ERROR (stopped by name). */
MonResult mon_command_line_nd100(MonContext* ctx, const char* line, int allow_commands,
                                 const char* call);

/* What 70B did with a command. */
enum {
    MON_COMMAND_ACT_DONE = 0,    /* carried out                                  */
    MON_COMMAND_ACT_REFUSED = 1, /* error return 174B (no match, or ambiguous)    */
    MON_COMMAND_ACT_STOPPED = 2, /* the program was stopped by name               */
};

/* Records one 70B call: the text as given, the result of mon_command_match (match,
 * command), what was done and why (may be NULL). Prints one line,
 *     MON 70B COMMND: '<text>' -> <command> | <name> (no match) | <name> (ambiguous): <what>[ (<why>)]
 * always for refused and stopped, at MON_LOG_INFO for carried out; and counts the call for
 * mon_command_summary. */
void mon_command_record(const char* text, int match, const char* command, int action,
                        const char* why);

/* The same record for MON 317B ExecuteCommand: the line starts "MON 317B UECOM:", and the
 * summary groups by "317B <first word>". */
void mon_command_record_317(const char* text, int action, const char* why);

/* Prints, always, a count of each command and what was done with it since the start of
 * the run (or the last mon_command_record_reset); prints nothing when there was no 70B call.
 * The front ends call it at the end of a run. */
void mon_command_summary(void);

/* For tests: the number of distinct (command, what was done) pairs, and pair `index`. */
size_t mon_command_record_get(size_t index, const char** asked, const char** action,
                              unsigned* count);
void mon_command_record_reset(void);

#ifdef __cplusplus
}
#endif

#endif
