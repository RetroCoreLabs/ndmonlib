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

#ifdef __cplusplus
}
#endif

#endif
