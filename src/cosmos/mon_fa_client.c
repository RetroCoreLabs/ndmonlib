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
#include "ndmon/mon_file_table.h"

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

/* ---- COPY-FILE with one name on another system ---- */

typedef struct CopyRun {
    uint8_t *buf;      /* the file's bytes: what is read, or what is written */
    size_t cap;
    uint32_t length;   /* reading: from the open reply */
    bool too_big;
    bool done;
    int result;
    uint16_t sintran_error;
} CopyRun;

#define COPY_MAX (64u * 1024u * 1024u)

static void copy_opened(void *ctx, uint32_t length)
{
    CopyRun *r = ctx;
    if (length > COPY_MAX) {
        r->too_big = true;
        return;
    }
    r->buf = malloc(length ? length : 1u);
    r->cap = r->buf ? length : 0u;
    r->length = length;
}

static void copy_data(void *ctx, uint32_t offset, const uint8_t *bytes, size_t n)
{
    CopyRun *r = ctx;
    if (!r->buf || (size_t)offset + n > r->cap) {
        r->too_big = true;
        return;
    }
    memcpy(r->buf + offset, bytes, n);
}

static void copy_done(void *ctx, int result, uint16_t sintran_error)
{
    CopyRun *r = ctx;
    r->done = true;
    r->result = result;
    r->sintran_error = sintran_error;
}

static size_t copy_source(void *ctx, uint32_t offset, uint8_t *out, size_t n)
{
    CopyRun *r = ctx;
    if ((size_t)offset + n > r->cap) return 0;
    memcpy(out, r->buf + offset, n);
    return n;
}

/* The client to the end, the host's links run meanwhile. 0, or -1 with why. */
static int copy_wait(FaClient *c, CopyRun *run, const char *system, char *why, size_t why_max)
{
    char text[200];
    uint32_t now = s_host.pump(s_host.ctx), start = now;
    while (!run->done) {
        now = s_host.pump(s_host.ctx);
        if (now - start > LIST_LIMIT_MS) {
            (void)fa_client_cancel(c, now);
            return stop(why, why_max, "a remote COPY-FILE that did not end in 10 minutes");
        }
    }
    if (run->result == 0 && !run->too_big) return 0;
    if (run->too_big) return stop(why, why_max, "a remote file over 64 MB, or bytes past its length");
    /* What SINTRAN prints for a refused remote open or a quiet link was measured once only: the
     * abort after 5 minutes (d100-copy-cosmos-fa-2026-12-09.md 2b); a refusal is not measured. */
    if (run->result == FA_CLIENT_EREFUSED)
        (void)snprintf(text, sizeof text, "remote COPY-FILE refused by %s with SINTRAN error %u: what "
                       "SINTRAN prints for it is not measured", system, (unsigned)run->sintran_error);
    else
        (void)snprintf(text, sizeof text, "remote COPY-FILE with %s ended with libxmsg %d: what SINTRAN "
                       "prints for it is not measured", system, run->result);
    return stop(why, why_max, text);
}

/* COPY-FILE <destination>,<source> with one of them on another system. Nothing is printed when it
 * worked: a private D100 copy printed nothing after a COPY-FILE that wrote to sintranx's server
 * (d100-copy-cosmos-fa-2026-12-09.md 2a). For a read from another system the screen after a
 * successful copy is NOT measured (BUGS.md M91); nothing is printed, as for the write. */
static int remote_copy(const char *params, const char *local_user, char *why, size_t why_max)
{
    static FaClient client; /* one command at a time: the command layer runs on one thread */
    char d[160], s[160], local[160], text[220];
    const char *comma = strchr(params, ',');
    MonFaRemoteName dn, sn, *nm;
    int rd, rs, r;
    bool to_remote;
    FaClientConfig cfg;
    FaClientCallbacks cb;
    CopyRun run;
    XmsgNode *node;
    uint16_t peer_node = 0, peer_system = 0;

    if (!comma || (size_t)(comma - params) >= sizeof d || strlen(comma + 1) >= sizeof s)
        return stop(why, why_max, "a remote COPY-FILE with names this long");
    memcpy(d, params, (size_t)(comma - params));
    d[comma - params] = '\0';
    (void)snprintf(s, sizeof s, "%s", comma + 1);
    rd = mon_fa_remote_name(d, &dn, why, why_max);
    if (rd == MON_FA_NAME_STOP) return -1;
    rs = mon_fa_remote_name(s, &sn, why, why_max);
    if (rs == MON_FA_NAME_STOP) return -1;
    if (rd == MON_FA_NAME_REMOTE && rs == MON_FA_NAME_REMOTE)
        return stop(why, why_max, "COPY-FILE with both names on other systems: not measured");
    to_remote = (rd == MON_FA_NAME_REMOTE);
    nm = to_remote ? &dn : &sn;
    if (!to_remote && sn.create)
        return stop(why, why_max, "COPY-FILE with the remote source in quotes: not measured");
    if (!s_host_set) return stop(why, why_max, "remote file access: the host has given no links");
    node = s_host.node_for(s_host.ctx, nm->system, &peer_node, &peer_system);
    if (!node) {
        (void)snprintf(text, sizeof text, "remote file access to %s: no ready link to that system "
                       "(what SINTRAN prints for it is not measured)", nm->system);
        return stop(why, why_max, text);
    }

    memset(&run, 0, sizeof run);
    memset(&cb, 0, sizeof cb);
    cb.ctx = &run;
    cb.done = copy_done;
    fa_client_config_default(&cfg);
    if (to_remote) {
        uint8_t *p = NULL;
        size_t n = 0;
        r = mon_file_copy_out(s, &p, &n, text, sizeof text);
        if (r) {
            free(p);
            if (r > 0) (void)snprintf(why, why_max, "remote COPY-FILE: the local source %s gave SINTRAN "
                                      "error %d; the print of a refused local name beside a remote one "
                                      "is not measured", s, r);
            else (void)snprintf(why, why_max, "%s", text);
            return -1;
        }
        /* No capture shows an empty file written (libxmsg fa_client_write refuses length 0). */
        if (n == 0) {
            free(p);
            return stop(why, why_max, "COPY-FILE of an empty file to another system: not measured");
        }
        run.buf = p;
        run.cap = n;
        cb.source = copy_source;
        r = fa_client_init(&client, &cfg, &cb);
        if (r == XMSG_OK)
            r = fa_client_write(&client, node, peer_node, peer_system, local_user, nm->user, "", nm->file,
                                (uint32_t)n, nm->create ? FA_WRITE_CREATE : FA_WRITE_OVERWRITE,
                                s_host.pump(s_host.ctx));
    } else {
        cb.opened = copy_opened;
        cb.data = copy_data;
        r = fa_client_init(&client, &cfg, &cb);
        if (r == XMSG_OK)
            r = fa_client_read(&client, node, peer_node, peer_system, local_user, nm->user, "", nm->file,
                               s_host.pump(s_host.ctx));
    }
    if (r != XMSG_OK) {
        free(run.buf);
        (void)snprintf(text, sizeof text, "the file-access client did not start (libxmsg %d)", r);
        return stop(why, why_max, text);
    }
    r = copy_wait(&client, &run, nm->system, why, why_max);
    if (r == 0 && !to_remote) {
        const char *dest = d;
        int dest_new = 0;
        size_t len = strlen(d);
        if (d[0] == '"') {
            if (len < 3 || d[len - 1] != '"') {
                free(run.buf);
                return stop(why, why_max, "COPY-FILE with an unclosed quote");
            }
            (void)snprintf(local, sizeof local, "%.*s", (int)(len - 2), d + 1);
            dest = local;
            dest_new = 1;
        }
        r = mon_file_copy_in(dest, dest_new, run.buf, run.length, text, sizeof text);
        if (r > 0) {
            (void)snprintf(why, why_max, "remote COPY-FILE: the local destination %s gave SINTRAN error %d; "
                           "the print of a refused local name beside a remote one is not measured", d, r);
            r = -1;
        } else if (r < 0) {
            (void)snprintf(why, why_max, "%s", text);
            r = -1;
        }
    }
    free(run.buf);
    return r;
}

/* ---- the command layer's hook ---- */

static int remote_files(int command, const char *name, const char *local_user, MonFaPut put, void *put_ctx,
                        char *why, size_t why_max)
{
    MonFaRemoteName nm;
    int r;
    if (command == MON_COMMAND_REMOTE_COPY)
        return remote_copy(name, local_user, why, why_max) == 0 ? MON_COMMAND_DONE : MON_COMMAND_NOT_SUPPORTED;
    r = mon_fa_remote_name(name, &nm, why, why_max);
    if (r != MON_FA_NAME_REMOTE) return MON_COMMAND_NOT_SUPPORTED;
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
