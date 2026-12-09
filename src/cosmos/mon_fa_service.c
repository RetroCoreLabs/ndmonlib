/*
 * mon_fa_service.c - the COSMOS file server hosted on ndmonlib's XMSG kernel (mon_fa_service.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * Sources: libxmsg extras/docs/cosmos/file-server-design.md (sections 4.1, 5, 7), fa_server.h,
 * fa_server_xmsg.h (the frame form), the xmsg-decode skill (named port, session port), and the five
 * captures in libxmsg extras/tests/vectors/fa_*.h. Where a choice below was not measured, the
 * comment says so and BUGS.md M90 lists it.
 */
#include "mon_fa_service.h"

#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_log.h"
#include "mon_password.h"

/* XROUT's answers are read into this. */
#define SVC_BUFFER 128u

static int stop_with(MonFaService *s, const char **why, const char *fmt, const char *what, int st) {
    (void)snprintf(s->stop_text, sizeof s->stop_text, fmt, what, st);
    *why = s->stop_text;
    return MON_FA_STOP;
}

/* A storage case not measured: the job is never finished (no answer goes to the client) and the
 * service stops with the text. */
static int storage_stop(MonFaService *s, const char *text) {
    if (!s->stop) {
        (void)snprintf(s->stop_text, sizeof s->stop_text, "*FA-SERVER: %s (BUGS.md M90)", text);
        s->stop = s->stop_text;
    }
    return FA_STORAGE_PENDING;
}

/* A case not built inside one conversation: that conversation ends by name (after_server closes its
 * file and session port and gives its seat back) and the server goes on serving the others. What a
 * real *FA-SERVER answers to such a request is not known: RetroIO's server answers an error of its
 * own choosing, which libxmsg's design doc section 7 lists as not to be copied as fact. So no answer is
 * made up; the client gets none for that conversation, as before, but the other clients are served
 * (nd-lang d100-copy-cosmos-fa-2026-12-09.md: one open stopped the whole server). BUGS.md M90. */
static int conversation_end(MonFaSeatCarrier *c, const char *text) {
    if (!c->ending) {
        (void)snprintf(c->end_text, sizeof c->end_text, "*FA-SERVER: %s (BUGS.md M90)", text);
        c->ending = true;
    }
    return FA_STORAGE_PENDING;
}

/* ---- the carrier: cosmos::server's deliver ------------------------------------------------ */

/* carrier_ref is the client's magic number (fa_server_letter was given it, so a repeated letter
 * from the same client port and word finds its seat); the seat's session port is in carrier[seat]. */
static void deliver(void *ctx, uint32_t carrier_ref, unsigned seat, const uint8_t *body, size_t len) {
    MonFaService *s = (MonFaService *)ctx;
    if (seat >= MON_FA_SEATS || s->carrier[seat].port == 0u || s->carrier[seat].client_magic != carrier_ref) {
        if (!s->stop) {
            (void)snprintf(s->stop_text, sizeof s->stop_text,
                           "*FA-SERVER: a message for seat %u with no session port (BUGS.md M90)", seat);
            s->stop = s->stop_text;
        }
        return;
    }
    MonFaSeatCarrier *c = &s->carrier[seat];
    const uint16_t port = c->port;
    uint16_t msg = 0;
    uint32_t written = 0;
    /* A buffer of exactly the message's length: XMCSM is the buffer size (mon_xmsg.h), and every
     * frame D102 sent carried its body length there (fa_server_xmsg.h). */
    int st = mon_xmsg_get(s->k, MON_FA_TASK, (uint32_t)len, &msg);
    if (st == 1) st = mon_xmsg_write(s->k, MON_FA_TASK, 0u, body, (uint32_t)len, 0, &written);
    if (st == 1 && written != len) st = 0;
    /* XFSEC: role 84h on the wire, as every D102 file-access frame (fa_server_xmsg.h). */
    if (st == 1) st = mon_xmsg_send(s->k, MON_FA_TASK, MON_XF_OPT_SEC, c->client_magic, port);
    if (st != 1 && !s->stop) {
        (void)snprintf(s->stop_text, sizeof s->stop_text,
                       "*FA-SERVER: sending a %u-byte message from port %u gave %d: %s", (unsigned)len,
                       (unsigned)port, st, mon_xmsg_why(s->k));
        s->stop = s->stop_text;
        return;
    }
    if (len >= 2u && body[0] == (uint8_t)(FA_TYPE_CLOSE >> 8) && body[1] == (uint8_t)(FA_TYPE_CLOSE & 0xFFu))
        c->close_after_send = true;
}

/* ---- the storage, on the file layer ------------------------------------------------------- */

/* The open file's record, or NULL. */
static OpenFileEntry *open_entry(const MonFaSeatCarrier *c) {
    if (c->file_number == 0) return NULL;
    OpenFileEntry *e = mon_file_table_get(c->file_number);
    return (e && e->in_use) ? e : NULL;
}

static int job_check_user(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    char why[160];
    /* The user as SINTRAN reads a user name in a file spec: a unique start of a name is that user.
     * The listing capture reserves "SYS" and D102 accepted it (libxmsg test_cosmos_server.c k_list). */
    char user[FA_SERVER_NAME_MAX];
    const int ur = mon_file_user_resolve(job->user, user, sizeof user, why, sizeof why);
    if (ur == 047) return conversation_end(c, "a reserve for a user USERS.JSON does not name: the answer is not in "
                                          "the captures");
    if (ur != 0) return conversation_end(c, "a reserve for a user name that fits several users, or USERS.JSON could "
                                        "not be read");
    MonPasswordValues v;
    memset(&v, 0, sizeof v);
    const int rc = mon_password_read(user, &v, why, sizeof why);
    if (rc == MON_PASSWORD_NO_USER) return conversation_end(c, "a reserve for a user USERS.JSON does not name: the "
                                                           "answer is not in the captures");
    if (rc != MON_PASSWORD_OK) return conversation_end(c, "a reserve: USERS.JSON could not be read");
    if (v.has_hash && !v.has_word) {
        mon_password_wipe(&v, sizeof v);
        return conversation_end(c, "a reserve for a user with a password hash and no SINTRAN word: the folded "
                               "word cannot be checked against a hash");
    }
    const uint16_t word = v.has_word ? v.word : 0u;
    mon_password_wipe(&v, sizeof v);
    if (job->password != word) {
        mon_password_wipe(&job->password, sizeof job->password);
        return conversation_end(c, "a reserve with a wrong password: the answer is not in the captures");
    }
    /* The files are opened as the reserved user. A log-in of the user entry (its enter count) is not
     * made: whether the real file server counts one is not measured. */
    mon_session_init(&c->session);
    if (mon_session_switch_user(&c->session, user) != MON_PASSWORD_OK)
        return conversation_end(c, "a reserve: the user could not be set");
    c->session_ready = true;
    return FA_STORAGE_DONE;
}

static int job_open(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    if (!c->session_ready) return conversation_end(c, "an open before a reserve: not in the captures");
    if (c->file_number != 0) return conversation_end(c, "an open while a file is open: not in the captures");
    uint8_t access;
    /* The token on the request (D761 in fa_envelope.h; D77E, D79B, D761 on read opens of one command in
     * d100-copy-cosmos-fa-2026-12-09.md) is not read here: nothing found gives it a meaning.
     * Read or write comes from field 3 and the quotes around the name, never from the character after
     * the apostrophe. That character was 'T' and 'U' on captured reads, 'W' on the captured write
     * (libxmsg extras/tests/vectors/fa_*.h), 'V', 'E' and '2' against libxmsg's server
     * (file-server-design.md section 5.4) and 'L', 'L', 'C', 'H' on four read opens of one command form
     * from a private D100 copy (nd-lang d100-copy-cosmos-fa-2026-12-09.md): it varies on opens of the
     * same kind, so it does not choose the access. RetroIO's file server reads it the same way
     * (RetroIO src/RetroIO.Protocols.Xmsg/src/Fa/FaOpenFileCodec.cs:87-92: the byte after the
     * apostrophe is an unused tail, discarded; :125-130: write only when field 3 = 0001), its tests use
     * the captured read open with 'T' and no field 3 as a read and the write open with field 3 = 0001
     * as a write (tests/FaOpenFileCodecTests.cs:37-46, :61-69), and a real D100 read a 12690-byte file
     * off that server and wrote it back byte for byte on 2026-08-06 (FaServer.cs:49-53,
     * FaOperation.cs:184-188; imported into RetroIO in 209c02c4). What the character means to SINTRAN
     * is still not known (libxmsg BUGS.md C1).
     * The two forms seen: no quotes and no field 3 is a read, quotes and field 3 = 0001 is a create and
     * write. The file layer's access code is this emulator's choice: random read for the read, random
     * read or write for the write, as the client moves whole 2048-byte blocks by number. Any other
     * mix was not seen and ends that one conversation by name. */
    if (!job->create && job->open_option == 0u)
        access = ACCESS_RAND_READ;
    else if (job->create && job->open_option == 1u)
        access = ACCESS_RAND_RDWR;
    else {
        char t[200];
        (void)snprintf(t, sizeof t, "an open %s with field 3 %u: not in the captures",
                       job->create ? "in quotes" : "with no quotes", (unsigned)job->open_option);
        return conversation_end(c, t);
    }
    /* The user in front of the name, "(SYSTEM)RCLIVE:TXT" (libxmsg 6845ac2 splits it into job->user;
     * file-server-design.md section 5.4: D100's COPY-FILE named the user it had reserved). The files are
     * opened as the reserved user, so a name with that user is opened as it is; another user's file
     * through this seat was not seen and stops by name. */
    if (job->user[0] != '\0') {
        char named[FA_SERVER_NAME_MAX];
        char why[160];
        const int ur = mon_file_user_resolve(job->user, named, sizeof named, why, sizeof why);
        if (ur != 0) return conversation_end(c, "an open naming a user USERS.JSON does not name, or several: not measured");
        if (strcmp(named, c->session.user) != 0)
            return conversation_end(c, "an open naming another user than the reserved one: not measured");
    }
    char name[FA_SERVER_NAME_MAX + 2];
    char type[FA_SERVER_NAME_MAX];
    const char *colon = strchr(job->name, ':');
    if (!colon || colon == job->name || strchr(colon + 1, ':')) return conversation_end(c, "an open of a name with no single ':TYPE'");
    const size_t nl = (size_t)(colon - job->name);
    if (job->create) (void)snprintf(name, sizeof name, "\"%.*s\"", (int)nl, job->name);
    else (void)snprintf(name, sizeof name, "%.*s", (int)nl, job->name);
    (void)snprintf(type, sizeof type, "%s", colon + 1);
    const int rc = mon_file_open(name, type, access);
    if (rc > 0) {
        OpenFileEntry *e = mon_file_table_get(rc);
        uint32_t size = 0;
        if (!e || mon_file_size(e, &size) != 0) {
            (void)mon_file_close(rc);
            return conversation_end(c, "an open: the file's length could not be read");
        }
        c->file_number = rc;
        job->file_number = (uint16_t)rc;
        job->length = size;
        return FA_STORAGE_DONE;
    }
    if (rc <= MON_OPEN_NO_RIGHT_BASE && rc > MON_OPEN_NO_RIGHT_BASE - 01000) {
        /* the access word refused it: the SINTRAN error number (mon_file_table.h). Not in the captures
         * as a file-server answer; the number passes on unchanged as fa_server.h says. */
        job->error = (uint16_t)(MON_OPEN_NO_RIGHT_BASE - rc);
        return FA_STORAGE_DONE;
    }
    if (rc == -056) {
        /* 056B No such file name: the refused-open capture, answered 002Eh (46). */
        job->error = 056u;
        return FA_STORAGE_DONE;
    }
    char t[200];
    (void)snprintf(t, sizeof t, "an open of %s that the file layer answered %d: not in the captures", job->name, rc);
    return conversation_end(c, t);
}

static int job_read(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    OpenFileEntry *e = open_entry(c);
    if (!e) return conversation_end(c, "a read with no file open");
    uint32_t size = 0;
    if (mon_file_size(e, &size) != 0) return conversation_end(c, "a read: the file's length could not be read");
    /* The read capture reads blocks 0 to 8 of a 17905-byte file and nothing past its end; a block
     * past the end is not in the captures. */
    if ((uint64_t)job->value * FA_BLOCK_SIZE >= size) return conversation_end(c, "a read of a block past the end of the file");
    const int rc = mon_file_read_block(e, job->value, job->block, FA_BLOCK_SIZE);
    if (rc != 0) return conversation_end(c, "a read: the file layer gave an error");
    return FA_STORAGE_DONE;
}

static int job_write(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    OpenFileEntry *e = open_entry(c);
    if (!e) return conversation_end(c, "a write with no file open");
    const int rc = mon_file_write_block(e, job->value, job->block, FA_BLOCK_SIZE);
    if (rc != 0) return conversation_end(c, "a write: the file layer gave an error");
    c->wrote = true;
    return FA_STORAGE_DONE;
}

static int job_set_end(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    OpenFileEntry *e = open_entry(c);
    if (!e) return conversation_end(c, "a set end of file with no file open");
    /* As 73B SetMaxBytes: the length is recorded and the close cuts the host file to it. */
    e->object_entry.bytes_in_file = job->value;
    e->max_bytes_set = true;
    return FA_STORAGE_DONE;
}

static int job_close(MonFaService *s, MonFaSeatCarrier *c) {
    if (c->file_number == 0) return conversation_end(c, "a close with no file open");
    const OpenFileEntry *e = open_entry(c);
    char path[sizeof e->host_path] = "";
    if (e) memcpy(path, e->host_path, sizeof path);
    const bool wrote = c->wrote;
    const int rc = mon_file_close(c->file_number);
    c->file_number = 0;
    c->wrote = false;
    if (rc != 0) return conversation_end(c, "a close: the file layer gave an error");
    /* A file the server wrote keeps its pages in its side file (the owner's rule 2026-12-09, BUGS.md
     * M90): its bytes rounded up to whole 2048-byte pages, read back by the directory walk and the
     * directory entry's page count (mon_file_host_pages). Taken after the close, which cuts the host
     * file to the length the client set. */
    if (wrote) {
        char why[300];
        if (path[0] == '\0') return conversation_end(c, "a close: the written file's host path was not kept");
        if (mon_file_store_pages(path, why, sizeof why) != 0) {
            mon_log(MON_LOG_WARN, "*FA-SERVER: %s", why);
            return conversation_end(c, "a close: the pages of the written file could not be stored");
        }
    }
    return FA_STORAGE_DONE;
}

/* The 42-byte directory entry, a remote MON 244B GetDirEntry (manual ND-860228.2 Appendix C;
 * libxmsg extras/tests/vectors/fa_stat_d102_d100.h, the reply at 2.552 s). The client reads only the
 * directory name, bytes 10 onwards up to the first ' or 16 bytes: NDInsight
 * SINTRAN/XMSG/DOC/CARVE-FA-GETDIRENTRY-CLIENT-USE-2026-12-09.md section 7 (the File-User's routine
 * 034540 and its byte loop 041145, L-VSX-500 carve). So the owner decided (2026-12-09, BUGS.md M90):
 *  - bytes 0-9, the head (D0 01 02 40 00 00 05 40 00 00 from the real D100), 0;
 *  - bytes 10-25 the name PACK-ONE' (the file layer's one directory), the rest of the field 0;
 *  - bytes 26-37, the object, user and bit file pointers, 0: the host has no such files;
 *  - bytes 38-41, the unreserved pages, a ceiling of 1 GB (524288 pages of 2048 bytes) less the
 *    pages all files of the root hold (mon_file_pages_used), high word first as in the capture
 *    (00003FD2).
 * Only directory index 0 exists. */
#define FA_DIRECTORY_CEILING_PAGES 524288u

static int job_directory(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    (void)s;
    static const char name[] = "PACK-ONE'";
    char why[300];
    uint32_t used = 0;
    if (job->value != 0u) return conversation_end(c, "the 42-byte directory entry of a directory index other than 0: the file layer has one directory");
    if (mon_file_pages_used(&used, why, sizeof why) != 0) {
        mon_log(MON_LOG_WARN, "*FA-SERVER: %s", why);
        return conversation_end(c, "the 42-byte directory entry: the pages the files hold are not known");
    }
    if (used > FA_DIRECTORY_CEILING_PAGES)
        return conversation_end(c, "the 42-byte directory entry: the files hold more than the 1 GB ceiling");
    const uint32_t free_pages = FA_DIRECTORY_CEILING_PAGES - used;
    memset(job->entry, 0, 42u);
    memcpy(&job->entry[10], name, sizeof name - 1u);
    job->entry[38] = (uint8_t)(free_pages >> 24);
    job->entry[39] = (uint8_t)(free_pages >> 16);
    job->entry[40] = (uint8_t)(free_pages >> 8);
    job->entry[41] = (uint8_t)free_pages;
    return FA_STORAGE_DONE;
}

static int job_file_info(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    if (c->file_number == 0) return conversation_end(c, "file information with no file open");
    char why[160];
    /* The object entry 41B gives (mon_file_object_entry): what the file layer keeps. It is not the
     * real server's entry byte for byte (BUGS.md M90, M48). */
    if (mon_file_object_entry(c->file_number, job->entry, why, sizeof why) != 0)
        return conversation_end(c, "file information: the object entry could not be made");
    return FA_STORAGE_DONE;
}

/* The directory walk, one file a request (LIST-FILES, FILE-STATISTICS; libxmsg
 * extras/tests/vectors/fa_list_d100_d102.h and fa_stat_d102_d100.h). The request's index is the
 * first object index to look at, FFFFh the start (answered 0000); the reply names the next file
 * at or after it (0029 answered 002A); after the last the error 197 (C5h). The name is empty (every
 * file, LIST-FILES) or a whole NAME:TYPE (FILE-STATISTICS) in the captures; a name that is the
 * start of others was not captured and ends the conversation by name. */
static int job_next_entry(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    (void)s;
    char user[64], why[300];
    size_t count = 0, i;
    const uint32_t from = job->value == 0xFFFFu ? 0u : job->value;
    if (job->user[0] == '\0') return conversation_end(c, "a walk with no user: not captured");
    if (mon_file_user_resolve(job->user, user, sizeof user, why, sizeof why) != 0)
        return conversation_end(c, "a walk for a user name that names no one user: not captured");
    if (job->name[0] != '\0' && (strchr(job->name, ':') == NULL || strpbrk(job->name, "*;") != NULL))
        return conversation_end(c, "a walk name that is not a whole NAME:TYPE: not captured");
    MonFileListEntry *list = malloc(sizeof *list * 4096u);
    if (!list) return storage_stop(s, "no memory for the walk");
    if (mon_file_list(user, "", "", list, 4096u, &count, why, sizeof why) != 0) {
        free(list);
        mon_log(MON_LOG_WARN, "*FA-SERVER: %s", why);
        return conversation_end(c, "the walk: the file layer could not list the user's files");
    }
    for (i = 0; i < count; i++) {
        if (list[i].object_index < from) continue;
        if (job->name[0] != '\0' && strcasecmp(list[i].name_type, job->name) != 0) continue;
        break;
    }
    if (i == count) {
        free(list);
        job->error = FA_ERR_END_OF_DIRECTORY;
        return FA_STORAGE_DONE;
    }
    unsigned di = 0, ui = 0;
    const int known = mon_config_get_user_index(user, &di, &ui);
    if (!known || mon_file_walk_entry(user, list[i].name_type, job->entry, why, sizeof why) != 0) {
        free(list);
        if (!known) return conversation_end(c, "the walk: the user has no user index");
        return conversation_end(c, why);
    }
    job->user_index = (uint16_t)ui;
    job->object_index = (uint16_t)list[i].object_index;
    free(list);
    return FA_STORAGE_DONE;
}

/* User number value by name: user 0 answered SYSTEM on D102 and D100 (fa_list and fa_stat). The
 * request names no directory; the file layer has the one directory PACK-ONE, so the number is
 * looked up there, and only when every user of USERS.JSON is in directory 0. */
static int job_user(MonFaService *s, MonFaSeatCarrier *c, FaServerJob *job) {
    (void)s;
    char name[64];
    unsigned di = 0, ui = 0;
    for (size_t at = 0; mon_config_get_user_at(at, name, sizeof name) == 1; at++)
        if (!mon_config_get_user_index(name, &di, &ui) || di != 0u)
            return conversation_end(c, "a user name by number: a user of USERS.JSON with no index or in "
                                       "another directory than 0, so the lone number does not name one user");
    if (job->value > 255u || mon_config_get_user_name(0u, job->value, name, sizeof name) != MON_USER_NAME_FOUND)
        return conversation_end(c, "a user name by number: no user has that number (the answer was not captured)");
    if (strlen(name) > 16u) return conversation_end(c, "a user name by number: a name over 16 characters");
    for (size_t k = 0; name[k]; k++) name[k] = (char)toupper((unsigned char)name[k]);
    memcpy(job->found_name, name, strlen(name) + 1u);
    return FA_STORAGE_DONE;
}

static int storage_run(void *ctx, FaServerJob *job) {
    MonFaService *s = (MonFaService *)ctx;
    if (job->seat >= MON_FA_SEATS) return storage_stop(s, "a job for a seat out of range");
    MonFaSeatCarrier *c = &s->carrier[job->seat];
    MonSession *before = c->session_ready ? mon_session_serve(&c->session) : NULL;
    int r;
    switch (job->kind) {
    case FA_JOB_CHECK_USER: r = job_check_user(s, c, job); break;
    case FA_JOB_OPEN: r = job_open(s, c, job); break;
    case FA_JOB_FILE_INFO: r = job_file_info(s, c, job); break;
    case FA_JOB_READ: r = job_read(s, c, job); break;
    case FA_JOB_WRITE: r = job_write(s, c, job); break;
    case FA_JOB_SET_END: r = job_set_end(s, c, job); break;
    case FA_JOB_CLOSE: r = job_close(s, c); break;
    case FA_JOB_RELEASE:
        /* The client gives its reservation back; files are closed with their own close request. */
        r = FA_STORAGE_DONE;
        break;
    case FA_JOB_SESSION_END:
        if (c->file_number != 0) r = conversation_end(c, "session finished with a file open: not in the captures");
        else r = FA_STORAGE_DONE;
        c->session_ready = false;
        break;
    case FA_JOB_NEXT_ENTRY: r = job_next_entry(s, c, job); break;
    case FA_JOB_DIRECTORY: r = job_directory(s, c, job); break;
    case FA_JOB_USER: r = job_user(s, c, job); break;
    case FA_JOB_NONE:
    default: r = conversation_end(c, "a job kind not known"); break;
    }
    if (before) (void)mon_session_serve(before);
    return r;
}

/* ---- the service ---------------------------------------------------------------------------- */

int mon_fa_service_start(MonFaService *s, MonXmsg *k, const MonFaServiceConfig *cfg, const char **why) {
    if (!cfg || !cfg->enabled) return MON_FA_OK;
    if (!k) {
        *why = "*FA-SERVER: XMSG is not running";
        return MON_FA_STOP;
    }
    if (s->phase != MON_FA_SVC_STOPPED) {
        *why = "*FA-SERVER: started while it runs";
        return MON_FA_STOP;
    }
    if (cfg->token == 0u || cfg->first_conversation == 0u) {
        *why = "*FA-SERVER: no token or first conversation number set (BUGS.md M90)";
        return MON_FA_STOP;
    }
    /* The next conversation number of the last run (0 in a record never started). A restart goes on
     * from it, so a number a client of the last run may still hold is not given again (two
     * conversations both had 0042 in d100-copy-cosmos-fa-2026-12-09.md). A real server counts up across
     * conversations (0042..0045 over sessions on different days, RetroIO FaServer
     * NextConnectionNumber); across its own restart was not measured. */
    const uint16_t carried = s->server.next_conversation;
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    s->k = k;
    FaServerConfig sc;
    memset(&sc, 0, sizeof sc);
    sc.seats = s->seats;
    sc.seat_count = MON_FA_SEATS;
    sc.storage.ctx = s;
    sc.storage.run = storage_run;
    sc.deliver = deliver;
    sc.deliver_ctx = s;
    sc.first_conversation = cfg->first_conversation;
    sc.token = cfg->token;
    if (!fa_server_init(&s->server, &sc)) {
        *why = "*FA-SERVER: cosmos::server refused its set-up";
        return MON_FA_STOP;
    }
    if (carried > s->server.next_conversation) s->server.next_conversation = carried;
    int st = mon_xmsg_open(k, MON_FA_TASK, &s->port);
    if (st != 1) return stop_with(s, why, "*FA-SERVER: %s gave %d", "XFOPN", st);
    /* XSNAM *FA-SERVER: serial 0, service 102B, the length of the parameters, parameter -1 the name
     * (the letter of XMP-100-1-B02 XMPOPNM, mon_xrout.c). How the real file server names itself was
     * not traced. */
    static const uint8_t nam[16] = {0x00, 0x42, 0x00, 0x0C, 0xFF, 0x0A, '*', 'F', 'A', '-', 'S', 'E', 'R', 'V', 'E', 'R'};
    uint16_t msg = 0;
    uint32_t written = 0;
    st = mon_xmsg_get(k, MON_FA_TASK, SVC_BUFFER, &msg);
    if (st == 1) st = mon_xmsg_write(k, MON_FA_TASK, 0u, nam, sizeof nam, 0, &written);
    if (st == 1) st = mon_xmsg_send_xrout(k, MON_FA_TASK, 0u, s->port);
    if (st != 1) return stop_with(s, why, "*FA-SERVER: %s gave %d", "the XSNAM letter", st);
    s->phase = MON_FA_SVC_WAIT_NAME;
    return MON_FA_OK;
}

void mon_fa_service_stop(MonFaService *s) {
    if (s->phase == MON_FA_SVC_STOPPED || !s->k) return;
    for (unsigned i = 0; i < MON_FA_SEATS; i++) {
        MonFaSeatCarrier *c = &s->carrier[i];
        if (c->file_number != 0) (void)mon_file_close(c->file_number);
        if (c->port != 0u) (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)c->port);
        memset(c, 0, sizeof *c);
    }
    if (s->port != 0u) (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)s->port);
    s->port = 0u;
    s->phase = MON_FA_SVC_STOPPED;
}

unsigned mon_fa_service_ended(const MonFaService *s, const char **text) {
    if (text) *text = s->ended_text;
    return s->ended;
}

uint16_t mon_fa_service_seat_port(const MonFaService *s, unsigned seat) {
    return seat < MON_FA_SEATS ? s->carrier[seat].port : 0u;
}

/* Take the current message of the task into b (at most max bytes): 1, or a stop. */
static int read_current(MonFaService *s, uint8_t *b, uint32_t max, uint32_t *n, const char **why) {
    const int st = mon_xmsg_read(s->k, MON_FA_TASK, b, max, 0, n);
    (void)mon_xmsg_release(s->k, MON_FA_TASK);
    if (st != 1) return stop_with(s, why, "*FA-SERVER: %s gave %d", "XFREA", st);
    return 1;
}

/* After cosmos::server ran: a stop it hit, and session ports whose close went out. */
static int after_server(MonFaService *s, const char **why) {
    if (s->stop) {
        *why = s->stop;
        return MON_FA_STOP;
    }
    for (unsigned i = 0; i < MON_FA_SEATS; i++) {
        MonFaSeatCarrier *c = &s->carrier[i];
        if (!c->ending) continue;
        const uint16_t conv = s->seats[i].conversation;
        if (c->file_number != 0) (void)mon_file_close(c->file_number);
        /* A later message to the closed port stops by name in the network layer (BUGS.md M79). */
        if (c->port != 0u) (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)c->port);
        fa_server_forget(&s->server, i);
        (void)snprintf(s->ended_text, sizeof s->ended_text, "conversation %04X ended: %s", (unsigned)conv,
                       c->end_text);
        s->ended++;
        mon_log(MON_LOG_WARN, "%s", s->ended_text);
        memset(c, 0, sizeof *c);
    }
    for (unsigned i = 0; i < MON_FA_SEATS; i++) {
        MonFaSeatCarrier *c = &s->carrier[i];
        if (!c->close_after_send) continue;
        (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)c->port);
        memset(c, 0, sizeof *c);
    }
    return MON_FA_OK;
}

static int serve_letter(MonFaService *s, uint32_t sender, const char **why) {
    uint8_t b[MON_XMSG_MAX_MSG];
    uint32_t n = 0;
    if (read_current(s, b, sizeof b, &n, why) != 1) return MON_FA_STOP;
    if (!fa_server_is_letter(b, n)) {
        *why = "*FA-SERVER: a routed letter that is not a file-access connect letter: not measured (BUGS.md M90)";
        return MON_FA_STOP;
    }
    /* The session port, opened before the letter is given, so the confirm goes from it. */
    uint16_t port = 0;
    int st = mon_xmsg_open(s->k, MON_FA_TASK, &port);
    if (st != 1) return stop_with(s, why, "*FA-SERVER: %s gave %d", "XFOPN of a session port", st);
    /* The seat cosmos::server takes for a new letter is its first free one (fa_server.c
     * fa_server_letter): the port is put there before the call. */
    unsigned chosen = MON_FA_SEATS;
    for (unsigned i = 0; i < MON_FA_SEATS; i++)
        if (!s->seats[i].used) {
            chosen = i;
            break;
        }
    if (chosen == MON_FA_SEATS || s->carrier[chosen].port != 0u) {
        (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)port);
        *why = "*FA-SERVER: a letter with every seat taken: not measured (BUGS.md M90)";
        return MON_FA_STOP;
    }
    MonFaSeatCarrier *c = &s->carrier[chosen];
    c->port = port;
    c->client_magic = sender;
    const int seat = fa_server_letter(&s->server, sender, b, n);
    if (seat != (int)chosen) {
        /* A repeated letter (answered on its own seat's port) or a refused one: the new port is not
         * used. A repeated letter is not in the captures either. */
        (void)mon_xmsg_close(s->k, MON_FA_TASK, (int32_t)port);
        memset(c, 0, sizeof *c);
        if (seat < 0) {
            *why = "*FA-SERVER: cosmos::server refused the letter (malformed or no seat): not measured (BUGS.md M90)";
            return MON_FA_STOP;
        }
    }
    return after_server(s, why);
}

int mon_fa_service_run(MonFaService *s, const char **why) {
    if (s->phase == MON_FA_SVC_STOPPED || !s->k) return MON_FA_OK;
    MonXmsg *k = s->k;
    uint8_t b[MON_XMSG_MAX_MSG];
    uint32_t n = 0;
    if (s->phase == MON_FA_SVC_WAIT_NAME) {
        MonXmsgReceived r;
        memset(&r, 0, sizeof r);
        const int type = mon_xmsg_receive(k, MON_FA_TASK, 0u, s->port, &r);
        if (type == 0) return MON_FA_OK;
        if (type != MON_XM_ROU) return stop_with(s, why, "*FA-SERVER: %s (type %d)", "XROUT's answer to XSNAM", type);
        if (read_current(s, b, SVC_BUFFER, &n, why) != 1) return MON_FA_STOP;
        static const uint8_t ok[4] = {0x00, 0x00, 0x00, 0x00};
        if (n != 4u || memcmp(b, ok, 4u) != 0) {
            /* XRDDF (another port holds the name, a real file server) or another status */
            (void)snprintf(s->stop_text, sizeof s->stop_text,
                           "*FA-SERVER: XROUT answered XSNAM with status %u (3: another port holds the name)",
                           n >= 2u ? (unsigned)b[1] : 0u);
            *why = s->stop_text;
            return MON_FA_STOP;
        }
        s->phase = MON_FA_SVC_SERVING;
    }
    /* The named port: connect letters. */
    for (;;) {
        MonXmsgReceived r;
        memset(&r, 0, sizeof r);
        const int type = mon_xmsg_receive(k, MON_FA_TASK, 0u, s->port, &r);
        if (type == 0) break;
        if (type != MON_XM_ROU) {
            (void)mon_xmsg_release(k, MON_FA_TASK);
            return stop_with(s, why, "*FA-SERVER: %s of type %d on the named port: not measured (BUGS.md M90)",
                             "a message", type);
        }
        if (serve_letter(s, r.sender_magic, why) != MON_FA_OK) return MON_FA_STOP;
    }
    /* The session ports: requests, short acks, data messages, session finished. */
    for (unsigned i = 0; i < MON_FA_SEATS; i++) {
        for (;;) {
            const uint16_t port = s->carrier[i].port;
            if (port == 0u) break;
            MonXmsgReceived r;
            memset(&r, 0, sizeof r);
            const int type = mon_xmsg_receive(k, MON_FA_TASK, 0u, port, &r);
            if (type == 0) break;
            if (type != MON_XM_TNO) {
                (void)mon_xmsg_release(k, MON_FA_TASK);
                return stop_with(s, why, "*FA-SERVER: %s of type %d on a session port: not measured (BUGS.md M90)",
                                 "a message", type);
            }
            if (r.sender_magic != s->carrier[i].client_magic) {
                (void)mon_xmsg_release(k, MON_FA_TASK);
                *why = "*FA-SERVER: a message on a session port from another port than the client's: not measured "
                       "(BUGS.md M90)";
                return MON_FA_STOP;
            }
            if (read_current(s, b, sizeof b, &n, why) != 1) return MON_FA_STOP;
            fa_server_message(&s->server, b, n);
            if (after_server(s, why) != MON_FA_OK) return MON_FA_STOP;
        }
    }
    return MON_FA_OK;
}
