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

/* The initial commands, in the order given (INITIAL-COMMAND / the host's start-up list). The host
 * sets the list before the system starts; 0 or -1 and *why when the list is full or a line too long. */
void mon_initial_commands_clear(void);
int mon_initial_commands_add(const char* line, char* why, size_t why_max);
size_t mon_initial_commands_count(void);
const char* mon_initial_commands_at(size_t i);

/* SET-ERROR-DEVICE / GET-ERROR-DEVICE: the logical device number of the error device; false when it
 * has not been set (what SINTRAN has then is not measured). */
void mon_error_device_set(uint16_t device);
bool mon_error_device_get(uint16_t* device);

#endif
