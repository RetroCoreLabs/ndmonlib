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
 * The host gives that node and runs the links while a command waits (MonFaClientHost).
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

/* What the host gives: the link to a system and a way to run the links while a command waits. */
typedef struct MonFaClientHost {
    void *ctx;
    /* The ready node of the link to the system named `system` ("D100"), with the peer's node and
     * system numbers; NULL when there is no such link (the command then stops by name). */
    XmsgNode *(*node_for)(void *ctx, const char *system, uint16_t *peer_node, uint16_t *peer_system);
    /* Run the links once: read what came in, tick. Returns the time now in milliseconds. */
    uint32_t (*pump)(void *ctx);
} MonFaClientHost;

/** @brief Install the host, or NULL to remove it. Also installs the remote-file hook of the
 *         command layer (mon_command_set_remote_files). */
void mon_fa_client_set_host(const MonFaClientHost *host);

/* Where a command's lines go. */
typedef void (*MonFaPut)(void *ctx, const char *line);

/** @brief LIST-FILES with a remote name, listed on the terminal: one line a file,
 *         "FILE n : SYS.(DIRECTORY:USER)NAME:TYPE;VERSION" CR LF.
 *  @param local_user Who asks, in the reserve. @return 0 done; -1 stopped by name (why). */
int mon_fa_client_list(const MonFaRemoteName *nm, const char *local_user, MonFaPut put, void *put_ctx,
                       char *why, size_t why_max);

#ifdef __cplusplus
}
#endif

#endif /* MON_FA_CLIENT_H */
