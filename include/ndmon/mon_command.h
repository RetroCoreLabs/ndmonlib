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
};

/* Runs one SINTRAN III command line (the text of a 70B CallCommand, without the closing
 * apostrophe). Today only CREATE-FILE (written in full or as CRE-FI, the two forms measured).
 * Messages go to the installed console (mon_file_table_get_console) with the line ends
 * SINTRAN III gave. On MON_COMMAND_NOT_SUPPORTED nothing was done and nothing printed, and
 * `why` (when not NULL) says what was not measured. */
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
