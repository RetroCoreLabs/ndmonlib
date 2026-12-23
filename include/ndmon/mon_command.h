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
    MON_COMMAND_ASK = 2,            /* SINTRAN III asks for a parameter: why holds the prompt  */
    MON_COMMAND_CHECK = 3,          /* a password is to be worked out: mon_command_password_work,
                                     * then mon_command_password_done                          */
    MON_COMMAND_START_REENTRANT = 4, /* mon_command_program: the word names a reentrant subsystem;
                                     * mon_command_reentrant_found() says which, the caller starts
                                     * it from the subsystem's segment (why says so too)       */
    MON_COMMAND_END_PROGRAM = 12,   /* through 70B from an ND-100 program: carried out, and the
                                     * calling program ends there (the call does not come back) */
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
 *   - a typed '*' stands for any one letter or digit of the command, never for its '-' (S3CP
 *     ABL1 035457 and CLASS 035434, NDInsight re/command-processor/ITEM2-NAME-COMPARE-COMAB.md;
 *     lane 2 ran L*ST-FILES and LI*-FI as LIST-FILES); a name equal to a command with its '*'
 *     filled in is that command (an exact fit, COMAB);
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
/* The first byte of CREATE-FILE's parameters once NUMBER OF PAGES: has been asked through 70B or 317B
 * (mon_command_ask_params_nd100): "NAME," asked, the answer follows ",". */
#define MON_CREATE_FILE_ASKED '\002'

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

/* The commands below were measured at the @ prompt of SINTRAN III VSX/500 L on lane 2, logged in
 * as LANE2 (nd-lang docs/measurements/sintran-commands-2026-12-02.md). Text goes to the installed
 * console with the line ends SINTRAN III gave. A parameter SINTRAN III asks for gives
 * MON_COMMAND_ASK with why set to its prompt text, exactly as printed ("FILE NAME: "); the front
 * end prints it, reads the answer and calls again with the parameters filled in. A form not
 * measured gives MON_COMMAND_NOT_SUPPORTED with why set and nothing done; the front end says so
 * by name. */

/* LIST-FILES <file name>,<output file>. params is the text after the command name.
 *   ""            ask "FILE NAME: "; then "NAME" (no comma) or "NAME," asks "OUTPUT FILE: ".
 *                 Call again with "NAME,TERMINAL" for an empty answer to OUTPUT FILE: (it
 *                 listed on the terminal, as ,TERMINAL does).
 *   NAME,TERMINAL one line a file that fits, CR LF after each, nothing when none fits:
 *                     FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1
 *                 FILE <object index in decimal>, in that order. NAME is [(USER)][NAME][:TYPE]
 *                 [;1], each part the start of the file's part (empty: any); (USER) may be the
 *                 start of one user name. Another user's files the logged-in user may not read
 *                 are left out (inference, BUGS.md M45).
 *   (NOUSER)...   empty line, NO SUCH USER NAME IN MAIN DIRECTORY.
 *   "NAME",...    empty line, ILLEGAL CHARACTER IN PARAMETER.
 *   ,,            empty line, NO SUCH FILE NAME.
 * Not measured: an output file other than TERMINAL, lower case, other characters. */
int mon_command_list_files(const char* params, char* why, size_t why_max);

/* COPY-FILE <destination>,<source>. "" asks "DESTINATION FILE: ", one parameter asks
 * "SOURCE FILE: ". "NAME" in quotes makes a new file (of the logged-in user); a name without
 * quotes must be a file there, written over. No type is :SYMB on both sides. Done: nothing
 * printed. Refused: an empty line, the name as typed in quotes, the text:
 *   destination: NO SUCH FILE NAME (no quotes, not there), FILE ALREADY EXISTS (quotes, there),
 *                NOT DIRECTORY ACCESS (another user), NO SUCH USER NAME IN MAIN DIRECTORY;
 *   source:      NO SUCH FILE NAME, NOT READ ACCESS, NO SUCH USER NAME IN MAIN DIRECTORY. */
int mon_command_copy_file(const char* params, char* why, size_t why_max);
/* COPY-FILE with both parameters given as the @ prompt read them (S3FS CLPAR: either may be empty, which is the
 * name that every file fits); asks nothing. */
int mon_command_copy_file_given(const char* dest, const char* src, char* why, size_t why_max);

/* A file name on another system (D100(SYSTEM). and the other forms of src/cosmos/mon_fa_client.h)
 * is handed to a hook that the COSMOS file-access client installs (mon_fa_client_set_host); with
 * no hook such a name stops by name. For LIST-FILES name is the file name; for COPY-FILE it is
 * "<destination>,<source>" as typed, one of them remote. BUGS.md M91, M119.
 *
 * Nothing waits for the other system: start begins a job for the served session and returns
 * MON_COMMAND_REMOTE (or MON_COMMAND_NOT_SUPPORTED with why); the command functions above then give
 * MON_COMMAND_REMOTE too, and the host waits on the terminal's own thread and calls
 * mon_command_remote_poll (mon_command_line.h) on the SINTRAN thread until it gives something else.
 * poll: MON_COMMAND_REMOTE while the job runs; at its end the lines through put(put_ctx, line) and
 * MON_COMMAND_DONE, or MON_COMMAND_NOT_SUPPORTED with why; the job is gone afterwards. drop: the
 * session's job, if any, is given up (its window closed, a new line began). */
enum { MON_COMMAND_REMOTE_LIST = 1, MON_COMMAND_REMOTE_COPY = 2 };
enum { MON_COMMAND_REMOTE = 11 }; /* a job on another system's files runs: mon_command_remote_poll */
struct MonSession;
typedef struct MonCommandRemoteFiles {
    int (*start)(int command, const char* name, const char* local_user, char* why, size_t why_max);
    int (*poll)(void (*put)(void* ctx, const char* line), void* put_ctx, char* why, size_t why_max);
    void (*drop)(struct MonSession* session);
} MonCommandRemoteFiles;
/* hook NULL: none (a remote name stops by name). The table is copied. */
void mon_command_set_remote_files(const MonCommandRemoteFiles* hook);

/* WHO-IS-ON: an empty line, then a line for each session on the list (mon_session_add) with a user
 * logged in, in number order, the number in decimal, "===>" on the own line:
 *     ===>      1  SYSTEM
 *              39  LANE2
 * Parameters were not measured. (Batch processes, 670 on lane 2, are not built.) */
int mon_command_who_is_on(const char* params, char* why, size_t why_max);
int mon_command_time_used(const char* params, char* why, size_t why_max);

/* LOGOUT: " 09.36.34     16 DECEMBER   1988", "--EXIT--"; any parameters are passed over. Gives back
 * what the session holds (mon_session_logout); nobody is logged in afterwards (mon_session_set_user
 * NULL). The terminal is free: mon_login_begin is its next step. */
int mon_command_logout(const char* params, char* why, size_t why_max);

/* ENTER at @, with or without a name: an empty line, nothing done. */
int mon_command_enter(const char* params, char* why, size_t why_max);

/* The date line of LOGOUT, DATCL and the log-in header, with its CR LF. */
void mon_command_print_date(void);

/* The same date line with no CR LF: what DATCL through 70B from an ND-100 program printed (nd-lang
 * probe MPBJ case 01, lane 2). */
void mon_command_print_date_no_end(void);

/* A password command on its way. The host holds it, wipes nothing itself: done wipes it. */
typedef struct MonPasswordJob {
    char user[32];
    char old_text[256], new_text[256];
    struct MonPasswordJobValues* values; /* ndmonlib's, freed by done */
} MonPasswordJob;

/* CHANGE-PASSWORD [<old password>[,<new password>]]. old_answer and new_answer: what was typed at
 * the prompts, NULL when not asked. MON_COMMAND_ASK: print why, read a line with no echo, call again
 * with the answer too. MON_COMMAND_CHECK: job is filled in. A password passes leading spaces, ends at
 * a space or a comma, and 140B to 177B become 100B to 137B (LOGIN folds 141B to 175B: what was set
 * with 140B, 176B or 177B in it cannot be typed at a log-in). Not measured, and MON_COMMAND_NOT_SUPPORTED:
 * text after the second parameter, a space in place of the comma, a new password of word 0. */
int mon_command_change_password(const char* params, const char* old_answer, const char* new_answer,
                                MonPasswordJob* job, char* why, size_t why_max);

/* The slow part: is the old one right, and the values of the new one. Any thread; no record. */
void mon_command_password_work(MonPasswordJob* job);

/* Finishes it: stores the new password, prints nothing; or an empty line and WRONG PASSWORD. Wipes
 * the job. MON_COMMAND_DONE, or MON_COMMAND_NOT_SUPPORTED with why (the file could not be written). */
int mon_command_password_done(MonPasswordJob* job, char* why, size_t why_max);

/* CLEAR-PASSWORD <user name>: by SYSTEM: nothing printed; AMBIGUOUS USER NAME, NO SUCH USER NAME IN
 * MAIN DIRECTORY; "" asks "USER NAME: "; PACK-ONE: before the name and lower case are taken. By another
 * user: YOU ARE NOT AUTHORIZED TO DO THIS, with any parameter or none. Not measured: user RT, an
 * empty answer, a shortened name that fits one user. */
int mon_command_clear_password(const char* params, char* why, size_t why_max);

/* A line typed at the @ prompt whose first word is no command, or the text after RECOVER (which
 * answered the same): the first word is a program name. MON_COMMAND_START_PROGRAM: path is the
 * file to load and *args the rest of the line. Found: the own user, then SYSTEM; with no type
 * :PROG (also SYSTEM's :PROG before the own :BPUN; :DOM is not looked at), then NAME:SNX in the
 * same folders and order - a sintranx addition (owner, 2026-12-04), not SINTRAN III's own
 * behaviour, which answers NO SUCH FILE NAME there; with a type, that type. MON_COMMAND_DONE: refused and printed, "NAME" in quotes, then NO SUCH FILE NAME or
 * AMBIGUOUS FILE NAME, CR LF after each and an empty line after. */
int mon_command_program(const char* line, char* path, size_t path_max, const char** args,
                        char* why, size_t why_max);

struct MonReentrant;

/* The subsystem mon_command_program found when it returned MON_COMMAND_START_REENTRANT, on the same
 * thread: its name, start, restart and segment as LIST-REENTRANT lists them. NULL before any. The
 * start sets no register (lane 2, nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md
 * section 5: the subsystem and the :PROG file both started with what the program before left); P is
 * `start`, and the memory is the segment's pages (mon_nd100_reentrant_enter). */
const struct MonReentrant* mon_command_reentrant_found(void);

/* A first word at the @ prompt that fits more than one command: CR LF, AMBIGUOUS COMMAND, CR LF,
 * an empty line (L and LI on lane 2). */
void mon_command_prompt_ambiguous(void);

/* The class of a command (3COMT word 3; column 2 of metadata/sintran_commands.txt as HELP,,,
 * printed it): 0 for every user, 1 marked RT, 2 marked SYSTEM. A name not in the list: 0. */
int mon_command_class(const char* command);

/* The class a user may give (sintranx BUGS S37). Measured on lane 2, 2026-12-04, by behaviour
 * (sintranx src/docs/measurements-command-class-and-case.md section 1 and the slot test in
 * ndmonlib docs/BUGS.md M61): the user's NAME decides, not its slot or a byte of its user entry -
 * on pack copies with renamed user entries, a user named RT in slot 11B passed RT XYZ while the
 * slot-5 user renamed RTX was refused, and a user named SYSTEM in slot 11B passed LIST-SERVERS
 * while the slot-0 user renamed SYSX was refused LIST-SERVERS and RT XYZ. SYSTEM 2, RT 1, every
 * other user 0. The manual says the same (ND-60.128.5, SET-COMMAND-PROTECTION: "RT permits the
 * command for user RT and user SYSTEM"). */
int mon_command_user_class(const char* user);

/* A command above the user's class at the @ prompt: CR LF, PROTECTED COMMAND (error 342B), CR LF,
 * an empty line - the framing of AMBIGUOUS COMMAND (lane 2, third..sixth.corpus). */
void mon_command_prompt_protected(void);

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
