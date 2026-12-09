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
 *  - in a user-name reply (8C 12 B0 10 <16 bytes>), the bytes after the name's apostrophe: the real
 *    server's are left over from its previous reply (libxmsg fa_server.c FA_JOB_USER), ours are 0.
 * One kind of byte is put to what the owner decided before the compare (expect_directory): the 42-byte
 * directory entry's head, pointers and unreserved pages (NDInsight
 * SINTRAN/XMSG/DOC/CARVE-FA-GETDIRENTRY-CLIENT-USE-2026-12-09.md section 7: the client reads only the
 * name).
 */
#include "mon_config.h"
#include "mon_fa_service.h"
#include "mon_file_table.h"
#include "mon_xat.h"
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
    const char *stop_with; /* NULL: runs to the end; else the conversation ends by name with this text
                              and the server goes on serving */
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

/* The 16-byte name inside a user-name reply (8C 12 B0 10 <16>), or -1. */
static long user_at(const uint8_t *b, size_t n) {
    for (size_t i = 0; i + 4u + 16u <= n; i++)
        if (b[i] == 0x8C && b[i + 1] == 0x12 && b[i + 2] == 0xB0 && b[i + 3] == 0x10) return (long)(i + 4u);
    return -1;
}

/* Whether an apostrophe stands in b[from..at). */
static int apostrophe_before(const uint8_t *b, size_t from, size_t at) {
    for (size_t k = from; k < at; k++)
        if (b[k] == 0x27) return 1;
    return 0;
}

static int same(const uint8_t *ours, size_t on, const uint8_t *real, size_t rn) {
    if (on != rn) return 0;
    const long e = entry_at(real, rn);
    const long u = user_at(real, rn);
    for (size_t i = 0; i < rn; i++) {
        if (i == rn - 1u && rn >= 4u && real[rn - 4] == 0xF2 && real[rn - 3] == 0x00 && real[rn - 2] == 0xFF) continue;
        /* a user-name reply (8C 12 B0 10 <16>): the bytes after the name's apostrophe */
        if (u >= 0 && i > (size_t)u && i < (size_t)u + 16u && apostrophe_before(real, (size_t)u, i)) continue;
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

/* The directory entry the owner decided (BUGS.md M90): in a real reply 8C 2F B0 2A <42 bytes>, bytes
 * 0-9 and 26-37 put to 0 and 38-41 to s_dir_free (high byte first), the name PACK-ONE' kept. Only when
 * s_dir_free is not 0. */
static uint32_t s_dir_free;

static void expect_directory(uint8_t *b, size_t n) {
    if (s_dir_free == 0u) return;
    for (size_t i = 0; i + 4u + 42u <= n; i++) {
        if (b[i] != 0x8C || b[i + 1] != 0x2F || b[i + 2] != 0xB0 || b[i + 3] != 0x2A) continue;
        uint8_t *e = &b[i + 4u];
        memset(e, 0, 10);
        memset(&e[26], 0, 12);
        e[38] = (uint8_t)(s_dir_free >> 24);
        e[39] = (uint8_t)(s_dir_free >> 16);
        e[40] = (uint8_t)(s_dir_free >> 8);
        e[41] = (uint8_t)s_dir_free;
        return;
    }
}

static MonFaService s_svc;
static int s_matched_until_end; /* replay: every message before the ended conversation was equal */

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
    int stopped = 0, matched = 1, ended = 0;
    const char *ended_text = "";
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
                printf("  event %u: stopped: %s\n", (unsigned)i, why);
                matched = 0;
            }
            if (mon_fa_service_ended(&s_svc, &ended_text) != 0u) {
                ended = 1;
                break;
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
        expect_directory(b, n);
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
    s_matched_until_end = matched && !stopped;
    if (c->stop_with) {
        check(!stopped && ended && strstr(ended_text, c->stop_with) != NULL,
              "that conversation ends by name where the file layer has no answer, the server goes on");
        if (!ended) printf("  not ended (stopped %d: %s)\n", stopped, why);
        check(s_svc.phase == MON_FA_SVC_SERVING && mon_fa_service_seat_port(&s_svc, 0) == 0u,
              "the server still serves; the ended conversation's port is closed");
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
/* The listing root has no user indexes and none of the capture's 49 files: the walk ends by name. */
static const Case k_list = {"listing (SYS)", k_fa_list_events, N_OF(k_fa_list_events), 0x0008, 0x90BB, 102,
                            100, "the walk"};
/* The statistics root holds SINTRAN:DATA as D100's disc has it (put_sintran_data): the walk entry
 * equals the real one byte for byte, the 42-byte directory entry the one the owner decided
 * (expect_directory), and the run goes to the end. */
static const Case k_stat = {"statistics (SYSTEM)SINTRAN:DATA", k_fa_stat_events, N_OF(k_fa_stat_events), 0x0046,
                            0x9081, 100, 102, NULL};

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
    /* The server stored the pages at the close: 17905 bytes rounded up to 2048-byte pages, 9. */
    {
        char xat[180], text[200];
        uint32_t pages = 0;
        (void)snprintf(xat, sizeof xat, "%s/SYSTEM/WRTEST1.OUT", s_root);
        check(mon_xat_get_u32(xat, MON_XAT_PAGES_IN_FILE_KEY, &pages, text, sizeof text) == 1 && pages == 9u,
              "WRTEST1:OUT's side file holds 9 pages");
    }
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

/* ---- a private D100 copy against sintranx's server (nd-lang docs/measurements/
 * d100-copy-cosmos-fa-2026-12-09.md, every frame listed there) ------------------------------------
 * The copy is system 100, the server 19999. The client bodies below are those frames' bodies as sent;
 * bytes 2-3 of every request and short ack (the server's conversation number) are put to the number
 * our confirm gave, since that is what the client answers with. */

#define D_SERVER 19999u
#define D_CLIENT 100u

/* The connect letter, client word 0004 (step 2b, relay time 991.113). */
static const char k_d_letter_0004[] =
    "1B410014FF0A2A46412D534552564552FE06443139393939" "07E20000000464 00A200FF00";
/* The reserve, as every attempt sent it (991.205; BAK03, user SYSTEM, password word 0). */
static const char k_d_reserve[] =
    "07F0004380000001920002920001F20001A207D0F200028C06920001920001F20003BD42414B3033202053595354454D"
    "F200048C38B01053595354454D27000000000000000000E180B01000000000000000000000000000000000B010"
    "00000000000000000000000000000000F200FF";
static const char k_d_ack1[] = "07A20043010084 85";
/* The read open, 2b (991.314): (SYSTEM)SXFILE:TXT'L, token D77E, no field 3. */
static const char k_d_open_l[] =
    "07F0004381 00D77E920005920002F20002B014" "2853595354454D29" "5358 46494C453A545854" "274CF200FF";
/* The read open, 2d (1350.306): (SYSTEM)NOSUCH:TXT'C, token D761. */
static const char k_d_open_c[] =
    "07F0004281 00D761920005920002F20002B014" "2853595354454D29" "4E4F535543483A545854" "2743F200FF";
/* The read open, 2d' (1655.760): (SYSTEM)NOSUCH2:TXT'H, token D77E, and a pad byte. */
static const char k_d_open_h[] =
    "07F0004281 00D77E920005920002F20002B015" "2853595354454D29" "4E4F5355434832 3A545854" "2748F200FF00";
/* The LIST-FILES request, 2c (1625.500): SPECIAL 0078, the walk, cursor FFFF. */
static const char k_d_walk[] =
    "07F0004281 00D7B892000C920002F20001920078F200028C8046B03E"
    "2853595354454D29275354454D292E2853595354454D29274D" "00000000000000000000000000"
    "41CFB63FB608B70686CF0000BAB60000000FBAB60000000FA20000A2FFFFF200FF39";

static size_t hex_sp(const char *h, uint8_t *out) {
    size_t n = 0;
    while (*h && n < MAX_BODY) {
        if (*h == ' ') {
            h++;
            continue;
        }
        unsigned v = 0;
        (void)sscanf(h, "%2x", &v);
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

static MonXmsg *s_dk;
static uint16_t s_dsession; /* the session port of the conversation in hand */
static uint16_t s_dconv;    /* its conversation number, from our confirm */

/* A client body to the server: the letter to port 0, the rest to the session port with the
 * conversation number put in. settle's answer: 0, -1 XROUT stopped, -2 the server stopped. */
static int d_feed(const char *h, int is_letter, const char **why) {
    uint8_t b[MAX_BODY];
    const size_t n = hex_sp(h, b);
    if (!is_letter) {
        b[2] = (uint8_t)(s_dconv >> 8);
        b[3] = (uint8_t)s_dconv;
    }
    MonXmsgNetSend in;
    memset(&in, 0, sizeof in);
    in.dst_system = D_SERVER;
    in.src_system = D_CLIENT;
    in.src_port = CLIENT_PORT;
    in.body = b;
    in.length = (uint32_t)n;
    in.xmcsm = (uint16_t)n;
    in.dst_port = is_letter ? 0u : s_dsession;
    in.frame_flags = is_letter ? 0x86u : 0x82u;
    in.role = is_letter ? 0xE4u : 0x84u;
    const int st = is_letter ? mon_xmsg_net_letter(s_dk, &in) : mon_xmsg_net_deliver(s_dk, &in);
    if (st != 1) {
        *why = mon_xmsg_why(s_dk);
        return -3;
    }
    return settle(s_dk, &s_svc, why);
}

/* The next message the server sent, compared with want (hex), skipping the bytes from skip_from for
 * skip_n bytes (a file number) and the pad byte after F2 00FF. */
static int d_next(const char *want_hex, size_t skip_from, size_t skip_n) {
    if (s_head == s_tail) {
        printf("  the server sent nothing; wanted %s\n", want_hex);
        return 0;
    }
    const Sent *m = &s_sent[s_head++ % QUEUE];
    uint8_t want[MAX_BODY];
    const size_t n = hex_sp(want_hex, want);
    /* want holds no pad byte: an odd message gets one more byte, not compared */
    if (m->s.length != n && !(n % 2u == 1u && m->s.length == n + 1u)) {
        printf("  length %u, wanted %u (%s)\n", (unsigned)m->s.length, (unsigned)n, want_hex);
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (i >= skip_from && i < skip_from + skip_n) continue;
        if (m->b[i] != want[i]) {
            printf("  byte %u: ours %02X, wanted %02X (%s)\n", (unsigned)i, m->b[i], want[i], want_hex);
            return 0;
        }
    }
    if (m->b[0] == 0x07 && m->b[1] == 0xD2) {
        s_dsession = m->s.src_port;
        s_dconv = (uint16_t)((m->b[4] << 8) | m->b[5]);
    }
    return 1;
}

static void d_start(uint16_t first) {
    s_head = s_tail = 0u;
    s_overflow = 0;
    s_client = D_CLIENT;
    const char *why = "";
    MonFaServiceConfig cfg = {true, 0x90BBu, first};
    check(mon_fa_service_start(&s_svc, s_dk, &cfg, &why) == MON_FA_OK, "the server starts");
    check(settle(s_dk, &s_svc, &why) == 0 && s_svc.phase == MON_FA_SVC_SERVING, "*FA-SERVER is named");
}

/* Letter, reserve and the client's short ack, as every attempt of step 2 sent them; the confirm
 * carries conv. */
static void d_reserve(const char *letter_hex, uint16_t word, uint16_t conv) {
    const char *why = "";
    char want[64];
    check(d_feed(letter_hex, 1, &why) == 0, "the letter is taken");
    (void)snprintf(want, sizeof want, "07D2%04X%04X6400", (unsigned)word, (unsigned)conv);
    check(d_next(want, 0, 0), "the confirm carries the next conversation number");
    check(d_feed(k_d_reserve, 0, &why) == 0, "the reserve is taken");
    (void)snprintf(want, sizeof want, "07A2%04X0100922A", (unsigned)word);
    check(d_next(want, 0, 0), "short ack 1");
    (void)snprintf(want, sizeof want, "07F0%04X800090BB920002920001F200FF", (unsigned)word);
    check(d_next(want, 0, 0), "the reserve's reply");
    check(d_feed(k_d_ack1, 0, &why) == 0, "the client's short ack is taken");
}

static void d100_copy_cases(void) {
    printf("D100 copy against sintranx (d100-copy-cosmos-fa-2026-12-09.md)\n");
    char path[160];
    (void)snprintf(path, sizeof path, "%s/SYSTEM/SXFILE.TXT", s_root);
    FILE *f = fopen(path, "wb");
    if (f) {
        (void)fputs("HELLO FROM SINTRANX, LINE ONE\nLINE TWO HERE\n", f); /* 44 bytes */
        (void)fputc('\n', f);                                                /* 45 */
        (void)fclose(f);
    }
    mon_file_table_init();
    mon_xmsg_system_set_number(D_SERVER);
    s_dk = mon_xmsg_start(D_SERVER, test_atim2);
    MonXmsgNetOps ops;
    memset(&ops, 0, sizeof ops);
    ops.send = net_send;
    ops.reachable = net_reachable;
    ops.link_start = net_link_start;
    mon_xmsg_set_net(s_dk, &ops);
    memset(&s_svc, 0, sizeof s_svc);
    const char *why = "";
    unsigned ended = 0;
    const char *ended_text = "";

    /* 2c: the walk. Before the owner's page rule (2026-12-09, BUGS.md M90) the walk entry of an indexed
     * file the host put in was not known and ended the conversation by name (fault 2 of the write-up was
     * that it stopped the whole server). Now the host file's pages are its bytes rounded up, and the
     * walk is served. */
    d_start(0x0042u);
    d_reserve("1B410014FF0A2A46412D534552564552FE06443139393939" "07E20000000864 00A200FF00", 0x0008u, 0x0042u);
    const int walk = d_feed(k_d_walk, 0, &why);
    check(walk == 0, "the walk does not stop the server");
    if (walk != 0) printf("  stopped: %s\n", why);
    check(d_next("07A200080200922A", 0, 0), "the walk is short-acked");
    ended = mon_fa_service_ended(&s_svc, &ended_text);
    check(ended == 0u, "the walk's conversation goes on");
    if (ended != 0u) printf("  ended: %s\n", ended_text);
    /* The reply names the first file, PATCH-FILE:OUT, with its 64-byte entry after 8C 4B A2 0000 A2 0000
     * A2 0001 B0 40 (the walk reply of the statistics capture, 1.519 s). It is indexed, put in by the
     * host with 17905 bytes and no pages in a side file: 9 pages (bytes 52-55), the file pointer's high
     * word 4000h as an indexed file with pages (60-63: 400078DA), max byte 17904 (56-59: 000045F0). */
    {
        int found = 0;
        if (s_head != s_tail) {
            const Sent *m = &s_sent[s_head++ % QUEUE];
            long e = -1;
            for (size_t q = 0; q + 13u + 64u <= m->s.length && e < 0; q++)
                if (m->b[q] == 0x8C && m->b[q + 1] == 0x4B && m->b[q + 11] == 0xB0 && m->b[q + 12] == 0x40)
                    e = (long)(q + 13u);
            static const uint8_t pages[4] = {0x00, 0x00, 0x00, 0x09};
            static const uint8_t last[4] = {0x00, 0x00, 0x45, 0xF0};
            static const uint8_t ptr[4] = {0x40, 0x00, 0x78, 0xDA};
            found = e >= 0 && memcmp(&m->b[e + 2], "PATCH-FILE", 10) == 0 && memcmp(&m->b[e + 52], pages, 4) == 0
                    && memcmp(&m->b[e + 56], last, 4) == 0 && memcmp(&m->b[e + 60], ptr, 4) == 0;
        }
        check(found, "the walk reply names PATCH-FILE:OUT with 9 pages and pointer 400078DA");
    }
    check(s_head == s_tail, "nothing more is sent for the walk");

    /* 2b: a read open with 'L' after the apostrophe (token D77E), no quotes, no field 3. The character
     * does not choose the access (mon_fa_service.c job_open: it varied L, L, C, H on reads of one
     * command form; RetroIO's server discards it and served real D100 reads): it is a read, and the
     * reply carries the file number and the 45 bytes of SXFILE.TXT, in the form of the read capture's
     * open reply (07F0 0002 8100 90BB 920005 920002 F20002 A2 0040 F20003 A4 000045F1 F200FF).
     * Conversation 0043: the counter goes on past the walk's. */
    d_reserve(k_d_letter_0004, 0x0004u, 0x0043u);
    const int open = d_feed(k_d_open_l, 0, &why);
    check(open == 0, "the read open with 'L' does not stop the server");
    if (open != 0) printf("  stopped: %s\n", why);
    check(d_next("07A200040200922A", 0, 0), "short ack 2");
    /* bytes 18-19: the file number, the file layer's own */
    check(d_next("07F0000481 0090BB920005920002F20002A20000F20003A40000002DF200FF", 18, 2),
          "the 'L' open is served: file number and 45 bytes");
    ended = mon_fa_service_ended(&s_svc, &ended_text);
    check(ended == 0u, "the 'L' open's conversation goes on");

    /* 2d: the same with 'C' (token D761) for a file that is not there, on a second conversation at
     * once: refused with SINTRAN error 46 (056B), as the refused-open capture (F20001 A2002E). */
    d_reserve("1B410014FF0A2A46412D534552564552FE06443139393939" "07E20000000264 00A200FF00", 0x0002u, 0x0044u);
    const int nosuch = d_feed(k_d_open_c, 0, &why);
    check(nosuch == 0, "the read open with 'C' does not stop the server");
    if (nosuch != 0) printf("  stopped: %s\n", why);
    check(d_next("07A200020200922A", 0, 0), "short ack 2");
    check(d_next("07F0000281 0090BB920005920002F20001A2002EF200FF", 0, 0), "the 'C' open is refused with 46");
    ended = mon_fa_service_ended(&s_svc, &ended_text);
    check(ended == 0u, "the 'C' open's conversation goes on");

    /* 2d': the same with 'H' (token D77E) for NOSUCH2:TXT: refused with 46 as well. */
    d_reserve("1B410014FF0A2A46412D534552564552FE06443139393939" "07E20000000A64 00A200FF00", 0x000Au, 0x0045u);
    const int nosuch2 = d_feed(k_d_open_h, 0, &why);
    check(nosuch2 == 0, "the read open with 'H' does not stop the server");
    if (nosuch2 != 0) printf("  stopped: %s\n", why);
    check(d_next("07A2000A0200922A", 0, 0), "short ack 2");
    check(d_next("07F0000A81 0090BB920005920002F20001A2002EF200FF", 0, 0), "the 'H' open is refused with 46");
    ended = mon_fa_service_ended(&s_svc, &ended_text);
    check(ended == 0u, "the 'H' open's conversation goes on");

    /* A restart of the service does not give out 0042 again (fault 5: two conversations had 0042). */
    mon_fa_service_stop(&s_svc);
    d_start(0x0042u);
    d_reserve("1B410014FF0A2A46412D534552564552FE06443139393939" "07E20000000664 00A200FF00", 0x0006u, 0x0046u);
    check(!s_overflow, "no message was lost");

    mon_fa_service_stop(&s_svc);
    mon_xmsg_stop(s_dk);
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

/* (SYSTEM)SINTRAN:DATA as the D100 server's disc holds it (the private D100 copy,
 * BIGDISK0-K-100.IMG, object entry read with ndfs-py; equal to the statistics capture's walk entry
 * but the file pointer, 00000001 on the disc): flags 0020h, 63 pages, 1E000h bytes, access 0007h,
 * opened 10 times, the three dates; object index 0. USERS.JSON is written with the indexes. */
static void put_sintran_data(int on) {
    char path[160];
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    FILE *f = fopen(path, "w");
    if (!f) return;
    (void)fputs(on ? "{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0,"
                     "\"object_indexes\":{\"SINTRAN:DATA\":0}},"
                     "{\"name\":\"GUEST\",\"directory_index\":0,\"user_index\":9}]}"
                   : "{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0},"
                     "{\"name\":\"GUEST\",\"directory_index\":0,\"user_index\":9}]}", f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/SYSTEM/SINTRAN.DATA", s_root);
    if (!on) {
        (void)remove(path);
        (void)snprintf(path, sizeof path, "%s/SYSTEM/SINTRAN.DATA.xat", s_root);
        (void)remove(path);
        return;
    }
    f = fopen(path, "wb");
    if (!f) return;
    static uint8_t zero[0x1E000];
    (void)fwrite(zero, 1, sizeof zero, f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/SYSTEM/SINTRAN.DATA.xat", s_root);
    f = fopen(path, "w");
    if (!f) return;
    /* the dates as unsigned words: C1CD0DE3h, C1CD0EF0h */
    (void)fprintf(f, "{\"ndfs.file_type_flags\":32,\"ndfs.pages_in_file\":63,\"ndfs.access_bits\":7,"
                     "\"ndfs.total_open_count\":10,\"ndfs.date_created\":%u,\"ndfs.last_read_date\":%u,"
                     "\"ndfs.last_write_date\":%u}", 0xC1CD0DE3u, 0xC1CD0EF0u, 0xC1CD0EF0u);
    (void)fclose(f);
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
    put_sintran_data(1);
    /* The pages the root's files hold now, counted by hand: SYSTEM's PATCH-FILE:OUT (17905 bytes, no
     * pages in a side file: rounded up, 9), WRTEST1:OUT and WRTEST2:OUT (9 each, stored by the server
     * at the close), SINTRAN:DATA (63 in its side file); GUEST has no folder. 90 pages, so
     * 524288 - 90 = 524198 unreserved. */
    s_dir_free = 524198u;
    replay(&k_stat);
    s_dir_free = 0u;
    check(s_matched_until_end, "the statistics run, walk entry and directory entry, equals the real server's "
                               "but the decided bytes");
    put_sintran_data(0);
    d100_copy_cases();

    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", s_root);
    if (system(cmd) != 0) printf("  could not remove %s\n", s_root);
    return test_finish("fa_service");
}
