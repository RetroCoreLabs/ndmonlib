/*
 * mon_fa_client.c - the COSMOS file-access client side of the SINTRAN commands (mon_fa_client.h).
 * BUGS.md M91.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_fa_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libcosmos/fa/fa_client.h"
#include "libcosmos/fa/fa_text.h"
#include "ndmon/mon_command.h"

/* The most files one listing keeps (the listing is printed when the directory name has come,
 * which libxmsg gives after the first file; fa_client.h). */
#define LIST_MAX 1024u
/* A listing that has not ended in this time stops by name. The client's own timeouts (10 s an
 * acknowledgement, 30 s a reply; fa_client_config_default) end it before this in every case seen. */
#define LIST_LIMIT_MS 600000u

static MonFaClientHost s_host;
static bool s_host_set;

static int stop(char *why, size_t why_max, const char *text)
{
    if (why && why_max) (void)snprintf(why, why_max, "%s", text);
    return -1;
}

static int name_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

int mon_fa_remote_name(const char *text, MonFaRemoteName *out, char *why, size_t why_max)
{
    const char *p = text;
    size_t k = 0;
    MonFaRemoteName nm;
    bool dot_first;

    memset(&nm, 0, sizeof nm);
    while (name_char(*p)) {
        if (k + 1 >= sizeof nm.system) {
            (void)stop(why, why_max, "a remote system name this long");
            return MON_FA_NAME_STOP;
        }
        nm.system[k++] = *p++;
    }
    if (k == 0 || (*p != '(' && *p != '.')) return MON_FA_NAME_LOCAL;

    /* SYS.(USER)NAME and SYS."(USER)NAME" (d100-copy-cosmos-fa-2026-12-09.md 2a, 2b), or
     * SYS(USER).NAME and SYS(USER)."NAME" (xmsg-decode skill; fa_list capture). */
    dot_first = (*p == '.');
    if (dot_first) {
        p++;
        if (*p == '"') {
            nm.create = true;
            p++;
        }
    }
    if (*p != '(') {
        (void)stop(why, why_max, "a remote name with no (USER) after the system name: not measured");
        return MON_FA_NAME_STOP;
    }
    p++;
    for (k = 0; name_char(*p); p++) {
        if (k + 1 >= sizeof nm.user) {
            (void)stop(why, why_max, "a remote user name this long");
            return MON_FA_NAME_STOP;
        }
        nm.user[k++] = *p;
    }
    if (*p == '(') {
        (void)stop(why, why_max, "a remote user with a password, USER(PASSWORD): not measured");
        return MON_FA_NAME_STOP;
    }
    if (k == 0 || *p != ')') {
        (void)stop(why, why_max, "a remote user part other than (A-Z, 0-9, -): not measured");
        return MON_FA_NAME_STOP;
    }
    p++;
    if (!dot_first) {
        if (*p != '.') {
            (void)stop(why, why_max, "a remote name SYS(USER) with no dot after the bracket: not measured");
            return MON_FA_NAME_STOP;
        }
        p++;
        if (*p == '"') {
            nm.create = true;
            p++;
        }
    }
    for (k = 0; *p && *p != '"'; p++) {
        if (!name_char(*p) && *p != ':') {
            (void)stop(why, why_max, "a remote file name with a character other than A-Z, 0-9, - and :");
            return MON_FA_NAME_STOP;
        }
        if (k + 1 >= sizeof nm.file) {
            (void)stop(why, why_max, "a remote file name this long");
            return MON_FA_NAME_STOP;
        }
        nm.file[k++] = *p;
    }
    if (nm.create != (*p == '"') || (*p == '"' && p[1] != '\0')) {
        (void)stop(why, why_max, "a remote file name with unbalanced quotes or text after them");
        return MON_FA_NAME_STOP;
    }
    if (nm.create && k == 0) {
        (void)stop(why, why_max, "a remote name with empty quotes: not measured");
        return MON_FA_NAME_STOP;
    }
    *out = nm;
    return MON_FA_NAME_REMOTE;
}

/* ---- one listing ---- */

typedef struct ListRun {
    FaFileEntry *e;
    size_t n;
    bool too_many;
    bool done;
    int result;
    uint16_t sintran_error;
    char directory[17];
    char user[17];
    bool have_directory;
} ListRun;

static void list_done(void *ctx, int result, uint16_t sintran_error)
{
    ListRun *r = ctx;
    r->done = true;
    r->result = result;
    r->sintran_error = sintran_error;
}

static void list_directory(void *ctx, const char *directory, const char *user)
{
    ListRun *r = ctx;
    (void)snprintf(r->directory, sizeof r->directory, "%s", directory);
    (void)snprintf(r->user, sizeof r->user, "%s", user);
    r->have_directory = true;
}

static void list_entry(void *ctx, const FaFileEntry *e)
{
    ListRun *r = ctx;
    if (r->n >= LIST_MAX) {
        r->too_many = true;
        return;
    }
    r->e[r->n++] = *e;
}

int mon_fa_client_list(const MonFaRemoteName *nm, const char *local_user, MonFaPut put, void *put_ctx,
                       char *why, size_t why_max)
{
    static FaClient client; /* one command at a time: the command layer runs on one thread */
    FaClientConfig cfg;
    FaClientCallbacks cb;
    ListRun run;
    XmsgNode *node;
    uint16_t peer_node = 0, peer_system = 0;
    uint32_t now, start;
    int rc;
    char text[200];

    if (nm->create) return stop(why, why_max, "LIST-FILES of a remote name in quotes: not measured");
    if (!s_host_set) return stop(why, why_max, "remote file access: the host has given no links "
                                 "(mon_fa_client_set_host)");
    node = s_host.node_for(s_host.ctx, nm->system, &peer_node, &peer_system);
    if (!node) {
        /* Real SINTRAN gives UNKNOWN REMOTE SYSTEM NAME (266B) for a name not in its routing
         * table (Monitor Calls manual, error list); a known system with its link down is not
         * measured. Neither is told apart here, so both stop. */
        (void)snprintf(text, sizeof text, "remote file access to %s: no ready link to that system "
                       "(what SINTRAN prints for it is not measured)", nm->system);
        return stop(why, why_max, text);
    }

    memset(&run, 0, sizeof run);
    run.e = malloc(sizeof *run.e * LIST_MAX);
    if (!run.e) return stop(why, why_max, "no memory for the remote listing");
    memset(&cb, 0, sizeof cb);
    cb.ctx = &run;
    cb.done = list_done;
    cb.directory = list_directory;
    cb.entry = list_entry;
    fa_client_config_default(&cfg);
    rc = fa_client_init(&client, &cfg, &cb);
    now = s_host.pump(s_host.ctx);
    start = now;
    /* No password: real SINTRAN's handling of a remote user with a password is not measured
     * (BUGS.md M91); the captures carry the blank password's word. */
    if (rc == XMSG_OK)
        rc = fa_client_list(&client, node, peer_node, peer_system, local_user, nm->user, "",
                            nm->file, now);
    if (rc != XMSG_OK) {
        free(run.e);
        (void)snprintf(text, sizeof text, "the file-access client did not start (libxmsg %d)", rc);
        return stop(why, why_max, text);
    }
    while (!run.done) {
        now = s_host.pump(s_host.ctx);
        if (now - start > LIST_LIMIT_MS) {
            (void)fa_client_cancel(&client, now);
            free(run.e);
            return stop(why, why_max, "a remote listing that did not end in 10 minutes");
        }
    }
    if (run.result != 0) {
        /* What real SINTRAN prints for a refused listing or a link that went quiet is not
         * measured (BUGS.md M91). */
        free(run.e);
        if (run.result == FA_CLIENT_EREFUSED)
            (void)snprintf(text, sizeof text, "remote LIST-FILES refused by %s with SINTRAN error %u: "
                           "what SINTRAN prints for it is not measured", nm->system,
                           (unsigned)run.sintran_error);
        else
            (void)snprintf(text, sizeof text, "remote LIST-FILES to %s ended with libxmsg %d: what "
                           "SINTRAN prints for it is not measured", nm->system, run.result);
        return stop(why, why_max, text);
    }
    if (run.too_many) {
        free(run.e);
        return stop(why, why_max, "a remote listing of more than 1024 files");
    }
    if (run.n == 0 || !run.have_directory) {
        free(run.e);
        return stop(why, why_max, "a remote listing with no file: what SINTRAN prints is not measured");
    }
    /* "FILE 0 : D100.(PACK-ONE:SYSTEM)SINTRAN:DATA;1": the terminal output of real SINTRAN for
     * this listing (RetroIO RetroIO.Protocols.Xmsg.Ndfs tests FaDirectoryListingTests.cs:59 and
     * :224, D100 2026-07-29). The FILE number is the slot from the walk reply (fa_replies.h,
     * measured equal to SINTRAN's own LIST-FILES for 18 files). The line end CR LF is the local
     * LIST-FILES's (BUGS.md M46); the system name as typed, in capitals. */
    for (size_t i = 0; i < run.n; i++) {
        char name[FA_TEXT_NAME];
        char line[160];
        if (fa_text_name(&run.e[i], FA_NAME_SINTRAN_VERSION, name, sizeof name) <= 0) {
            free(run.e);
            return stop(why, why_max, "a remote file entry whose name could not be read");
        }
        (void)snprintf(line, sizeof line, "FILE %u : %s.(%s:%s)%s\r\n", (unsigned)run.e[i].object_index,
                       nm->system, run.directory, run.user, name);
        put(put_ctx, line);
    }
    free(run.e);
    return 0;
}

/* ---- the command layer's hook ---- */

static int remote_files(int command, const char *name, const char *local_user, MonFaPut put, void *put_ctx,
                        char *why, size_t why_max)
{
    MonFaRemoteName nm;
    int r = mon_fa_remote_name(name, &nm, why, why_max);
    if (r != MON_FA_NAME_REMOTE) return MON_COMMAND_NOT_SUPPORTED;
    if (command != MON_COMMAND_REMOTE_LIST) {
        (void)snprintf(why, why_max, "COPY-FILE with a remote name (%s): the file-access client "
                       "is built for LIST-FILES only (BUGS.md M91)", nm.system);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return mon_fa_client_list(&nm, local_user, put, put_ctx, why, why_max) == 0 ? MON_COMMAND_DONE
                                                                               : MON_COMMAND_NOT_SUPPORTED;
}

void mon_fa_client_set_host(const MonFaClientHost *host)
{
    if (host) {
        s_host = *host;
        s_host_set = true;
        mon_command_set_remote_files(remote_files);
    } else {
        memset(&s_host, 0, sizeof s_host);
        s_host_set = false;
        mon_command_set_remote_files(NULL);
    }
}
