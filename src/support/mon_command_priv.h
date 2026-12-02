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

/* Text to the console of the session served, as it stands. */
void mon_command_put_text(const char* s);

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
