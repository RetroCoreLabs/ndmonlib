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
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_host_services.h"
#include "mon_session.h"

/* The most files one listing keeps (the listing is printed when the directory name has come,
 * which libxmsg gives after the first file; fa_client.h). */
#define LIST_MAX 1024u
/* A listing that has not ended in this time stops by name. The client's own timeouts (10 s an
 * acknowledgement, 30 s a reply; fa_client_config_default) end it before this in every case seen. */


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

typedef void (*MonFaPut)(void *ctx, const char *line);

/* ---- the jobs ----
 *
 * A command on another system's files is a job: started on the SINTRAN thread by the command layer
 * (job_start), stepped there by the host after every call (mon_fa_client_step), collected there by
 * the terminal that typed it (job_poll, through mon_command_remote_poll). Nothing here waits: the
 * conversation runs in the link's node, which the host ticks, and libxmsg's client calls back into
 * the job (job_done). Every other terminal's calls run between the steps. BUGS.md M119:
 * before, the command ran a loop on the SINTRAN thread until the other system had answered, up to
 * 10 minutes, and every other terminal and program waited that long. */

/* The most files one listing keeps (the listing is printed when the directory name has come,
 * which libxmsg gives after the first file; fa_client.h). */
#define LIST_MAX 1024u
/* A job that has not ended in this time stops by name. The client's own timeouts (10 s an
 * acknowledgement, 30 s a reply; fa_client_config_default) end it before this in every case seen. */
#define JOB_LIMIT_MS 600000u
#define COPY_MAX (64u * 1024u * 1024u)

enum { JOB_FREE = 0, JOB_REACH, JOB_RUN, JOB_ENDED };
enum { KIND_LIST = 1, KIND_COPY_IN, KIND_COPY_OUT };

typedef struct Job {
    int state;
    int kind;
    MonSession *session;   /* whose job; NULL when given up (abandoned) */
    bool abandoned;        /* given up while the client ran: freed when its done comes */
    bool limit_hit;        /* cancelled at JOB_LIMIT_MS */
    MonFaRemoteName nm;
    char local_user[33];
    char dest[160];        /* COPY_IN: the local destination as typed */
    uint32_t start_ms;
    char why[300];         /* ended before or without the client: the stop text */
    bool failed;
    bool unknown_system;   /* LIST: the host has no such system name (reach -2) */
    FaClient client;
    /* the conversation's results, filled by the callbacks */
    int result;
    uint16_t sintran_error;
    /* LIST */
    FaFileEntry *e;
    size_t n;
    bool too_many;
    char directory[17];
    char user[17];
    bool have_directory;
    /* COPY: the file's bytes, what is read or what is written */
    uint8_t *buf;
    size_t cap;
    uint32_t length;
    bool too_big;
} Job;

static Job s_jobs[MON_FA_CLIENT_JOBS];

static void job_free(Job *j)
{
    free(j->e);
    free(j->buf);
    memset(j, 0, sizeof *j);
}

static Job *job_of(const MonSession *s)
{
    for (size_t i = 0; i < MON_FA_CLIENT_JOBS; i++)
        if (s_jobs[i].state != JOB_FREE && !s_jobs[i].abandoned && s_jobs[i].session == s) return &s_jobs[i];
    return NULL;
}

static void job_wake(void)
{
    if (s_host_set && s_host.wake) s_host.wake(s_host.ctx);
}

/* The job ends before or without the conversation: why is the stop text. */
static void job_fail(Job *j, const char *text)
{
    (void)snprintf(j->why, sizeof j->why, "%s", text);
    j->failed = true;
    j->state = JOB_ENDED;
    job_wake();
}

/* ---- the client's callbacks: ctx is the job ---- */

static void job_done(void *ctx, int result, uint16_t sintran_error)
{
    Job *j = ctx;
    j->result = result;
    j->sintran_error = sintran_error;
    j->state = JOB_ENDED; /* the client has left the node (fa_client.c finish) */
    job_wake();
}

static void list_directory(void *ctx, const char *directory, const char *user)
{
    Job *j = ctx;
    (void)snprintf(j->directory, sizeof j->directory, "%s", directory);
    (void)snprintf(j->user, sizeof j->user, "%s", user);
    j->have_directory = true;
}

static void list_entry(void *ctx, const FaFileEntry *e)
{
    Job *j = ctx;
    if (j->n >= LIST_MAX) {
        j->too_many = true;
        return;
    }
    j->e[j->n++] = *e;
}

static void copy_opened(void *ctx, uint32_t length)
{
    Job *j = ctx;
    if (length > COPY_MAX) {
        j->too_big = true;
        return;
    }
    j->buf = malloc(length ? length : 1u);
    j->cap = j->buf ? length : 0u;
    j->length = length;
}

static void copy_data(void *ctx, uint32_t offset, const uint8_t *bytes, size_t n)
{
    Job *j = ctx;
    if (!j->buf || (size_t)offset + n > j->cap) {
        j->too_big = true;
        return;
    }
    memcpy(j->buf + offset, bytes, n);
}

static size_t copy_source(void *ctx, uint32_t offset, uint8_t *out, size_t n)
{
    Job *j = ctx;
    if ((size_t)offset + n > j->cap) return 0;
    memcpy(out, j->buf + offset, n);
    return n;
}

/* ---- start ---- */

/* The link is ready: the conversation begins. */
static void job_begin(Job *j, XmsgNode *node, uint16_t peer_node, uint16_t peer_system, uint32_t now)
{
    FaClientConfig cfg;
    FaClientCallbacks cb;
    char text[200];
    int rc;

    memset(&cb, 0, sizeof cb);
    cb.ctx = j;
    cb.done = job_done;
    fa_client_config_default(&cfg);
    /* No password: real SINTRAN's handling of a remote user with a password is not measured
     * (BUGS.md M91); the captures carry the blank password's word. */
    if (j->kind == KIND_LIST) {
        cb.directory = list_directory;
        cb.entry = list_entry;
        rc = fa_client_init(&j->client, &cfg, &cb);
        if (rc == XMSG_OK)
            rc = fa_client_list(&j->client, node, peer_node, peer_system, j->local_user, j->nm.user, "",
                                j->nm.file, now);
    } else if (j->kind == KIND_COPY_OUT) {
        cb.source = copy_source;
        rc = fa_client_init(&j->client, &cfg, &cb);
        if (rc == XMSG_OK)
            rc = fa_client_write(&j->client, node, peer_node, peer_system, j->local_user, j->nm.user, "",
                                 j->nm.file, (uint32_t)j->cap, j->nm.create ? FA_WRITE_CREATE : FA_WRITE_OVERWRITE,
                                 now);
    } else {
        cb.opened = copy_opened;
        cb.data = copy_data;
        rc = fa_client_init(&j->client, &cfg, &cb);
        if (rc == XMSG_OK)
            rc = fa_client_read(&j->client, node, peer_node, peer_system, j->local_user, j->nm.user, "",
                                j->nm.file, now);
    }
    if (rc != XMSG_OK) {
        (void)snprintf(text, sizeof text, "the file-access client did not start (libxmsg %d)", rc);
        job_fail(j, text);
        return;
    }
    j->state = JOB_RUN;
}

/* One step of a job; the host's time now. */
static void job_step(Job *j, uint32_t now)
{
    if (j->state == JOB_ENDED) {
        if (j->abandoned) job_free(j); /* nobody collects it */
        return;
    }
    if (j->state == JOB_REACH) {
        XmsgNode *node = NULL;
        uint16_t peer_node = 0, peer_system = 0;
        const int r = s_host.reach(s_host.ctx, j->nm.system, &node, &peer_node, &peer_system);
        if (r == 1 && node) {
            job_begin(j, node, peer_node, peer_system, now);
        } else if (r == -2 && j->kind == KIND_LIST) {
            /* A name not in the routing table: SINTRAN K printed CR LF CR LF, UNKNOWN REMOTE
             * SYSTEM NAME (266B), CR LF for LIST-FILES NOSUCH(SYSTEM).,, (nd-lang docs/measurements/
             * cosmos-file-access-errors-d100-copy-2026-12-10.md); hook_poll prints it. */
            j->unknown_system = true;
            j->state = JOB_ENDED;
            job_wake();
        } else if (r < 0) {
            /* A known system with its link down is not measured, nor is COPY-FILE to an unknown
             * system name: both stop by name. */
            char text[200];
            (void)snprintf(text, sizeof text, "remote file access to %s: no ready link to that system "
                           "(what SINTRAN prints for it is not measured)", j->nm.system);
            job_fail(j, text);
        } else if (now - j->start_ms > JOB_LIMIT_MS) {
            job_fail(j, "the link to the other system was not ready in 10 minutes");
        }
        if (j->state == JOB_ENDED && j->abandoned) job_free(j);
        return;
    }
    if (j->state == JOB_RUN && s_host.alive && !s_host.alive(s_host.ctx, j->nm.system)) {
        /* What SINTRAN prints when the line drops during a remote command is not measured. */
        char text[200];
        if (j->client.base.attached && j->client.base.node)
            (void)xmsg_node_detach(j->client.base.node, &j->client.base);
        (void)snprintf(text, sizeof text, "the link to %s stopped while the command ran (what SINTRAN "
                       "prints for it is not measured)", j->nm.system);
        job_fail(j, text);
        if (j->abandoned) job_free(j);
        return;
    }
    if (j->state == JOB_RUN && !j->limit_hit && now - j->start_ms > JOB_LIMIT_MS) {
        /* done follows the client's teardown, with XMSG_ECANCELED */
        j->limit_hit = true;
        (void)fa_client_cancel(&j->client, now);
    }
}

/* The command layer's start (MonCommandRemoteFiles.start). */
static int job_start_common(Job **out, const MonFaRemoteName *nm, int kind, const char *local_user,
                            char *why, size_t why_max)
{
    Job *j = NULL;
    MonSession *s = mon_session();
    if (!s_host_set) return stop(why, why_max, "remote file access: no links to other systems are set");
    if (job_of(s))
        return stop(why, why_max, "a command on another system's files is already running at this terminal");
    for (size_t i = 0; i < MON_FA_CLIENT_JOBS && !j; i++)
        if (s_jobs[i].state == JOB_FREE) j = &s_jobs[i];
    if (!j) return stop(why, why_max, "more than 8 commands on other systems' files at once");
    memset(j, 0, sizeof *j);
    j->kind = kind;
    j->session = s;
    j->nm = *nm;
    (void)snprintf(j->local_user, sizeof j->local_user, "%s", local_user);
    j->start_ms = s_host.now(s_host.ctx);
    j->state = JOB_REACH;
    *out = j;
    return 0;
}

static int list_start(const MonFaRemoteName *nm, const char *local_user, char *why, size_t why_max)
{
    Job *j;
    if (nm->create) return stop(why, why_max, "LIST-FILES of a remote name in quotes: not measured");
    if (job_start_common(&j, nm, KIND_LIST, local_user, why, why_max)) return -1;
    j->e = malloc(sizeof *j->e * LIST_MAX);
    if (!j->e) {
        job_free(j);
        return stop(why, why_max, "no memory for the remote listing");
    }
    job_step(j, j->start_ms); /* a link that is ready begins at once */
    return 0;
}

/* COPY-FILE <destination>,<source> with one of them on another system. Nothing is printed when it
 * worked: a private D100 copy printed nothing after a COPY-FILE that wrote to sintranx's server
 * (d100-copy-cosmos-fa-2026-12-09.md 2a). For a read from another system the screen after a
 * successful copy is NOT measured (BUGS.md M91); nothing is printed, as for the write. */
static int copy_start(const char *params, const char *local_user, char *why, size_t why_max)
{
    char d[160], s[160], text[220];
    const char *comma = strchr(params, ',');
    MonFaRemoteName dn, sn;
    int rd, rs, r;
    bool to_remote;
    Job *j;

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
    if (!to_remote && sn.create)
        return stop(why, why_max, "COPY-FILE with the remote source in quotes: not measured");
    if (to_remote) {
        uint8_t *p = NULL;
        size_t n = 0;
        if (!s_host_set) return stop(why, why_max, "remote file access: no links to other systems are set");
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
        if (job_start_common(&j, &dn, KIND_COPY_OUT, local_user, why, why_max)) {
            free(p);
            return -1;
        }
        j->buf = p;
        j->cap = n;
    } else {
        if (job_start_common(&j, &sn, KIND_COPY_IN, local_user, why, why_max)) return -1;
        (void)snprintf(j->dest, sizeof j->dest, "%s", d);
    }
    job_step(j, j->start_ms);
    return 0;
}

/* ---- the end, collected by the terminal ---- */

static int list_end(Job *j, MonFaPut put, void *put_ctx, char *why, size_t why_max)
{
    char text[200];
    if (j->result != 0) {
        /* What real SINTRAN prints for a refused listing or a link that went quiet is not
         * measured (BUGS.md M91). */
        if (j->result == FA_CLIENT_EREFUSED)
            (void)snprintf(text, sizeof text, "remote LIST-FILES refused by %s with SINTRAN error %u: "
                           "what SINTRAN prints for it is not measured", j->nm.system,
                           (unsigned)j->sintran_error);
        else
            (void)snprintf(text, sizeof text, "remote LIST-FILES to %s ended with libxmsg %d: what "
                           "SINTRAN prints for it is not measured", j->nm.system, j->result);
        return stop(why, why_max, text);
    }
    if (j->too_many) return stop(why, why_max, "a remote listing of more than 1024 files");
    if (j->n == 0 || !j->have_directory)
        return stop(why, why_max, "a remote listing with no file: what SINTRAN prints is not measured");
    /* "FILE 0 : D100.(PACK-ONE:SYSTEM)SINTRAN:DATA;1": the terminal output of real SINTRAN for
     * this listing (RetroIO RetroIO.Protocols.Xmsg.Ndfs tests FaDirectoryListingTests.cs:59 and
     * :224, D100 2026-07-29). The FILE number is the slot from the walk reply (fa_replies.h,
     * measured equal to SINTRAN's own LIST-FILES for 18 files). The line end CR LF is the local
     * LIST-FILES's (BUGS.md M46); the system name as typed, in capitals. Every name is checked
     * before the first line goes out. */
    for (size_t i = 0; i < j->n; i++) {
        char name[FA_TEXT_NAME];
        if (fa_text_name(&j->e[i], FA_NAME_SINTRAN_VERSION, name, sizeof name) <= 0)
            return stop(why, why_max, "a remote file entry whose name could not be read");
    }
    for (size_t i = 0; i < j->n; i++) {
        char name[FA_TEXT_NAME];
        char line[160];
        (void)fa_text_name(&j->e[i], FA_NAME_SINTRAN_VERSION, name, sizeof name);
        (void)snprintf(line, sizeof line, "FILE %u : %s.(%s:%s)%s\r\n", (unsigned)j->e[i].object_index,
                       j->nm.system, j->directory, j->user, name);
        put(put_ctx, line);
    }
    return 0;
}

static int copy_end(Job *j, char *why, size_t why_max)
{
    char text[220], local[160];
    if (j->result != 0 || j->too_big) {
        if (j->too_big) return stop(why, why_max, "a remote file over 64 MB, or bytes past its length");
        /* What SINTRAN prints for a refused remote open or a quiet link was measured once only: the
         * abort after 5 minutes (d100-copy-cosmos-fa-2026-12-09.md 2b); a refusal is not measured. */
        if (j->result == FA_CLIENT_EREFUSED)
            (void)snprintf(text, sizeof text, "remote COPY-FILE refused by %s with SINTRAN error %u: what "
                           "SINTRAN prints for it is not measured", j->nm.system, (unsigned)j->sintran_error);
        else
            (void)snprintf(text, sizeof text, "remote COPY-FILE with %s ended with libxmsg %d: what SINTRAN "
                           "prints for it is not measured", j->nm.system, j->result);
        return stop(why, why_max, text);
    }
    if (j->kind == KIND_COPY_OUT) return 0;
    {
        const char *dest = j->dest;
        int dest_new = 0, r;
        size_t len = strlen(j->dest);
        if (j->dest[0] == '"') {
            if (len < 3 || j->dest[len - 1] != '"') return stop(why, why_max, "COPY-FILE with an unclosed quote");
            (void)snprintf(local, sizeof local, "%.*s", (int)(len - 2), j->dest + 1);
            dest = local;
            dest_new = 1;
        }
        r = mon_file_copy_in(dest, dest_new, j->buf, j->length, text, sizeof text);
        if (r > 0) {
            (void)snprintf(why, why_max, "remote COPY-FILE: the local destination %s gave SINTRAN error %d; "
                           "the print of a refused local name beside a remote one is not measured", j->dest, r);
            return -1;
        }
        if (r < 0) {
            (void)snprintf(why, why_max, "%s", text);
            return -1;
        }
    }
    return 0;
}

/* ---- the command layer's hooks (mon_command.h MonCommandRemoteFiles) ---- */

static int hook_start(int command, const char *name, const char *local_user, char *why, size_t why_max)
{
    MonFaRemoteName nm;
    int r;
    if (command == MON_COMMAND_REMOTE_COPY)
        return copy_start(name, local_user, why, why_max) == 0 ? MON_COMMAND_REMOTE : MON_COMMAND_NOT_SUPPORTED;
    r = mon_fa_remote_name(name, &nm, why, why_max);
    if (r != MON_FA_NAME_REMOTE) return MON_COMMAND_NOT_SUPPORTED;
    return list_start(&nm, local_user, why, why_max) == 0 ? MON_COMMAND_REMOTE : MON_COMMAND_NOT_SUPPORTED;
}

static int hook_poll(MonFaPut put, void *put_ctx, char *why, size_t why_max)
{
    Job *j = job_of(mon_session());
    int r;
    if (!j) {
        (void)stop(why, why_max, "no command on another system's files runs at this terminal");
        return MON_COMMAND_NOT_SUPPORTED;
    }
    if (j->state != JOB_ENDED) return MON_COMMAND_REMOTE;
    if (j->failed) r = stop(why, why_max, j->why);
    else if (j->unknown_system) {
        char text[MON_ERROR_TEXT_MAX], line[MON_ERROR_TEXT_MAX + 8];
        (void)snprintf(line, sizeof line, "\r\n\r\n%s\r\n", mon_error_text(0266u, text, sizeof text));
        put(put_ctx, line);
        r = 0;
    }
    else if (j->limit_hit)
        r = stop(why, why_max, j->kind == KIND_LIST ? "a remote listing that did not end in 10 minutes"
                                                    : "a remote COPY-FILE that did not end in 10 minutes");
    else if (j->kind == KIND_LIST) r = list_end(j, put, put_ctx, why, why_max);
    else r = copy_end(j, why, why_max);
    job_free(j);
    return r == 0 ? MON_COMMAND_DONE : MON_COMMAND_NOT_SUPPORTED;
}

static void hook_drop(MonSession *s)
{
    Job *j = job_of(s);
    if (!j) return;
    if (j->state == JOB_RUN) {
        /* The client tears down and calls done; job_step frees the job then. */
        j->abandoned = true;
        j->session = NULL;
        (void)fa_client_cancel(&j->client, s_host.now(s_host.ctx));
        return;
    }
    job_free(j);
}

void mon_fa_client_step(void)
{
    uint32_t now;
    if (!s_host_set) return;
    now = s_host.now(s_host.ctx);
    for (size_t i = 0; i < MON_FA_CLIENT_JOBS; i++)
        if (s_jobs[i].state != JOB_FREE) job_step(&s_jobs[i], now);
}

size_t mon_fa_client_jobs(void)
{
    size_t n = 0;
    for (size_t i = 0; i < MON_FA_CLIENT_JOBS; i++)
        if (s_jobs[i].state != JOB_FREE) n++;
    return n;
}

void mon_fa_client_set_host(const MonFaClientHost *host)
{
    static const MonCommandRemoteFiles hooks = {hook_start, hook_poll, hook_drop};
    if (host && host->reach && host->now) {
        s_host = *host;
        s_host_set = true;
        mon_command_set_remote_files(&hooks);
        return;
    }
    /* The links go with the host: a client still on a node is taken off it, and every job ends.
     * A terminal still waiting gets "the links ... were taken away" (mon_command.c). */
    for (size_t i = 0; i < MON_FA_CLIENT_JOBS; i++) {
        Job *j = &s_jobs[i];
        if (j->state == JOB_RUN && j->client.base.attached && j->client.base.node)
            (void)xmsg_node_detach(j->client.base.node, &j->client.base);
        if (j->state != JOB_FREE) job_free(j);
    }
    memset(&s_host, 0, sizeof s_host);
    s_host_set = false;
    mon_command_set_remote_files(NULL);
}

void mon_fa_client_set_host_from_services(void)
{
    mon_fa_client_set_host((const MonFaClientHost *)mon_host_services()->fa_client);
}
