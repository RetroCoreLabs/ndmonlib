/*
 * test_fa_service.c - the COSMOS file server hosted on ndmonlib's XMSG kernel (src/cosmos/mon_fa_service.h;
 * BUGS.md M90), against the five captures in libxmsg extras/tests/vectors/fa_*.h.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The kernel is the capture's server system (D102 in four, D100 in the statistics), the client the other: its
 * connect letter comes in through mon_xmsg_net_letter and XROUT, every later message through
 * mon_xmsg_net_deliver to the session port, as the network side would give them. What the kernel sends
 * is caught by a network table of the test and compared with the real server's messages in order.
 * The files are real files in a SINTRAN root made for the test: the read reads PATCH-FILE:OUT from it,
 * the write leaves WRTEST1:OUT in it.
 *
 * Compared byte for byte, with two kinds of bytes left out, each named:
 *  - the pad byte after F2 00FF that makes a message even: a real server leaves old buffer content
 *    there (libxmsg test_cosmos_server.c shows it); ours is 0;
 *  - in the read's file-information reply, the 64-byte object entry but its name and type: it is the
 *    file layer's own entry (mon_file_object_entry), not the real one (BUGS.md M90 lists the fields).
 */
#include "mon_config.h"
#include "mon_fa_service.h"
#include "mon_file_table.h"
#include "mon_xmsg.h"
#include "test_utils.h"

#include "vectors/fa_list_d100_d102.h"
#include "vectors/fa_open_error_d100_d102.h"
#include "vectors/fa_read_d100_d102.h"
#include "vectors/fa_stat_d102_d100.h"
#include "vectors/fa_write_d100_d102.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define N_OF(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_BODY 1100u
#define QUEUE 16u
#define CLIENT_PORT 0x0123u /* the client's port word: any open-looking word */

static char s_root[64];

/* ---- what the kernel sends ------------------------------------------------------------------ */

typedef struct Sent {
    MonXmsgNetSend s;
    uint8_t b[MAX_BODY];
} Sent;
static Sent s_sent[QUEUE];
static unsigned s_head, s_tail;
static int s_overflow;

static int net_send(void *ctx, const MonXmsgNetSend *s, const char **why) {
    (void)ctx;
    (void)why;
    if (s_tail - s_head >= QUEUE || s->length > MAX_BODY) {
        s_overflow = 1;
        return 1;
    }
    Sent *m = &s_sent[s_tail++ % QUEUE];
    m->s = *s;
    memcpy(m->b, s->body, s->length);
    m->s.body = m->b;
    return 1;
}
static uint16_t s_client;
static int net_reachable(void *ctx, uint16_t system) {
    (void)ctx;
    return system == s_client;
}
static int net_link_start(void *ctx, uint16_t lu, const char **why) {
    (void)ctx;
    (void)lu;
    *why = "no link in this test";
    return MON_XMSG_NOT_BUILT;
}

static uint16_t test_atim2(void) {
    return 4711u;
}

static size_t hex(const char *h, uint8_t *out) {
    size_t n = 0;
    while (h[0] && h[1] && n < MAX_BODY) {
        unsigned v = 0;
        (void)sscanf(h, "%2x", &v);
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

/* ---- one capture ------------------------------------------------------------------------------- */

typedef struct Case {
    const char *name;
    const FaVectorEvent *ev;
    size_t n;
    uint16_t first_conversation;
    uint16_t token;
    uint16_t server, client; /* the systems: D102 serves in four captures, D100 in the statistics */
    const char *stop_with; /* NULL: runs to the end; else the stop text must hold this */
} Case;

/* The capture's read data, joined: the file PATCH-FILE:OUT, 17905 bytes (the open's length 45F1h). */
static void put_read_file(void) {
    char path[160];
    (void)snprintf(path, sizeof path, "%s/SYSTEM/PATCH-FILE.OUT", s_root);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint8_t b[MAX_BODY];
    size_t left = 0x45F1u;
    for (size_t i = 0; i < N_OF(k_fa_read_events) && left > 0u; i++) {
        if (k_fa_read_events[i].who != 'S') continue;
        const size_t n = hex(k_fa_read_events[i].hex, b);
        if (n != FA_DATA_MESSAGE_SIZE) continue;
        const size_t take = left < FA_DATA_BYTES ? left : FA_DATA_BYTES;
        (void)fwrite(b + FA_ENVELOPE_SIZE, 1, take, f);
        left -= take;
    }
    (void)fclose(f);
}

/* The 64-byte object entry inside a file-information reply (8C 42 B0 40 <64>), or -1. */
static long entry_at(const uint8_t *b, size_t n) {
    for (size_t i = 0; i + 4u + 64u <= n; i++)
        if (b[i] == 0x8C && b[i + 1] == 0x42 && b[i + 2] == 0xB0 && b[i + 3] == 0x40) return (long)(i + 4u);
    return -1;
}

static int same(const uint8_t *ours, size_t on, const uint8_t *real, size_t rn) {
    if (on != rn) return 0;
    const long e = entry_at(real, rn);
    for (size_t i = 0; i < rn; i++) {
        if (i == rn - 1u && rn >= 4u && real[rn - 4] == 0xF2 && real[rn - 3] == 0x00 && real[rn - 2] == 0xFF) continue;
        /* the entry's header word and everything past its name and type */
        if (e >= 0 && (i == (size_t)e || i == (size_t)e + 1u || (i >= (size_t)e + 22u && i < (size_t)e + 64u))) continue;
        if (ours[i] != real[i]) {
            printf("  byte %u: ours %02X, real %02X\n", (unsigned)i, ours[i], real[i]);
            return 0;
        }
    }
    return 1;
}

static int settle(MonXmsg *k, MonFaService *svc, const char **why) {
    for (int i = 0; i < 4; i++) {
        if (mon_xrout_serve(k, why) != 1) return -1;
        if (mon_fa_service_run(svc, why) != MON_FA_OK) return -2;
    }
    return 0;
}

static MonFaService s_svc;

static void replay(const Case *c) {
    printf("%s\n", c->name);
    s_head = s_tail = 0u;
    s_overflow = 0;
    mon_file_table_init();
    s_client = c->client;
    mon_xmsg_system_set_number(c->server);
    MonXmsg *k = mon_xmsg_start(c->server, test_atim2);
    MonXmsgNetOps ops;
    memset(&ops, 0, sizeof ops);
    ops.send = net_send;
    ops.reachable = net_reachable;
    ops.link_start = net_link_start;
    mon_xmsg_set_net(k, &ops);
    const char *why = "";
    memset(&s_svc, 0, sizeof s_svc);
    MonFaServiceConfig cfg = {true, c->token, c->first_conversation};
    check(mon_fa_service_start(&s_svc, k, &cfg, &why) == MON_FA_OK, "the server starts");
    check(settle(k, &s_svc, &why) == 0 && s_svc.phase == MON_FA_SVC_SERVING, "*FA-SERVER is named");
    uint16_t session_word = 0;
    int stopped = 0, matched = 1;
    for (size_t i = 0; i < c->n && !stopped; i++) {
        uint8_t b[MAX_BODY];
        const size_t n = hex(c->ev[i].hex, b);
        if (c->ev[i].who == 'C') {
            MonXmsgNetSend in;
            memset(&in, 0, sizeof in);
            in.dst_system = c->server;
            in.src_system = c->client;
            in.src_port = CLIENT_PORT;
            in.body = b;
            in.length = (uint32_t)n;
            in.xmcsm = (uint16_t)n;
            int st;
            if (i == 0u) {
                in.dst_port = 0u;
                in.frame_flags = 0x86u;
                in.role = 0xE4u;
                st = mon_xmsg_net_letter(k, &in);
            } else {
                in.dst_port = session_word;
                in.frame_flags = 0x82u;
                in.role = 0x84u;
                st = mon_xmsg_net_deliver(k, &in);
            }
            if (st != 1) {
                printf("  event %u: the kernel took it with %d: %s\n", (unsigned)i, st, mon_xmsg_why(k));
                matched = 0;
                break;
            }
            const int r = settle(k, &s_svc, &why);
            if (r != 0) {
                stopped = 1;
                if (c->stop_with && strstr(why, c->stop_with)) break;
                printf("  event %u: stopped: %s\n", (unsigned)i, why);
                matched = 0;
            }
            continue;
        }
        if (s_head == s_tail) {
            printf("  event %u: the real server sent a message, ours none\n", (unsigned)i);
            matched = 0;
            break;
        }
        const Sent *m = &s_sent[s_head++ % QUEUE];
        if (i == 1u) session_word = m->s.src_port;
        if (!same(m->b, m->s.length, b, n)) {
            printf("  event %u: our message differs (%u bytes, real %u)\n", (unsigned)i, (unsigned)m->s.length,
                   (unsigned)n);
            matched = 0;
            break;
        }
        if (m->s.dst_system != c->client || m->s.dst_port != CLIENT_PORT || m->s.src_port != session_word
            || m->s.frame_flags != 0x82u || m->s.role != 0x84u || m->s.xmcsm != m->s.length) {
            printf("  event %u: frame %02X/%02X XMCSM %u to %u:%04X from %04X\n", (unsigned)i, m->s.frame_flags,
                   m->s.role, (unsigned)m->s.xmcsm, (unsigned)m->s.dst_system, (unsigned)m->s.dst_port,
                   (unsigned)m->s.src_port);
            matched = 0;
            break;
        }
    }
    if (c->stop_with) {
        check(stopped && strstr(why, c->stop_with) != NULL, "it stops by name where the file layer has no answer");
    } else {
        check(matched && !stopped, "every message equals the real server's, in order");
        check(s_head == s_tail && !s_overflow, "nothing more was sent");
        check(mon_fa_service_seat_port(&s_svc, 0) == 0u, "the session port is closed after the close");
    }
    mon_fa_service_stop(&s_svc);
    mon_xmsg_stop(k);
}

/* D100's COPY-FILE against libxmsg's server (libxmsg extras/docs/cosmos/file-server-design.md section
 * 5.4, measured live 2026-12-09): the open names the user in front, "(SYSTEM)RCLIVE:TXT", with the
 * access character 'V' on a read. The read capture again, with its open's name item (B0 10
 * "PATCH-FILE:OUT'T") put as B0 18 "(SYSTEM)PATCH-FILE:OUT'V"; every other message as captured. */
static FaVectorEvent s_read_user_events[N_OF(k_fa_read_events)];
static char s_read_user_open[256];

static void make_read_user_case(void) {
    static const char from[] = "B010504154434" "82D46494C453A4F55542754F200FF";
    static const char to[] = "B018" "2853595354454D29" "504154434" "82D46494C453A4F55542756F200FF";
    for (size_t i = 0; i < N_OF(k_fa_read_events); i++) {
        s_read_user_events[i] = k_fa_read_events[i];
        const char *at = strstr(k_fa_read_events[i].hex, from);
        if (k_fa_read_events[i].who != 'C' || at == NULL) continue;
        (void)snprintf(s_read_user_open, sizeof s_read_user_open, "%.*s%s%s", (int)(at - k_fa_read_events[i].hex),
                       k_fa_read_events[i].hex, to, at + strlen(from));
        s_read_user_events[i].hex = s_read_user_open;
    }
}

/* The write capture again, its open's name item (BF 22 "WRTEST1:OUT"'W) put in the form D100's COPY-FILE
 * sent to libxmsg's server (file-server-design.md section 5.4): the quotes after the user and access 'E',
 * B0 17 (SYSTEM)"WRTEST2:OUT"'E, and a pad byte at the end as the message is odd then. */
static FaVectorEvent s_write_user_events[N_OF(k_fa_write_events)];
static char s_write_user_open[256];

static void make_write_user_case(void) {
    static const char from[] = "BF22575254455354313A4F5554222757";
    static const char to[] = "B0172853595354454D2922575254455354323A4F5554222745";
    for (size_t i = 0; i < N_OF(k_fa_write_events); i++) {
        s_write_user_events[i] = k_fa_write_events[i];
        const char *at = strstr(k_fa_write_events[i].hex, from);
        if (k_fa_write_events[i].who != 'C' || at == NULL) continue;
        (void)snprintf(s_write_user_open, sizeof s_write_user_open, "%.*s%s%s00", (int)(at - k_fa_write_events[i].hex),
                       k_fa_write_events[i].hex, to, at + strlen(from));
        s_write_user_events[i].hex = s_write_user_open;
    }
}

static const Case k_read = {"read PATCH-FILE:OUT", k_fa_read_events, N_OF(k_fa_read_events), 0x0042, 0x90BB, 102, 100, NULL};
static const Case k_write = {"write WRTEST1:OUT", k_fa_write_events, N_OF(k_fa_write_events), 0x0044, 0x90BB, 102, 100, NULL};
static const Case k_open_error = {"refused open NO-SUCH-FILE:OUT", k_fa_open_error_events,
                                  N_OF(k_fa_open_error_events), 0x0045, 0x90BB, 102, 100, NULL};
static const Case k_list = {"listing (SYS)", k_fa_list_events, N_OF(k_fa_list_events), 0x0008, 0x90BB, 102,
                            100, "the directory walk"};
static const Case k_stat = {"statistics (SYSTEM)SINTRAN:DATA", k_fa_stat_events, N_OF(k_fa_stat_events), 0x0046,
                            0x9081, 100, 102, "the directory walk"};

static const Case k_read_user = {"read (SYSTEM)PATCH-FILE:OUT'V (D100 COPY-FILE form)", s_read_user_events,
                                  N_OF(s_read_user_events), 0x0042, 0x90BB, 102, 100, NULL};
static const Case k_read_other_user = {"read (GUEST)PATCH-FILE:OUT'V", s_read_user_events, N_OF(s_read_user_events),
                                       0x0042, 0x90BB, 102, 100, "another user than the reserved one"};

static const Case k_write_user = {"write (SYSTEM)\"WRTEST2:OUT\"'E (D100 COPY-FILE form)", s_write_user_events,
                                   N_OF(s_write_user_events), 0x0044, 0x90BB, 102, 100, NULL};

/* The write left the client's bytes in the root: 17905 of them, the length the client set. */
static void check_written(void) {
    char path[160];
    (void)snprintf(path, sizeof path, "%s/SYSTEM/WRTEST1.OUT", s_root);
    FILE *f = fopen(path, "rb");
    check(f != NULL, "WRTEST1:OUT is in the root");
    if (!f) return;
    static uint8_t got[0x5000];
    const size_t n = fread(got, 1, sizeof got, f);
    (void)fclose(f);
    check(n == 0x45F1u, "WRTEST1:OUT holds 17905 bytes (the length set at the end)");
    /* The client's data messages, in order (each block's two halves). */
    uint8_t b[MAX_BODY];
    size_t at = 0;
    int same_bytes = 1;
    for (size_t i = 0; i < N_OF(k_fa_write_events); i++) {
        if (k_fa_write_events[i].who != 'C') continue;
        const size_t m = hex(k_fa_write_events[i].hex, b);
        if (m != FA_DATA_MESSAGE_SIZE) continue;
        for (size_t j = 0; j < FA_DATA_BYTES && at < n; j++, at++)
            if (got[at] != b[FA_ENVELOPE_SIZE + j]) same_bytes = 0;
    }
    check(same_bytes && at == n, "WRTEST1:OUT holds the bytes the client sent");
}

/* Switched off: nothing is named, so a real file server could take the name. */
static void switched_off_names_nothing(void) {
    printf("switched off\n");
    mon_xmsg_system_set_number(102u);
    MonXmsg *k = mon_xmsg_start(102u, test_atim2);
    MonFaService svc;
    memset(&svc, 0, sizeof svc);
    MonFaServiceConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.token = 0x90BBu;
    cfg.first_conversation = 0x42u;
    const char *why = "";
    check(mon_fa_service_start(&svc, k, &cfg, &why) == MON_FA_OK && svc.phase == MON_FA_SVC_STOPPED
              && svc.port == 0u,
          "off: no port, no name");
    check(mon_fa_service_run(&svc, &why) == MON_FA_OK, "off: run does nothing");
    mon_xmsg_stop(k);
}

int main(void) {
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_fasvc_XXXXXX");
    if (mkdtemp(s_root) == NULL) return 2;
    char path[160];
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    FILE *f = fopen(path, "w");
    if (!f) return 2;
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\"},{\"name\":\"GUEST\"}]}", f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/SYSTEM", s_root);
    (void)mkdir(path, 0700);
    mon_config_set_sintran_root(s_root);
    put_read_file();

    switched_off_names_nothing();
    replay(&k_read);
    make_read_user_case();
    check(s_read_user_open[0] != '\0', "the read capture's open was found and given the user prefix");
    replay(&k_read_user);
    /* the same open with another user in front, (GUEST): 23 name bytes (B0 17) and a pad byte at the
     * end, as the message is odd then */
    {
        static const char sys[] = "B0182853595354454D29";
        static const char gst[] = "B01728475545535429";
        char *at = strstr(s_read_user_open, sys);
        if (at) {
            char rest[256];
            (void)snprintf(rest, sizeof rest, "%s", at + strlen(sys));
            (void)snprintf(at, sizeof s_read_user_open - (size_t)(at - s_read_user_open), "%s%s00", gst, rest);
        }
        check(at != NULL, "the open was given (GUEST) in front");
        replay(&k_read_other_user);
    }
    replay(&k_write);
    check_written();
    make_write_user_case();
    check(s_write_user_open[0] != '\0', "the write capture's open was found and given the user prefix");
    replay(&k_write_user);
    {
        char path[160];
        struct stat st;
        (void)snprintf(path, sizeof path, "%s/SYSTEM/WRTEST2.OUT", s_root);
        check(stat(path, &st) == 0 && st.st_size == 0x45F1, "WRTEST2:OUT was made and holds 17905 bytes");
    }
    replay(&k_open_error);
    replay(&k_list);
    replay(&k_stat);

    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", s_root);
    if (system(cmd) != 0) printf("  could not remove %s\n", s_root);
    return test_finish("fa_service");
}
