/*
 * mon_fa_client.h - the COSMOS file-access CLIENT side of the SINTRAN commands: LIST-FILES (and
 * later COPY-FILE and FILE-STATISTICS) with a file name on another system, D100(SYSTEM).
 * BUGS.md M91.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The protocol is libxmsg's cosmos::client (external/libxmsg src/libcosmos/fa/fa_client.h), which
 * runs as a session on a libxmsg node. ndmonlib's links to other systems are libxmsg nodes
 * (src/net/mon_xmsg_net.c, one per link), so the client is attached to the node of the link to the
 * named system, beside the link's own session; it does not go through the XMSG kernel's port table.
 * The host gives that node and ticks the links (MonFaClientHost); the command is a job stepped
 * on the SINTRAN thread and never holds that thread while the other system answers.
 *
 * The remote name forms on INPUT, each from a measurement:
 *   SYS(USER).            every file of USER on SYS. LIST-FILES D19999(SYSTEM). reached the file
 *                         server from a private D100 copy (nd-lang docs/measurements/
 *                         d100-copy-cosmos-fa-2026-12-09.md, step 2c); the listing capture of
 *                         libxmsg extras/tests/vectors/fa_list_d100_d102.h carries the user as
 *                         typed, SYS, in the reserve and the name block.
 *   SYS(USER).NAME:TYPE   one file (xmsg-decode skill, "Driving SINTRAN by hand"; the
 *                         FILE-STATISTICS capture fa_stat_d102_d100.h, typed d100(system).sintran:data
 *                         per RetroIO FaDirectoryListingTests.cs).
 *   SYS(USER)."NAME:TYPE" a file to be created (xmsg-decode skill).
 *   SYS.(USER)NAME:TYPE   and SYS."(USER)NAME:TYPE": the D100 copy took both (steps 2a, 2b).
 * The listing DISPLAYS a file as SYS.(PACK:USER)NAME:TYPE;VERSION; that is not an input form.
 * Every other form (no dot, a password, a system with no user) stops by name.
 */
#ifndef MON_FA_CLIENT_H
#define MON_FA_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libxmsg/xmsg/xmsg_node.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MON_FA_NAME_STOP = -1,  /* a form not measured; why names it */
    MON_FA_NAME_LOCAL = 0,  /* no system part: a local name */
    MON_FA_NAME_REMOTE = 1  /* a name on another system */
};

/* A remote file name taken apart. All in capitals as typed (the caller makes them capitals). */
typedef struct MonFaRemoteName {
    char system[17];   /* "D100" */
    char user[33];     /* as typed, may be shortened ("SYS"): the server matches it */
    char file[80];     /* "NAME:TYPE", "" for every file; without quotes */
    bool create;       /* the file part was in quotes */
} MonFaRemoteName;

/** @brief Take a remote file name apart (forms above).
 *  @return MON_FA_NAME_REMOTE, MON_FA_NAME_LOCAL (out untouched), or MON_FA_NAME_STOP with why. */
int mon_fa_remote_name(const char *text, MonFaRemoteName *out, char *why, size_t why_max);

/* What the host gives. Nothing here waits: a command on another system's files is a job that the
 * host steps (mon_fa_client_step) on the thread that owns the SINTRAN state, after every call it
 * runs, while the terminal that typed the command waits on its own thread and asks for the end
 * with mon_command_remote_poll (mon_command_line.h). A host that gives no MonFaClientHost (nd100x
 * and nd500x in shell mode today) gets a plain stop for a remote name (mon_command.c). */
typedef struct MonFaClientHost {
    void *ctx;
    /* The link to the system named `system` ("D100"): 1 ready, with its node and the peer's node
     * and system numbers set; 0 not ready yet (asked again at the next step); -1 a known system
     * with no ready link, or the link stopped (the command then stops by name); -2 no such system
     * name in the routing table (LIST-FILES then prints UNKNOWN REMOTE SYSTEM NAME as SINTRAN K did;
     * COPY-FILE stops by name, not measured). Never waits. */
    int (*reach)(void *ctx, const char *system, XmsgNode **node, uint16_t *peer_node,
                 uint16_t *peer_system);
    /* The time now in milliseconds. */
    uint32_t (*now)(void *ctx);
    /* A job has ended: wake the terminal waiting for it (it then calls mon_command_remote_poll).
     * Called on the SINTRAN thread; may be NULL (the waiter then looks again on its own). */
    void (*wake)(void *ctx);
    /* Whether the link to `system` still runs (1) or has stopped (0), asked at each step while a
     * job's conversation runs: a stopped link ticks the node no more and the client would never
     * end, so the job then stops by name at once. May be NULL (the job then ends at its time limit). */
    int (*alive)(void *ctx, const char *system);
} MonFaClientHost;

/** @brief Install the host, or NULL to remove it. Also installs the remote-file hooks of the
 *         command layer (mon_command_set_remote_files). Removing it ends every job at once (the
 *         links go with it); a terminal still waiting gets a stop by name. */
void mon_fa_client_set_host(const MonFaClientHost *host);

/** @brief mon_fa_client_set_host with the fa_client entry of the host-services table
 *         (mon_host_services.h), for a host that sets the table instead of the separate call. */
void mon_fa_client_set_host_from_services(void);

/** @brief Step every job once: reach the link, start the conversation, end a job past its time.
 *         The conversation itself runs in the link's node, which the host ticks. Never waits.
 *         The host calls it on the SINTRAN thread after every call it runs. */
void mon_fa_client_step(void);

/** @brief Jobs held: running, or ended and not yet collected by mon_command_remote_poll. */
size_t mon_fa_client_jobs(void);

/* The most jobs at once, one a terminal. One more stops by name. */
#define MON_FA_CLIENT_JOBS 8u

#ifdef __cplusplus
}
#endif

#endif /* MON_FA_CLIENT_H */
