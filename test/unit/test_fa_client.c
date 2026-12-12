/*
 * test_fa_client.c - the COSMOS file-access client side of the commands (src/cosmos/mon_fa_client.h,
 * BUGS.md M91): the remote name forms, and LIST-FILES D102(SYS). played against the captured
 * D102 file server of libxmsg extras/tests/vectors/fa_list_d100_d102.h (RetroIO
 * DOC/captures/FA-READ-WRITE-2026-08-04/capture-list-files.txt, a D100 client listing user SYS on
 * D102, 49 files).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_command_priv.h"
#include "mon_config.h"
#include "mon_fa_client.h"
#include "ndmon/mon_command.h"
#include "test_utils.h"
#include "ndmon/mon_file_table.h"

#include "libcosmos/fa/fa_client.h"
#include "libxmsg/xmsg/xmsg_node.h"
#include "pair/test_pair.h"
#include "vectors/fa_list_d100_d102.h"
#include "vectors/fa_read_d100_d102.h"
#include "libcosmos/fa/fa_envelope.h"
#include <sys/stat.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_LIST (sizeof k_fa_list_events / sizeof k_fa_list_events[0])
#define N_READ (sizeof k_fa_read_events / sizeof k_fa_read_events[0])

/* The capture being played, and how many of its first client messages are compared byte for byte. */
static const FaVectorEvent *s_ev = k_fa_list_events;
static size_t s_n = N_LIST;
static size_t s_compare = 4u;
#define SERVER_PORT 0x05B9u /* the session port the server answers from (any word) */

/* ---- the remote name forms ------------------------------------------------------------------ */

static void name_forms(void)
{
    MonFaRemoteName nm;
    char why[200];

    /* What the owner typed in sintranx (after the capitals): LIST-FILES D100(SYS). */
    check(mon_fa_remote_name("D100(SYS).", &nm, why, sizeof why) == MON_FA_NAME_REMOTE, "D100(SYS). is remote");
    check(strcmp(nm.system, "D100") == 0 && strcmp(nm.user, "SYS") == 0 && nm.file[0] == '\0' && !nm.create,
          "D100(SYS). is system D100, user SYS, every file");
    check(mon_fa_remote_name("D100(SYSTEM).SINTRAN:DATA", &nm, why, sizeof why) == MON_FA_NAME_REMOTE &&
              strcmp(nm.file, "SINTRAN:DATA") == 0 && !nm.create,
          "D100(SYSTEM).SINTRAN:DATA, the FILE-STATISTICS form");
    check(mon_fa_remote_name("D102(SYSTEM).\"NEWNAME:DATA\"", &nm, why, sizeof why) == MON_FA_NAME_REMOTE &&
              strcmp(nm.file, "NEWNAME:DATA") == 0 && nm.create,
          "D102(SYSTEM).\"NEWNAME:DATA\" creates");
    /* The two forms a private D100 copy took (d100-copy-cosmos-fa-2026-12-09.md 2a, 2b) */
    check(mon_fa_remote_name("D19999.\"(SYSTEM)RCLIVE:TXT\"", &nm, why, sizeof why) == MON_FA_NAME_REMOTE &&
              strcmp(nm.system, "D19999") == 0 && strcmp(nm.user, "SYSTEM") == 0 &&
              strcmp(nm.file, "RCLIVE:TXT") == 0 && nm.create,
          "D19999.\"(SYSTEM)RCLIVE:TXT\" creates");
    check(mon_fa_remote_name("D19999.(SYSTEM)SXFILE:TXT", &nm, why, sizeof why) == MON_FA_NAME_REMOTE &&
              strcmp(nm.file, "SXFILE:TXT") == 0 && !nm.create,
          "D19999.(SYSTEM)SXFILE:TXT");
    /* Local names */
    check(mon_fa_remote_name("(SYSTEM)X:TXT", &nm, why, sizeof why) == MON_FA_NAME_LOCAL, "(SYSTEM)X:TXT is local");
    check(mon_fa_remote_name("ABC:DATA", &nm, why, sizeof why) == MON_FA_NAME_LOCAL, "ABC:DATA is local");
    /* Not measured: stops */
    check(mon_fa_remote_name("D100(SYS)", &nm, why, sizeof why) == MON_FA_NAME_STOP, "D100(SYS) with no dot stops");
    check(mon_fa_remote_name("D100.ABC", &nm, why, sizeof why) == MON_FA_NAME_STOP, "D100.ABC with no user stops");
    check(mon_fa_remote_name("D100(SYS(PW)).", &nm, why, sizeof why) == MON_FA_NAME_STOP, "a password stops");
}

/* ---- two nodes in memory: our client's (100) and the captured server's (102) ----------------- */

static char s_root[64];
static TestPair s_pair;
static TestPairPort s_port_a, s_port_b;
static XmsgNode s_a, s_b;
static uint32_t s_now;
static size_t s_c_seen;     /* client messages that reached the server */
static size_t s_s_next;     /* next event of the capture */
static uint16_t s_client_port;
static int s_mismatch;      /* a client message that differs from the capture */
static int s_compared;

static size_t nth_client_event(size_t nth)
{
    for (size_t i = 0; i < s_n; i++)
        if (s_ev[i].who == 'C' && nth-- == 0) return i;
    return s_n;
}

static int hex_to_bytes(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = strlen(hex) / 2u;
    if (n > cap) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(hex + 2u * i, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return (int)n;
}

static void server_keep(void *ctx, const XmsgDatagram *dg)
{
    (void)ctx;
    size_t i = nth_client_event(s_c_seen);
    s_client_port = dg->sub.src_port;
    /* The letter and the reserve are compared byte for byte: they carry the system, the asker and
     * both users. */
    if (i < s_n && s_c_seen < s_compare) {
        uint8_t want[1100];
        int n = hex_to_bytes(s_ev[i].hex, want, sizeof want);
        /* Past the first apostrophe of the reserve's remote user slot (bytes 55..70) and of a
         * walk's name block (28..89) the real client left what an earlier name had there
         * ("SYS'EM'"); the client writes zeros. Those bytes are taken from ours, as libxmsg's
         * own replay does (extras/tests/test_cosmos_fa.c, check_client_message, mask_residue). */
        if (n == (int)dg->body_len && n > 90 && want[0] == 0x07 && want[1] == 0xF0) {
            size_t from = (want[9] == 0x00 && want[10] == 0x02) ? 55u : 28u;
            size_t to = (from == 55u) ? 71u : 90u;
            int past = 0;
            for (size_t k = from; k < to; k++) {
                if (past) want[k] = dg->body[k];
                past = past || want[k] == 0x27;
            }
        }
        /* The pad byte after the closing F2 00 FF: the real client's was left over (39h), ours
         * is 00 (libxmsg check_client_message, "our pad"). */
        if (n == (int)dg->body_len && n > 4 && want[n - 4] == 0xF2 && want[n - 3] == 0x00 &&
            want[n - 2] == 0xFF && dg->body[n - 1] == 0x00)
            want[n - 1] = 0x00;
        s_compared++;
        if (n != (int)dg->body_len || memcmp(want, dg->body, dg->body_len) != 0) {
            s_mismatch++;
            printf("  client message %zu differs from the capture:\n   ", s_c_seen);
            for (size_t k = 0; k < dg->body_len; k++) printf("%02X", dg->body[k]);
            printf("\n");
        }
    }
    s_c_seen++;
}

static void server_letter(void *ctx, const XmsgDatagram *dg, uint32_t now_ms)
{
    (void)now_ms;
    server_keep(ctx, dg);
}

static int server_send(const uint8_t *body, size_t len)
{
    XmsgSubhdr sub;
    uint8_t *buf;
    size_t cap;
    int rc = xmsg_node_send_begin(&s_b, &buf, &cap);
    if (rc != XMSG_OK) return rc;
    memcpy(buf, body, len);
    memset(&sub, 0, sizeof sub);
    sub.frame_flags = XMSG_FF_CONTROL_BARE; /* as captured: 82/84 */
    sub.role = FA_ROLE_DATA;
    sub.dst_system = 100;
    sub.dst_port = s_client_port;
    sub.src_port = SERVER_PORT;
    sub.xmcsm = (uint16_t)len;
    rc = xmsg_node_send_commit(&s_b, 100, &sub, len, s_now, NULL);
    if (rc != XMSG_OK) xmsg_node_send_cancel(&s_b);
    return rc;
}

static void move_bytes(void)
{
    uint8_t chunk[256];
    size_t n;
    xmsg_node_tick(&s_a, s_now);
    xmsg_node_tick(&s_b, s_now);
    while ((n = test_pair_read(&s_pair, 0, chunk, sizeof chunk)) > 0) xmsg_node_feed(&s_a, chunk, n, s_now);
    while ((n = test_pair_read(&s_pair, 1, chunk, sizeof chunk)) > 0) xmsg_node_feed(&s_b, chunk, n, s_now);
}

/* The host's pump: one millisecond, and every captured server message whose client messages
 * before it have all arrived. */
static uint32_t host_pump(void *ctx)
{
    (void)ctx;
    s_now++;
    move_bytes();
    while (s_s_next < s_n) {
        uint8_t body[1100];
        int len;
        if (s_ev[s_s_next].who == 'C') {
            size_t before = 0;
            for (size_t i = 0; i <= s_s_next; i++)
                if (s_ev[i].who == 'C') before++;
            if (s_c_seen < before) break;
            s_s_next++;
            continue;
        }
        len = hex_to_bytes(s_ev[s_s_next].hex, body, sizeof body);
        if (len < 0 || server_send(body, (size_t)len) != XMSG_OK) break;
        s_s_next++;
    }
    return s_now;
}

static int host_reach(void *ctx, const char *system, XmsgNode **node, uint16_t *peer_node,
                      uint16_t *peer_system)
{
    (void)ctx;
    if (strcmp(system, "NOSUCH") == 0) return -2;   /* not in the routing table */
    if (strcmp(system, "D102") != 0) return -1;
    *node = &s_a;
    *peer_node = 102;
    *peer_system = 102;
    return 1;
}

static uint32_t host_now(void *ctx)
{
    (void)ctx;
    return s_now;
}

static int s_wakes;
static void host_wake(void *ctx)
{
    (void)ctx;
    s_wakes++;
}

static int s_link_down;
static int host_alive(void *ctx, const char *system)
{
    (void)ctx;
    (void)system;
    return !s_link_down;
}

/* What the SINTRAN thread does between calls: the links run one millisecond, then the jobs step. */
static void sintran_thread_turn(void)
{
    (void)host_pump(NULL);
    mon_fa_client_step();
}

/* The terminal's wait: turns until the job's end (at most limit turns). */
static int wait_end(MonCommandLines *lines, char *why, size_t why_max, uint32_t limit)
{
    int r = MON_COMMAND_REMOTE;
    for (uint32_t i = 0; i < limit && r == MON_COMMAND_REMOTE; i++) {
        sintran_thread_turn();
        r = mon_command_remote_poll_lines(lines, why, why_max);
    }
    return r;
}

static void bring_up(void)
{
    XmsgTransportPort ta, tb;
    XmsgNodeConfig cfg;
    XmsgPorts ports;
    XmsgNodeCallbacks cb;

    test_pair_init(&s_pair);
    test_pair_transport(&s_pair, 0, &s_port_a, &ta);
    test_pair_transport(&s_pair, 1, &s_port_b, &tb);
    xmsg_node_config_default(&cfg, 100);
    cfg.lapb.t1_ms = 50;
    cfg.settle_ms = 20;
    memset(&ports, 0, sizeof ports);
    ports.transport = ta;
    memset(&cb, 0, sizeof cb);
    check(xmsg_node_init(&s_a, &cfg, &ports, &cb) == XMSG_OK, "node 100 set up");
    xmsg_node_config_default(&cfg, 102);
    cfg.lapb.t1_ms = 50;
    cfg.settle_ms = 20;
    cfg.reject_closed_ports = false; /* a tap: every datagram comes up unhandled */
    memset(&ports, 0, sizeof ports);
    ports.transport = tb;
    memset(&cb, 0, sizeof cb);
    cb.on_letter = server_letter;
    cb.unhandled = server_keep;
    check(xmsg_node_init(&s_b, &cfg, &ports, &cb) == XMSG_OK, "node 102 set up");
    xmsg_node_link_start(&s_a, s_now);
    xmsg_node_link_start(&s_b, s_now);
    while (!(xmsg_node_is_ready(&s_a) && xmsg_node_is_ready(&s_b)) && s_now < 5000u) {
        s_now++;
        move_bytes();
    }
    check(xmsg_node_is_ready(&s_a) && xmsg_node_is_ready(&s_b), "the link is up");
}

static void listing_from_the_capture(void)
{
    MonFaClientHost host = {NULL, host_reach, host_now, host_wake, host_alive};
    MonCommandLines lines;
    char why[300] = "";
    int r;

    /* With no client in the host a remote name stops by name and prints nothing. */
    mon_fa_client_set_host(NULL);
    memset(&lines, 0, sizeof lines);
    r = mon_command_list_files_to("D102(SYS).,TERMINAL", &lines, why, sizeof why);
    check(r == MON_COMMAND_NOT_SUPPORTED && strstr(why, "cannot be reached here") != NULL && strstr(why, "M91") == NULL,
          "no file-access client: LIST-FILES D102(SYS). stops by name");
    free(lines.buf);

    bring_up();
    mon_fa_client_set_host(&host);
    memset(&lines, 0, sizeof lines);
    why[0] = '\0';
    s_wakes = 0;
    r = mon_command_list_files_to("d102(sys).,terminal", &lines, why, sizeof why);
    check(r == MON_COMMAND_REMOTE && lines.n == 0, "LIST-FILES d102(sys). begins a job and returns at once");
    if (r == MON_COMMAND_REMOTE) r = wait_end(&lines, why, sizeof why, 200000u);
    check(s_wakes == 1 && mon_fa_client_jobs() == 0, "the job's end woke the terminal once, and the job is gone");
    if (r != MON_COMMAND_DONE) printf("  why: %s\n", why);
    check(r == MON_COMMAND_DONE, "LIST-FILES d102(sys). ran against the captured server");
    check(s_compared == 4 && s_mismatch == 0, "the letter, the reserve, its acknowledgement and the first walk request equal the capture");
    check(s_s_next == N_LIST,
          "every captured message was used");
    {
        size_t c = 0;
        for (size_t i = 0; i < N_LIST; i++)
            if (k_fa_list_events[i].who == 'C') c++;
        check(s_c_seen == c, "the client sent as many messages as the captured client");
    }
    /* 49 files; the line form of real SINTRAN's remote listing, "FILE 0 : D100.(PACK-ONE:SYSTEM)
     * SINTRAN:DATA;1" (RetroIO FaDirectoryListingTests.cs:59, :224), with this capture's system. */
    {
        size_t count = 0;
        const char *p = lines.buf ? lines.buf : "";
        const char *last = p;
        for (const char *q = p; (q = strstr(q, "\r\n")) != NULL; q += 2) count++;
        check(count == 49u, "49 lines, one a file");
        check(strncmp(p, "FILE 0 : D102.(PACK-ONE:SYSTEM)SINTRAN:DATA;1\r\n", 47) == 0, "the first line");
        for (const char *q = p; (q = strstr(q, "\r\nFILE ")) != NULL; q += 2) last = q + 2;
        check(strstr(last, ":SYSTEM)ENCOS-LOAD-0-B01:LIST;1\r\n") != NULL, "the last line is ENCOS-LOAD-0-B01:LIST");
        if (count != 49u || strncmp(p, "FILE 0 : D102.", 14) != 0) printf("  got:\n%s\n", p);
    }
    free(lines.buf);

    mon_fa_client_set_host(NULL);
}

/* LIST-FILES NOSUCH(SYSTEM).,, on SINTRAN K (nd-lang docs/measurements/
 * cosmos-file-access-errors-d100-copy-2026-12-10.md): after the echo CR LF CR LF, UNKNOWN REMOTE
 * SYSTEM NAME, CR LF, then the @ prompt. The host says the name is not in its routing table (reach
 * -2). A known system with no ready link (reach -1) still stops by name: not measured. */
static void unknown_system(void)
{
    MonFaClientHost host = {NULL, host_reach, host_now, host_wake, host_alive};
    MonCommandLines lines;
    char why[300] = "";
    int r;
    mon_fa_client_set_host(&host);
    memset(&lines, 0, sizeof lines);
    r = mon_command_list_files_to("NOSUCH(SYSTEM).,TERMINAL", &lines, why, sizeof why);
    if (r == MON_COMMAND_REMOTE) r = wait_end(&lines, why, sizeof why, 1000u);
    if (r != MON_COMMAND_DONE) printf("  why: %s\n", why);
    check(r == MON_COMMAND_DONE && mon_fa_client_jobs() == 0, "LIST-FILES NOSUCH(SYSTEM). ends");
    check(lines.buf && strcmp(lines.buf, "\r\n\r\nUNKNOWN REMOTE SYSTEM NAME\r\n") == 0,
          "an unknown system prints CR LF CR LF UNKNOWN REMOTE SYSTEM NAME CR LF");
    free(lines.buf);
    memset(&lines, 0, sizeof lines);
    r = mon_command_list_files_to("D999(SYSTEM).,TERMINAL", &lines, why, sizeof why);
    if (r == MON_COMMAND_REMOTE) r = wait_end(&lines, why, sizeof why, 1000u);
    check(r == MON_COMMAND_NOT_SUPPORTED, "a known system with no ready link still stops by name");
    free(lines.buf);
    mon_fa_client_set_host(NULL);
}

/* COPY-FILE "PATCH:OUT",D102(SYSTEM).PATCH-FILE:OUT against the captured D102 server of
 * libxmsg fa_read_d100_d102.h (a D100 client read PATCH-FILE:OUT, 17905 bytes): the new local
 * file holds the captured data messages' bytes, cut at the length the open reply gave. The
 * letter is compared byte for byte; the open differs from the capture in the character after
 * the apostrophe (libxmsg BUGS.md C1), so the rest is left to libxmsg's own replay. */
static void copy_from_the_capture(void)
{
    MonFaClientHost host = {NULL, host_reach, host_now, host_wake, host_alive};
    char why[300] = "";
    char path[200];
    uint8_t *want = malloc(18u * FA_DATA_BYTES), *got = NULL;
    uint32_t want_len = 0;
    size_t got_len = 0;
    int r;

    s_ev = k_fa_read_events;
    s_n = N_READ;
    s_compare = 1u;
    s_c_seen = s_s_next = 0;
    s_mismatch = s_compared = 0;
    bring_up();
    mon_fa_client_set_host(&host);
    r = mon_command_copy_file("\"patch:out\",d102(system).patch-file:out", why, sizeof why);
    check(r == MON_COMMAND_REMOTE, "COPY-FILE from D102 begins a job and returns at once");
    if (r == MON_COMMAND_REMOTE) r = wait_end(NULL, why, sizeof why, 200000u);
    if (r != MON_COMMAND_DONE) printf("  why: %s\n", why);
    check(r == MON_COMMAND_DONE, "COPY-FILE from D102 ran against the captured server");
    check(s_compared == 1 && s_mismatch == 0, "the letter equals the capture");
    check(s_s_next == N_READ, "every captured message was used");
    for (size_t i = 0; want && i < N_READ; i++) {
        uint8_t body[1100];
        int len = hex_to_bytes(k_fa_read_events[i].hex, body, sizeof body);
        if (k_fa_read_events[i].who == 'S' && len == (int)FA_DATA_MESSAGE_SIZE) {
            memcpy(want + want_len, body + FA_ENVELOPE_SIZE, FA_DATA_BYTES);
            want_len += FA_DATA_BYTES;
        }
    }
    (void)snprintf(path, sizeof path, "%s/SYSTEM/PATCH.OUT", s_root);
    check(mon_file_host_load(path, 1u << 20, &got, &got_len) == 0 && got_len == 17905u && want &&
              memcmp(got, want, 17905u) == 0,
          "PATCH:OUT holds the 17905 bytes the server sent");
    free(got);
    free(want);
    /* Both names on other systems: not measured, stops by name. */
    r = mon_command_copy_file("d102(system).\"a:b\",d102(system).c:d", why, sizeof why);
    check(r == MON_COMMAND_NOT_SUPPORTED, "COPY-FILE with both names remote stops by name");
    mon_fa_client_set_host(NULL);
}

/* BUGS.md M112: a server that never answers. The command returns at once with a job; while the job
 * waits, another command is carried out on the same thread (before the fix the remote command held
 * that thread until the client gave up); the job ends by the client's own timeout and says so; a
 * job given up (the window closed) is freed when the client's teardown ends. */
static void quiet_server(void)
{
    MonFaClientHost host = {NULL, host_reach, host_now, host_wake, host_alive};
    MonCommandLines lines, other;
    char why[300] = "";
    int r;

    s_ev = k_fa_list_events;
    s_n = 0; /* nothing comes back */
    s_compare = 0u;
    s_c_seen = s_s_next = 0;
    s_mismatch = s_compared = 0;
    bring_up();
    mon_fa_client_set_host(&host);
    s_wakes = 0;
    memset(&lines, 0, sizeof lines);
    r = mon_command_list_files_to("D102(SYSTEM).,TERMINAL", &lines, why, sizeof why);
    check(r == MON_COMMAND_REMOTE, "LIST-FILES to a quiet server returns at once with a job");
    for (int i = 0; i < 500; i++) sintran_thread_turn();
    check(mon_command_remote_poll_lines(&lines, why, sizeof why) == MON_COMMAND_REMOTE,
          "after 500 ms the job still waits, and the poll does not");
    memset(&other, 0, sizeof other);
    r = mon_command_list_files_to(",TERMINAL", &other, why, sizeof why);
    check(r == MON_COMMAND_DONE, "meanwhile another command (a local LIST-FILES) is carried out");
    free(other.buf);
    memset(&other, 0, sizeof other);
    check(mon_command_list_files_to("D102(SYSTEM).,TERMINAL", &other, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
              strstr(why, "already running") != NULL,
          "a second remote command at the same terminal stops by name");
    free(other.buf);
    r = wait_end(&lines, why, sizeof why, 700000u);
    check(r == MON_COMMAND_NOT_SUPPORTED && strstr(why, "D102") != NULL && s_wakes == 1 && lines.n == 0,
          "the quiet server's job ends by the client's timeout, by name, with no line printed");
    check(mon_fa_client_jobs() == 0, "and the job is gone");

    /* the link stops while a job waits: the job stops by name at the next step, not at its limit */
    memset(&lines, 0, sizeof lines);
    s_wakes = 0;
    r = mon_command_list_files_to("D102(SYSTEM).,TERMINAL", &lines, why, sizeof why);
    check(r == MON_COMMAND_REMOTE, "a job begins");
    for (int i = 0; i < 100; i++) sintran_thread_turn();
    s_link_down = 1;
    mon_fa_client_step();
    r = mon_command_remote_poll_lines(&lines, why, sizeof why);
    check(r == MON_COMMAND_NOT_SUPPORTED && strstr(why, "stopped while the command ran") != NULL && s_wakes == 1,
          "a stopped link ends the job at once, by name");
    s_link_down = 0;
    free(lines.buf);

    /* given up while it waits */
    memset(&lines, 0, sizeof lines);
    r = mon_command_list_files_to("D102(SYSTEM).,TERMINAL", &lines, why, sizeof why);
    check(r == MON_COMMAND_REMOTE, "a second job begins");
    for (int i = 0; i < 100; i++) sintran_thread_turn();
    mon_command_remote_drop(mon_session());
    for (int i = 0; i < 100000 && mon_fa_client_jobs() > 0; i++) sintran_thread_turn();
    check(mon_fa_client_jobs() == 0, "a job given up is freed when the client's teardown ends");
    check(mon_command_remote_poll_lines(&lines, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
          "and the terminal has no job to collect");
    free(lines.buf);
    mon_fa_client_set_host(NULL);
}

int main(void)
{
    char path[200];
    FILE *f;
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_faclient_XXXXXX");
    if (mkdtemp(s_root) == NULL) return 2;
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    f = fopen(path, "w");
    if (!f) return 2;
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0}]}", f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/SYSTEM", s_root);
    (void)mkdir(path, 0700);
    mon_config_set_sintran_root(s_root);
    mon_config_set_current_user("SYSTEM");
    name_forms();
    listing_from_the_capture();
    copy_from_the_capture();
    quiet_server();
    unknown_system();
    (void)snprintf(path, sizeof path, "rm -rf %s", s_root);
    if (system(path) != 0) printf("  could not remove %s\n", s_root);
    return test_finish("fa_client");
}
