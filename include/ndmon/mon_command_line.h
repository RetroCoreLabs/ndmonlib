/*
 * mon_command_line.h - one command line at the @ prompt, for every shell: the lookup, the cut
 * into parameters, the questions and the list of commands ndmonlib carries out.
 *
 * Measured at the @ prompt of SINTRAN III VSX/500 L on lane 2 (nd-lang
 * docs/measurements/sintran-command-lines-2026-12-02.md). A form not measured gives
 * MON_COMMAND_NOT_SUPPORTED with why set and nothing done; the host says so by name.
 *
 * Use, on the thread that owns the SINTRAN state, the session served and its console set:
 *
 *     r = mon_command_begin(line, own, own_count, &step);
 *     while (r == MON_COMMAND_ASK || r == MON_COMMAND_CHECK) {
 *         if (r == MON_COMMAND_CHECK) {                 (a password: slow, any thread)
 *             mon_command_password_work(step.job);
 *             r = mon_command_answer(NULL, &step);
 *         } else {
 *             print step.prompt; read a line, not echoed when step.secret;
 *             r = mon_command_answer(the line, &step);  (mon_command_cancel when there is none)
 *         }
 *     }
 *     while (r == MON_COMMAND_WAIT) {                   (HOLD, a TERMINAL-STATUS interval: wait on the host clock)
 *         wait step.wait_ms, watching the terminal for ESCAPE;
 *         r = mon_command_wait_end(escaped, &step);
 *     }
 *     while (r == MON_COMMAND_REMOTE) {                 (another system's files: a job runs)
 *         wait on this terminal's own thread, never on the SINTRAN thread;
 *         r = mon_command_remote_poll(&step);
 *     }
 *
 * Nothing waits inside. The question that is open belongs to the session.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_COMMAND_LINE_H
#define NDMON_MON_COMMAND_LINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>   /* FILE (mon_command_line) */
#include "mon_command.h"
#include "mon_file_table.h" /* ConsoleIO (mon_command_line) */

#ifdef __cplusplus
extern "C" {
#endif

/* Results besides those of mon_command.h. */
enum {
    MON_COMMAND_HOST = 4,   /* one of the host's own commands: own_index, params               */
    MON_COMMAND_NO_ROW = 5, /* a SINTRAN III command the list does not hold: command, params;
                             * the host carries it out or says by name that it does not        */
    MON_COMMAND_EMPTY = 6,  /* a line with no name on it: nothing done                         */
    MON_COMMAND_MODE = 7,   /* MODE: a job has begun (mon_mode.h): the host runs its lines      */
    MON_COMMAND_RT_LOADER = 8, /* RT-LOADER: the loader has begun (mon_rt_loader.h): the host
                                * gives it each line until it exits or stops            */
    MON_COMMAND_WAIT = 9,   /* HOLD: the host waits step->wait_ms on its clock, ends the wait
                             * early at an ESCAPE typed on the terminal, then calls
                             * mon_command_wait_end                                         */
    MON_COMMAND_BINARY = 10, /* LOAD-BINARY, PLACE-BINARY, GOTO-USER: the host does what
                              * mon_command_binary() gives, in the terminal's ND-100 memory  */
};

/* What LOAD-BINARY, PLACE-BINARY and GOTO-USER leave for the host (mon_command_binary). S3CP's
 * code: 071001B LOAD, 071003B PLACE, 070541B GOTO-USER (NDInsight L07 carve, 003-S3CP.dis);
 * nd-lang docs/measurements/load-place-goto-2026-12-10.md. */
typedef struct MonBinary {
    bool      place;        /* words[0..count-1] are to be written from address on              */
    uint16_t  address;      /* the block's first address                                        */
    uint32_t  count;        /* words in the block                                               */
    uint16_t* words;        /* owned by ndmonlib, valid until the next command                  */
    bool      start;        /* start the program at start_address (LOAD-BINARY with a right
                             * checksum, GOTO-USER) after placing the words, if any                */
    uint16_t  start_address;
} MonBinary;

/* The last MON_COMMAND_BINARY's work, or NULL. */
const MonBinary* mon_command_binary(void);

/* A :BPUN file the host starts from the @ prompt (mon_command_program gave MON_COMMAND_START_PROGRAM
 * with a .BPUN host path): read exactly as LOAD-BINARY reads it - the preamble's numbers up to
 * 125001B and the start after it, the block after '!', the checksum; the action word after the
 * checksum is never read (S3CP 071001B-071106B). SINTRAN III starts a :BPUN only that way (lane 2:
 * a bare name never finds a :BPUN; nd-lang docs/measurements/bpun-start-s98-2026-12-13.md). Prints
 * what LOAD-BINARY prints: nothing, CHECKSUM ERROR, or END OF FILE framed. MON_COMMAND_BINARY with
 * mon_command_binary() set, MON_COMMAND_DONE (refused, printed) or MON_COMMAND_NOT_SUPPORTED (why). */
int mon_command_load_binary_path(const char* host_path, char* why, size_t why_max);


/* Where a command line comes from. A form measured at one door is not measured at another. */
enum {
    MON_DOOR_PROMPT = 1,    /* the @ prompt                             */
    MON_DOOR_70B_ND500 = 2, /* MON 70B CallCommand, an ND-500 program   */
    MON_DOOR_70B_ND100 = 4, /* MON 70B CallCommand, an ND-100 program   */
    MON_DOOR_317B = 8,      /* MON 317B ExecuteCommand, an ND-500 program */
};

typedef struct MonCommandStep {
    const char* command;    /* the full name of the SINTRAN III command found, or NULL */
    const char* params;     /* HOST, NO_ROW, NO_SUCH: the text after the name, in the line given */
    size_t own_index;       /* HOST: the index in the host's list */
    const char* prompt;     /* ASK: the text SINTRAN III prints ("FILE NAME: ") */
    bool secret;            /* ASK: the answer is not echoed */
    MonPasswordJob* job;    /* CHECK */
    char why[300];          /* NOT_SUPPORTED */
    long long wait_ms;      /* WAIT: how long, in milliseconds */
} MonCommandStep;

/* Begins a line; a question left open is dropped. own: the host's own commands (full names in
 * capitals), looked at only when the name fits no SINTRAN III command, with the same rule. Lower
 * case is taken as capitals. Returns
 *   MON_COMMAND_DONE           carried out, or refused and the text printed (AMBIGUOUS COMMAND too)
 *   MON_COMMAND_ASK            ask step->prompt, then mon_command_answer
 *   MON_COMMAND_CHECK          mon_command_password_work(step->job), then mon_command_answer(NULL)
 *   MON_COMMAND_NOT_SUPPORTED  a form not measured: step->why
 *   MON_COMMAND_HOST, MON_COMMAND_NO_ROW, MON_COMMAND_EMPTY
 *   MON_COMMAND_NO_SUCH        no command: the first word may be a program (mon_command_program,
 *                              or the host's own starter)
 *   MON_COMMAND_AMBIGUOUS      the name fits several of the host's own commands; nothing printed. */
int mon_command_begin(const char* line, const char* const* own, size_t own_count,
                      MonCommandStep* step);

/* The answer to the question asked: DONE, ASK, CHECK or NOT_SUPPORTED. An answer is cut like the
 * line itself, so it may hold more than one parameter ("ABC,TERMINAL" at FILE NAME:). */
int mon_command_answer(const char* answer, MonCommandStep* step);

/* A host's question to its user: print prompt (and the answer as it is typed, unless secret), return the
 * line in memory from malloc (mon_command_line wipes and frees it), or NULL when no line can come. */
typedef char* (*MonCommandAsk)(const char* prompt, bool secret, void* ctx);

/*
 * One typed line carried out as a host's shell does it (nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md
 * step D; the loop nd100x's and nd500x's shells each had): mon_command_begin with the host's own commands,
 * each password worked out, each question asked - in a MODE job the job's next line answers it
 * (mon_mode_question writes the prompt and the echo), else ask(prompt, secret, ctx). While the command runs
 * the console is the MODE job's, or console; the console before is put back between questions and at the
 * end. When no answer comes the question is dropped (mon_command_cancel), step->command is NULL and the
 * result is MON_COMMAND_DONE; in a MODE job out gets "<command>: not carried out (the MODE file ended
 * before the answer; not measured)". out is flushed before each question and at the end. Returns the last
 * step's result, as mon_command_begin and mon_command_answer give them.
 */
int mon_command_line(const char* line, const char* const* own, size_t own_count, ConsoleIO* console,
                     MonCommandAsk ask, void* ctx, FILE* out, MonCommandStep* step);

/* The end of a MON_COMMAND_WAIT: escaped is true when an ESCAPE typed on the terminal ended the
 * wait before its time. Prints what SINTRAN III prints after the wait and returns MON_COMMAND_DONE,
 * or MON_COMMAND_NOT_SUPPORTED with step->why for an end that was not measured, or MON_COMMAND_WAIT
 * again with a new step->wait_ms: TERMINAL-STATUS with an interval lists again at each wait's end
 * until an ESCAPE. The host loops while it gets MON_COMMAND_WAIT; a host that checks only once
 * stops after the first list. */
int mon_command_wait_end(bool escaped, MonCommandStep* step);

/* The wait, in milliseconds, of the last door function that answered MON_COMMAND_WAIT (HOLD through 70B
 * from an ND-100 program: mon_command_line_nd100 then makes the program wait in the call). */
long long mon_command_hold_wait_ms(void);

/* MON_COMMAND_REMOTE (mon_command.h): LIST-FILES or COPY-FILE with a name on another system has
 * begun a job, and nothing waited for the other system. The host waits on the terminal's own
 * thread, never on the thread that owns the SINTRAN state (every other terminal's calls run there
 * meanwhile), and calls this on that thread, the session served, until it gives something other
 * than MON_COMMAND_REMOTE: then the lines are printed (or written to the output file) and it is
 * MON_COMMAND_DONE, or MON_COMMAND_NOT_SUPPORTED with step->why. mon_command_cancel gives the job
 * up (the window closed). BUGS.md M119. */
int mon_command_remote_poll(MonCommandStep* step);

/* Drops the question open in the served session, if any, and wipes what was typed. */
void mon_command_cancel(void);

/* 0, or the index + 1 of the first of the host's own commands that is, or fits, a SINTRAN III
 * command and so could never be reached. For the host's tests. */
size_t mon_command_own_clash(const char* const* own, size_t own_count);

/* The commands of the list, for the tests: the name of row `index` and its doors, or NULL. */
const char* mon_command_row_at(size_t index, unsigned* doors);

/* What carries a command out for a program at one door (MON_DOOR_70B_... or MON_DOOR_317B), given
 * the text after its name; NULL when the list has none there. */
typedef int (*MonCommandFn)(const char* params, char* why, size_t why_max);
MonCommandFn mon_command_at_door(const char* command, unsigned door);

/* An empty answer (only RETURN) to the question a command asked through 70B from an ND-100 program
 * (mon_command.c command_ask). MON_COMMAND_DONE when the command was carried out with it, as lane 2
 * gave; MON_COMMAND_NOT_SUPPORTED, why set, for a command whose empty answer was not measured. */
int mon_command_empty_answer_nd100(const char* command, char* why, size_t why_max);

/* 1 when an empty answer (only RETURN) to command's question through 70B is one more parameter, added to the
 * others and the command called again, as any answer is: DELETE-USERS-FILES, where RETURN alone kept the file
 * asked about and the next was asked (nd-lang probe MPCC2, docs/measurements/lane-b-round10-2026-12-14.md). */
int mon_command_empty_answer_is_parameter_nd100(const char* command);

/* The parameters kept for command's questions through 70B, from the parameters given on the line: the answers
 * typed are added after them, each after a comma. DELETE-USERS-FILES given only a file name (no manual-check
 * field) keeps the name and an empty field, so its first answer is not read as the line's manual check (nd-lang
 * probe MPEC, docs/measurements/lane-b-round12-2026-12-14.md section 3). Every other command: as given. */
void mon_command_ask_params_nd100(const char* command, const char* given, char* out, size_t out_max);

/* 1 when command is HOLD and params (the parameters given so far) are one decimal count from 1 to 32767:
 * an empty answer to TIME UNIT: then gives the command body's 104B unit 0 (nd-lang probe MPAW). */
int mon_command_hold_empty_unit_nd100(const char* command, const char* params);

/* RENAME-FILE's work, also MON 232B RenameFile's: old the file's name as typed, new_name the new name and
 * type ("X:DATA", ":SYMB" keeps the name, "" renames nothing). 0 when done; a SINTRAN error number
 * (decimal, MON_ERR_*) with *name_refused true when the new name or a quote before the old one was refused
 * before the old file was looked at (021B, 044B and what mon_check_sintran_name gives), false for the
 * answers of mon_file_rename (056B, 105B, 076B, ...); or MON_FILE_DELETE_STOP with why set for what was not
 * measured. */
int mon_command_rename_file(const char* old, const char* new_name, bool* name_refused, char* why,
                            size_t why_max);

#ifdef __cplusplus
}
#endif

#endif
