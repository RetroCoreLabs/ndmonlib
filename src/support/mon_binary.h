/*
 * mon_binary.h - LOAD-BINARY, PLACE-BINARY and GOTO-USER for the @-prompt rows (mon_command_line.c).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_BINARY_H
#define NDMON_MON_BINARY_H

#include <stdbool.h>
#include <stddef.h>

/* LOAD-BINARY (load true) or PLACE-BINARY of the file spec: MON_COMMAND_BINARY with
 * mon_command_binary() set, MON_COMMAND_DONE (a refusal printed) or MON_COMMAND_NOT_SUPPORTED. */
int mon_binary_read(const char* spec, bool load, char* why, size_t why_max);

/* GOTO-USER: text is the parameter as typed or answered (empty: the default, 144330B).
 * MON_COMMAND_BINARY, MON_COMMAND_DONE or MON_COMMAND_NOT_SUPPORTED. */
int mon_binary_goto(const char* text, char* why, size_t why_max);

#endif
