/*
 * mon_command_priv.h - what mon_command.c and mon_command_line.c share.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_COMMAND_PRIV_H
#define NDMON_MON_COMMAND_PRIV_H

#include "mon_session.h"
#include "ndmon/mon_command.h"

#include <stddef.h>
#include <stdint.h>

/* Text to the console of the session served, as it stands. */
void mon_command_put_text(const char* s);

/* What a listing collects for an output file: the lines, and the refusal printed at the terminal (0 none). */
typedef struct MonCommandLines
{
    char *buf;       /* free() */
    size_t n;
    size_t cap;
    uint32_t error;
    int no_memory;
} MonCommandLines;

/* A line of a listing: to lines, or to the console when lines is NULL. */
void mon_command_put_line(MonCommandLines *lines, const char *s);

/* The served session's job on another system's files (mon_command.h MonCommandRemoteFiles): its
 * poll, the lines to lines or the console when NULL; MON_COMMAND_REMOTE while it runs. */
int mon_command_remote_poll_lines(MonCommandLines *lines, char *why, size_t why_max);

/* Gives up session s's job on another system's files, if any. */
void mon_command_remote_drop(MonSession *s);

/* mon_command_list_files with its lines, and its refusal, kept in lines; at the console when NULL. */
int mon_command_list_files_to(const char *params, MonCommandLines *lines, char *why, size_t why_max);

/* 1 when a file name starts with a system name: A-Z, 0-9, - and then ( or . (SYS(USER).NAME, SYS.NAME), the form
 * of a file on another system (COSMOS User Guide ND-60.163.4 page 25). A local file name has neither there. */
int mon_command_is_remote_name(const char* name);

/* 1 when the name (len characters) fits the command part by part: no more parts than the
 * command, and each part the start of the command's part at the same place. */
int mon_command_fits(const char* name, size_t len, const char* cmd);

/* What HELP printed in front of command `index` of the full list: 'R' RT:, 'S' SYSTEM:, '-' nothing. */
char mon_command_mark(size_t index);

/* A CHANGE-PASSWORD given up: what was typed and read is wiped, nothing is stored. */
void mon_command_password_drop(MonPasswordJob* job);

/* The question open in a session is dropped. */
void mon_command_pending_drop(MonSession* s);

#endif
