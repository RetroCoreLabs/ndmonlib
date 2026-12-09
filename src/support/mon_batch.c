/*
 * mon_batch.c - batch processes, initial commands, error device. See include/ndmon/mon_batch.h.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "ndmon/mon_batch.h"

#include "ndmon/mon_session.h"

#include <stdio.h>
#include <string.h>

_Static_assert(MON_BATCH_MAX == sizeof mon_system()->batch_running / sizeof(bool), "batch table size");

/* The terminal number WHO-IS-ON shows for a batch process: process 1 is 670 on lane 2 (after the boot's
 * BATCH, and again after ABORT-BATCH 1 and BATCH), process 2 is 672 (a second BATCH). 3 to 5 are not
 * measured. */
static uint16_t batch_terminal(unsigned n) {
    return n == 1u ? 670u : n == 2u ? 672u : 0u;
}

unsigned mon_batch_start(char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    unsigned n = 0u;
    for (unsigned i = 0; i < MON_BATCH_MAX && n == 0u; i++) {
        if (!sys->batch_running[i]) n = i + 1u;
    }
    if (n == 0u) {
        snprintf(why, why_max, "BATCH with every batch process running");
        return 0u;
    }
    const uint16_t term = batch_terminal(n);
    if (term == 0u) {
        snprintf(why, why_max, "BATCH starting batch process %u (only processes 1 and 2 are measured)", n);
        return 0u;
    }
    MonSession* s = &sys->batch[n - 1u];
    mon_session_init(s);
    /* WHO-IS-ON names SYSTEM for it (lane 2: BATCH given by SYSTEM, no job queued); LIST-BATCH-PROCESS
     * says "IDLE, NO USER LOGGED IN" for the same process. */
    snprintf(s->user, sizeof s->user, "SYSTEM");
    s->logged_in = true;
    s->terminal_no = term;
    /* Not a terminal: on the session list for WHO-IS-ON, with no terminal or background program. */
    s->listed = true;
    s->next = sys->sessions;
    sys->sessions = s;
    sys->batch_running[n - 1u] = true;
    return n;
}

bool mon_batch_running(unsigned n) {
    return n >= 1u && n <= MON_BATCH_MAX && mon_system()->batch_running[n - 1u];
}

/* ABORT-BATCH 1 on lane 2 (nd-lang docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md):
 * 670 SYSTEM was gone from WHO-IS-ON and LIST-BATCH-PROCESS showed 1 PASSIVE; a BATCH after it
 * started process 1 again as 670. */
int mon_batch_abort(unsigned n) {
    if (!mon_batch_running(n)) return -1;
    MonSystem* sys = mon_system();
    mon_session_remove(&sys->batch[n - 1u]);
    sys->batch_running[n - 1u] = false;
    return 0;
}

void mon_initial_commands_clear(void) {
    mon_system()->initial_count = 0u;
}

int mon_initial_commands_add(const char* line, char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    if (sys->initial_count >= MON_INITIAL_MAX) {
        snprintf(why, why_max, "more than %d initial commands", MON_INITIAL_MAX);
        return -1;
    }
    if (strlen(line) >= MON_INITIAL_LEN) {
        snprintf(why, why_max, "an initial command of %d characters or more", MON_INITIAL_LEN);
        return -1;
    }
    snprintf(sys->initial_commands[sys->initial_count++], MON_INITIAL_LEN, "%s", line);
    return 0;
}

size_t mon_initial_commands_count(void) {
    return mon_system()->initial_count;
}

const char* mon_initial_commands_at(size_t i) {
    return i < mon_system()->initial_count ? mon_system()->initial_commands[i] : NULL;
}

void mon_error_device_set(uint16_t device) {
    mon_system()->error_device = device;
    mon_system()->error_device_set = true;
}

bool mon_error_device_get(uint16_t* device) {
    if (!mon_system()->error_device_set) return false;
    *device = mon_system()->error_device;
    return true;
}
