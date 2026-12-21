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

/**
 * @brief FILE-STATISTICS <file>,TERMINAL: each file the name selects (as LIST-FILES selects) with its block.
 * @param params  "<file>,TERMINAL"
 * @param lines   NULL for the terminal, else the lines for an output file (an error goes to lines->error)
 * @param why     the reason of a stop
 * @param why_max the size of why
 * @return MON_COMMAND_DONE, or MON_COMMAND_NOT_SUPPORTED with why set.
 */
int mon_command_file_statistics_to(const char *params, MonCommandLines *lines, char *why,
                                   size_t why_max);

/* 1 when a file name starts with a system name: A-Z, 0-9, - and then ( or . (SYS(USER).NAME, SYS.NAME), the form
 * of a file on another system (COSMOS User Guide ND-60.163.4 page 25). A local file name has neither there. */
int mon_command_is_remote_name(const char* name);

/**
 * @brief Make the file NAME:TYPE for CREATE-FILE, at the @ prompt and through 70B alike (one routine).
 *
 * owner is the (user) the name gave, "" or NULL for none. For another user than the one logged in, the caller's
 * tier in that user's directory decides: the caller's letters on the owner's friend list, else the public tier of
 * the owner's default file access; D makes the file in the owner's directory with the owner's default access,
 * no D gives NOT DIRECTORY ACCESS (lane 2, new-planc create-file-friend-access-lane2-2026-12-20.md, @ and 70B
 * the same). Pages in another user's directory were not measured and stop.
 *
 * @param owner   the (user) of the name, "" or NULL for the caller's own directory
 * @param name    the file name, without user or type
 * @param type    the file type
 * @param pages   the page count, 0 an indexed file
 * @param why     the reason, set for MON_FILE_CREATE_STOP
 * @param why_max the size of why
 * @return 0 made; MON_ERR_NOT_DIRECTORY_ACCESS; mon_file_create_pages' answers (MON_FILE_CREATE_EXISTS,
 *         MON_FILE_CREATE_TOO_MANY, MON_ERR_NO_MORE_PAGES, MON_ERR_NO_CONTIGUOUS_SPACE); MON_FILE_CREATE_STOP.
 */
int mon_command_create_as(const char *owner, const char *name, const char *type, uint32_t pages,
                          char *why, size_t why_max);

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
