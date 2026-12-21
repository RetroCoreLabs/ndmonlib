/*
 * mon_batch.h - SINTRAN III's batch processes, its initial commands and its error device, as the
 * commands BATCH, LIST-INITIAL-COMMANDS, SET-ERROR-DEVICE and GET-ERROR-DEVICE see them. The state is
 * part of MonSystem (mon_session.h). Measured on lane 2 (SINTRAN III VSX/500 L): nd-lang
 * docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_BATCH_H
#define NDMON_MON_BATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The batch processes LIST-BATCH-PROCESS lists on lane 2: 1 to 5. */
#define MON_BATCH_MAX 5
/* The initial commands kept, and the length of one. */
#define MON_INITIAL_MAX 32
#define MON_INITIAL_LEN 120

/* BATCH: starts the lowest batch process not running; its number, or 0 and *why when that is a case
 * not measured. The process has a session of its own on WHO-IS-ON (lane 2: process 1 is "670 SYSTEM",
 * with no job). */
unsigned mon_batch_start(char* why, size_t why_max);

/* Is batch process n (1..MON_BATCH_MAX) running? */
bool mon_batch_running(unsigned n);

/* ABORT-BATCH n: batch process n stops and leaves WHO-IS-ON. 0, or -1 when it was not running
 * (lane 2 printed BATCH PROCESS PASSIVE). A process with a job running is not modelled: ndmonlib's
 * batch processes have no jobs, they are IDLE (LIST-BATCH-PROCESS). */
int mon_batch_abort(unsigned n);

/* ---- The batch queue and the batch job (nd-lang docs/measurements/batch-jobs-2026-12-09.md, lane 2) ----
 *
 * APPEND-BATCH puts a job on the queue of a running batch process; the process runs its queue one entry at a
 * time, as a hidden session of its own with no terminal. The host gives that session (mon_batch_bind) and runs
 * each job on it: mon_batch_job_begin, then the job's lines as a MODE job's (mon_mode_next, each line carried out
 * as at the @ prompt, a program reading its file 1 from the job), then mon_batch_job_end. Every call here is made
 * on the SINTRAN thread. */

/* The queue entries a process keeps here. How many SINTRAN III keeps ("BATCH QUEUE FULL") is not measured: one
 * more stops by name. */
#define MON_BATCH_QUEUE_MAX 8
#define MON_BATCH_NAME_MAX 80

/* The host is told that batch process n has a job to run (APPEND-BATCH). Called on the SINTRAN thread inside the
 * command: it may only wake the host's batch session. */
typedef void (*MonBatchReady)(unsigned n, void* ctx);
void mon_batch_set_ready(MonBatchReady fn, void* ctx);

/* APPEND-BATCH: the entry at the end of process n's queue: `input` as LIST-BATCH-QUEUE shows it
 * ("(SYSTEM)BJ2:BATC"), `output` as typed ("BO2:SYMB"). 0; -1 and *why when the queue is full (not measured). */
int mon_batch_append(unsigned n, const char* input, const char* output, char* why, size_t why_max);

/* The waiting entries of process n (the job running is not one of them, lane 2). */
size_t mon_batch_queue_count(unsigned n);
const char* mon_batch_queue_input(unsigned n, size_t i);
const char* mon_batch_queue_output(unsigned n, size_t i);

/* True while process n runs a job (LIST-BATCH-PROCESS: "ACTIVE, USER name LOGGED IN"); *user its @ENTER user. */
bool mon_batch_active(unsigned n, const char** user);

struct MonSession;
/* The host's hidden session for process n: from now on it is the process on WHO-IS-ON (670 for process 1), in
 * place of the record BATCH made. -1 when process n is not running. */
int mon_batch_bind(unsigned n, struct MonSession* s);

/* The host's session leaves process n (it is ending): the record BATCH made stands for the process again. */
void mon_batch_unbind(unsigned n);

/* The next job of process n, in the bound session being served: the next entry of the queue (or the next @ENTER
 * after two ESC in the file of the job before), its @ENTER checked, the batch heading written to the output file,
 * and the job begun (mon_mode_begin_batch). 1: a job runs; 0: nothing to run; -1: a case not built or not measured,
 * *why says which (the entry is taken off the queue and nothing is written). */
int mon_batch_job_begin(unsigned n, char* why, size_t why_max);

/* After the job's last line (mon_mode_next gave MON_MODE_END, also after an abort): the end of the job
 * (mon_mode_end), "BATCH USER LOGGED OUT AT", the times and the form feed written, the output file closed. 0; -1 and
 * *why when a part was not written because it is not measured (the job is ended all the same). */
int mon_batch_job_end(unsigned n, char* why, size_t why_max);

/* The initial commands, in the order given (INITIAL-COMMAND / the host's start-up list). The host
 * sets the list before the system starts; 0 or -1 and *why when the list is full or a line too long. */
void mon_initial_commands_clear(void);

/**
 * @brief Tell ndmonlib that the host is carrying out the initial commands (true) or has finished (false).
 *
 * A BATCH among them starts a process whose TERMINAL-STATUS row shows OUT OF, as the boot's does on lane 2
 * (nd-lang test-system-layout-2026-12-13.md rounds 29 to 35, TSB4); a typed BATCH's does not (TSB5 to TSB8).
 * @param on true from the first initial command to the last.
 */
void mon_initial_commands_set_running(bool on);

struct MonSession;
/**
 * @brief The batch process a session stands for.
 * @param s a session from the session list.
 * @return 1..MON_BATCH_MAX when s is a running batch process's record or its bound session, else 0.
 */
unsigned mon_batch_of_session(const struct MonSession *s);

/**
 * @brief OUT OF of batch process n as TERMINAL-STATUS prints it (TERMS 115147B-115161B, L07 S3CP): the
 * process's INLOG word tested; when it is not 0, the whole minutes since its TIMON (RDIV truncates).
 * @param n the process, 1..MON_BATCH_MAX.
 * @param minutes out: the minutes, 0 on a pinned clock; set only when 1 is returned.
 * @return 1: INLOG not 0, *minutes set; 0: INLOG 0 (the row ends after OUT OF 0).
 */
int mon_batch_out_of(unsigned n, uint32_t *minutes);
int mon_initial_commands_add(const char* line, char* why, size_t why_max);
size_t mon_initial_commands_count(void);
const char* mon_initial_commands_at(size_t i);

/* SET-ERROR-DEVICE / GET-ERROR-DEVICE: the logical device number of the error device; false when it
 * has not been set (what SINTRAN has then is not measured). */
void mon_error_device_set(uint16_t device);
bool mon_error_device_get(uint16_t* device);

#endif
