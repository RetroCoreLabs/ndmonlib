/*
 * test_xmsg.c - the XMSG kernel core (mon_xmsg.h): two tasks on one system exchange a message.
 */
#include "mon_xmsg.h"
#include "mon_rt.h"
#include "mon_session.h"
#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)

enum { CLIENT = 11, SERVER = 22, OTHER = 33 };

/* A stand-in for SINTRAN's ATIM2 (cell 004137B, the low word of the 20 ms clock ATIME): the
 * test sets the clock and counts the reads. */
static uint16_t clock_atim2;
static int clock_reads;
static uint16_t test_atim2(void)
{
    clock_reads++;
    return clock_atim2;
}

static uint16_t zrand_step(uint16_t s)
{
    return (uint16_t)((uint32_t)s * 012465u + 033031u);
}

/* ZRAND as carved: seed * 012465B + 033031B (16 bits), low 7 bits, 0 and 127 drawn again; a
 * zero seed is loaded from ATIM2 at that moment (BUGS.md M58). */
static void test_random(void)
{
    uint16_t seed = 0;
    clock_atim2 = 5u;
    clock_reads = 0;
    uint16_t r = mon_xmsg_next_random(&seed, test_atim2);
    CHECK(seed == zrand_step(5u));
    CHECK(r == (uint16_t)(zrand_step(5u) & 0x7Fu));
    CHECK(clock_reads == 1);
    (void)mon_xmsg_next_random(&seed, test_atim2);
    CHECK(clock_reads == 1);                 /* a seed not 0 is not loaded again */

    /* The seed that steps to 0: its random part 0 is drawn again, from the clock read then. */
    uint16_t before_zero = 0;
    for (uint32_t s = 0; s < 0x10000u; s++)
        if (zrand_step((uint16_t)s) == 0u) before_zero = (uint16_t)s;
    seed = before_zero;
    clock_atim2 = 1234u;
    clock_reads = 0;
    r = mon_xmsg_next_random(&seed, test_atim2);
    CHECK(clock_reads == 1);
    CHECK(seed == zrand_step(1234u));
    CHECK(r == (uint16_t)(zrand_step(1234u) & 0x7Fu));

    /* Every value 1..126, never 0 or 127, over a full period of the low 7 bits. */
    int seen[128] = { 0 };
    seed = 1;
    for (int i = 0; i < 128; i++) seen[mon_xmsg_next_random(&seed, test_atim2)]++;
    CHECK(seen[0] == 0);
    CHECK(seen[127] == 0);

    /* Lane 2 (nd-lang probes MONXF, MONXG, docs/measurements/xmsg-receive-wake-2026-12-05.md):
     * two ports opened one after the other got the random parts 071B then 146B on one boot, 066B
     * then 107B on two others; for every seed whose draw gives the first, the next draw gives
     * the second. */
    int pairs_ok = 1, pairs_seen = 0;
    for (uint32_t s = 1; s < 0x10000u; s++) {
        uint16_t sd = (uint16_t)s;
        uint16_t a = mon_xmsg_next_random(&sd, test_atim2);
        if (a != 071u && a != 066u) continue;
        uint16_t b = mon_xmsg_next_random(&sd, test_atim2);
        pairs_seen++;
        if ((a == 071u && b != 0146u) || (a == 066u && b != 0107u)) pairs_ok = 0;
    }
    CHECK(pairs_seen > 0);
    CHECK(pairs_ok);
}

static void test_magic(void)
{
    MonXmsg *k = mon_xmsg_start(102u, test_atim2);
    CHECK(k != NULL);
    uint16_t p1 = 0, p2 = 0;
    CHECK(mon_xmsg_open(k, CLIENT, &p1) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &p2) == 1);
    CHECK(p1 >= 1u && p2 >= 1u && p1 != p2);

    uint32_t m = 0;
    CHECK(mon_xmsg_p2m(k, CLIENT, p1, &m) == 1);
    CHECK((m >> 16) == 102u);                       /* A = system number */
    CHECK(((m & 0xFFFFu) >> 7) == p1);              /* D = port << 7 | random */
    CHECK((m & 0x7Fu) >= 1u && (m & 0x7Fu) <= 126u);

    uint32_t mdef = 0;
    CHECK(mon_xmsg_p2m(k, CLIENT, 0, &mdef) == 1);  /* 0 = default = last opened */
    CHECK(((mdef & 0xFFFFu) >> 7) == p2);

    uint16_t port = 0, sys = 0;
    CHECK(mon_xmsg_m2p(k, m, &port, &sys) == 2);
    CHECK(port == p1 && sys == 102u);
    CHECK(mon_xmsg_m2p(k, m ^ 1u, &port, &sys) == MON_XE_IMA);   /* stale random part */

    CHECK(mon_xmsg_p2m(k, SERVER, p1, &m) == MON_XE_IPN);        /* not the server's port */
    mon_xmsg_stop(k);
}

static void test_exchange(void)
{
    MonXmsg *k = mon_xmsg_start(102u, test_atim2);
    uint16_t cport = 0, sport = 0, msg = 0;
    CHECK(mon_xmsg_open(k, SERVER, &sport) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cport) == 1);
    uint32_t smagic = 0, cmagic = 0;
    CHECK(mon_xmsg_p2m(k, SERVER, sport, &smagic) == 1);
    CHECK(mon_xmsg_p2m(k, CLIENT, cport, &cmagic) == 1);

    /* Nothing queued: 0 without a wait, MON_XMSG_WAIT with one. */
    MonXmsgReceived rx;
    CHECK(mon_xmsg_receive(k, SERVER, 0, sport, &rx) == 0);
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WTF, sport, &rx) == MON_XMSG_WAIT);

    /* Client: buffer, header, data, send. */
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic, 0) == MON_XE_NDM);   /* no current message */
    CHECK(mon_xmsg_get(k, CLIENT, 64u, &msg) == 1);
    const uint8_t hdr[6] = { 1, 2, 3, 4, 5, 6 };
    CHECK(mon_xmsg_write_header(k, CLIENT, hdr) == 1);
    uint32_t n = 0;
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"HELLO", 5u, -1, &n) == 1);
    CHECK(n == 5u);
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic, cport) == 1);
    CHECK(mon_xmsg_release(k, CLIENT) == MON_XE_NDM);   /* the message left the client */

    /* Server: receive, read, reply to the last sender. */
    memset(&rx, 0, sizeof rx);
    CHECK(mon_xmsg_receive(k, SERVER, 0, 0, &rx) == MON_XM_TNO);
    CHECK(rx.type == MON_XM_TNO && rx.sender_magic == cmagic && rx.port == sport);
    CHECK(rx.length == 11u);
    uint8_t got[6] = { 0 };
    CHECK(mon_xmsg_read_header(k, SERVER, rx.msg, got) == 1);
    CHECK(memcmp(got, hdr, 6) == 0);
    uint8_t buf[16] = { 0 };
    CHECK(mon_xmsg_read(k, SERVER, buf, 16u, 6, &n) == 1);
    CHECK(n == 5u && memcmp(buf, "HELLO", 5) == 0);
    CHECK(mon_xmsg_read_header(k, CLIENT, rx.msg, got) == MON_XE_BNY);   /* not the client's */

    CHECK(mon_xmsg_write(k, SERVER, MON_XF_OPT_RES, (const uint8_t *)"OK", 2u, 0, &n) == 1);
    CHECK(mon_xmsg_send(k, SERVER, 0, 0xFFFFFFFFu, sport) == 1);

    memset(&rx, 0, sizeof rx);
    CHECK(mon_xmsg_receive(k, CLIENT, 0, cport, &rx) == MON_XM_TNO);
    CHECK(rx.sender_magic == smagic && rx.length == 2u);
    CHECK(mon_xmsg_read(k, CLIENT, buf, 2u, 0, &n) == 1 && memcmp(buf, "OK", 2) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    mon_xmsg_stop(k);
}

static void test_queue_order_and_errors(void)
{
    MonXmsg *k = mon_xmsg_start(102u, test_atim2);
    uint16_t sport = 0, cport = 0, msg = 0;
    uint32_t smagic = 0, n = 0;
    CHECK(mon_xmsg_open(k, SERVER, &sport) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cport) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, sport, &smagic) == 1);

    /* A normal message, then a high-priority one: the high-priority one is received first. */
    CHECK(mon_xmsg_get(k, CLIENT, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"A", 1u, 0, &n) == 1);
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic, 0) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"B", 1u, 0, &n) == 1);
    CHECK(mon_xmsg_send(k, CLIENT, MON_XF_OPT_HIP, smagic, 0) == 1);
    MonXmsgReceived rx;
    uint8_t b = 0;
    CHECK(mon_xmsg_receive(k, SERVER, 0, sport, &rx) == MON_XM_THI);
    CHECK(mon_xmsg_read(k, SERVER, &b, 1u, 0, &n) == 1 && b == 'B');
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0, sport, &rx) == MON_XM_TNO);
    CHECK(mon_xmsg_read(k, SERVER, &b, 1u, 0, &n) == 1 && b == 'A');
    CHECK(mon_xmsg_release(k, SERVER) == 1);

    /* Odd displacement rounded up, the skipped byte 0 (MONXD; G513D 14). A write past the
     * buffer's end is XEILM and one at its end XEIDP, the message as it was (nd-lang probes G513C
     * 10 and 12, G513D 5, 6, 8, 9); an odd one that would pass the end is not measured. */
    CHECK(mon_xmsg_get(k, CLIENT, 6u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"XYZ", 3u, 1, &n) == 1);
    CHECK(n == 3u);
    uint8_t four[4] = { 9, 9, 9, 9 };
    CHECK(mon_xmsg_read(k, CLIENT, four, 4u, 0, &n) == 1 && n == 4u);
    CHECK(four[1] == 0 && four[2] == 'X' && four[3] == 'Y');
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"PQRS", 4u, 4, &n) == MON_XE_ILM);
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"PQ", 2u, 6, &n) == MON_XE_IDP);
    CHECK(mon_xmsg_write(k, CLIENT, 0, (const uint8_t *)"PQ", 2u, 5, &n) == MON_XMSG_NOT_BUILT);
    CHECK(mon_xmsg_read(k, CLIENT, four, 4u, 2, &n) == 1 && n == 3u && four[0] == 'X' && four[2] == 'Z');
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* Sizes and ports. */
    CHECK(mon_xmsg_get(k, CLIENT, MON_XMSG_MAX_MSG + 1u, &msg) == MON_XE_ILM);
    CHECK(mon_xmsg_receive(k, OTHER, 0, sport, &rx) == MON_XE_IPN);   /* another task's port */
    CHECK(mon_xmsg_close(k, OTHER, sport) == MON_XE_IPN);
    CHECK(mon_xmsg_get(k, CLIENT, 4u, &msg) == 1);
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic ^ 1u, 0) == MON_XE_IMA);
    CHECK(mon_xmsg_send(k, CLIENT, 0, (103u << 16) | 0x81u, 0) == MON_XMSG_NOT_BUILT);  /* other system */

    /* A closed port: its magic is no longer valid. */
    CHECK(mon_xmsg_close(k, SERVER, sport) == 1);
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic, 0) == MON_XE_IMA);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* All ports: X5PRT of them, then XENOP. */
    mon_xmsg_task_end(k, CLIENT);
    uint16_t p = 0;
    unsigned opened = 0;
    while (mon_xmsg_open(k, OTHER, &p) == 1) opened++;
    CHECK(opened == MON_XMSG_PORTS);
    CHECK(mon_xmsg_open(k, OTHER, &p) == MON_XE_NOP);
    CHECK(mon_xmsg_close(k, OTHER, -1) == 1);
    CHECK(mon_xmsg_open(k, OTHER, &p) == 1);
    mon_xmsg_stop(k);
}

/* XFOPN takes the port closed last; at the start the lowest (nd-lang probe MONXC on lane 2: 7, 10B,
 * 11B; close 10B, open: 10B; close 7, close 10B, open: 10B). */
static void test_port_order(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t a = 0, b = 0, c = 0, d = 0, e = 0;
    CHECK(mon_xmsg_open(k, CLIENT, &a) == 1 && a == 1u);
    CHECK(mon_xmsg_open(k, CLIENT, &b) == 1 && b == 2u);
    CHECK(mon_xmsg_open(k, CLIENT, &c) == 1 && c == 3u);
    CHECK(mon_xmsg_close(k, CLIENT, b) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &d) == 1 && d == 2u);
    CHECK(mon_xmsg_close(k, CLIENT, a) == 1);
    CHECK(mon_xmsg_close(k, CLIENT, d) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &e) == 1 && e == 2u);
    mon_xmsg_stop(k);
}

/* The 90-byte letter NOTIS-DS-NO-D04 writes before its first XFSND (sintranx MON-LOG call 24):
 * XSLET (101B) to the name *UEXPM, then its own parameters 8, -9, -10, -11, -12, -13. */
static const uint16_t NOTIS_LETTER[45] = {
    0000101, 0000126, 0177406, 0025125, 0042530, 0050115, 0004002, 0001430, 0173410, 0007400,
    0000144, 0000000, 0023337, 0173070, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040,
    0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0020040, 0000003,
    0052523, 0042522, 0047101, 0046505, 0040525, 0052110, 0047522, 0044532, 0046101, 0047107,
    0052501, 0043505, 0172400, 0172000, 0171400
};

static void letter_bytes(uint8_t *b)
{
    for (int i = 0; i < 45; i++) {
        b[2 * i] = (uint8_t)(NOTIS_LETTER[i] >> 8);
        b[2 * i + 1] = (uint8_t)NOTIS_LETTER[i];
    }
}

/* A letter to XROUT: XSLET to a name nobody holds comes back to the sender's port as type XMROU,
 * the same buffer, byte 1 = 2 (XRUNN), every other byte as sent (nd-lang probe MONXE on lane 2). */
static void test_xrout_letter(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint8_t sent[90], back[90];
    uint16_t port = 0, msg = 0;
    uint32_t n = 0;
    const char *why = NULL;
    letter_bytes(sent);
    CHECK(mon_xmsg_open(k, CLIENT, &port) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, sent, 90u, 0, &n) == 1 && n == 90u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, port) == 1);
    CHECK(mon_xmsg_release(k, CLIENT) == MON_XE_NDM);   /* the letter has left the task */
    CHECK(mon_xrout_serve(k, &why) == 1);
    MonXmsgReceived r;
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, port, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 90u && r.port == port);
    CHECK(mon_xmsg_read(k, CLIENT, back, 90u, 0, &n) == 1 && n == 90u);
    CHECK(back[1] == 2u);
    back[1] = sent[1];
    CHECK(memcmp(back, sent, 90u) == 0);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, port, &r) == 0);   /* nothing more */

    /* Another service: XROUT stops by name, and the letter stays with it. */
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    sent[1] = 0103u;   /* XSRNA, not built */
    CHECK(mon_xmsg_write(k, CLIENT, 0u, sent, 90u, 0, &n) == 1);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, port) == 1);
    why = NULL;
    CHECK(mon_xrout_serve(k, &why) == MON_XMSG_NOT_BUILT && why && strstr(why, "103B") != NULL);
    mon_xmsg_stop(k);

    /* The sender's port closed before XROUT answers: the secure return is not built. */
    k = mon_xmsg_start(100u, test_atim2);
    sent[1] = 0101u;
    CHECK(mon_xmsg_open(k, CLIENT, &port) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, sent, 90u, 0, &n) == 1);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, port) == 1);
    CHECK(mon_xmsg_close(k, CLIENT, port) == 1);
    why = NULL;
    CHECK(mon_xrout_serve(k, &why) == MON_XMSG_NOT_BUILT && why && strstr(why, "*UEXPM") != NULL);
    /* No port, no letter. */
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, 0u) == MON_XE_NDM);
    mon_xmsg_stop(k);

    /* Not secure (XFROU alone, CHAT:PROG's form): a letter to a name nobody holds comes back as the
     * secure one does, type XMROU, whole, byte 1 = XRUNN (nd-lang probe MXRO E, F, K, L on lane 2 with
     * an XFRCV that waits, *CHAT and NFS-FSTAD-A00's *TADADM letter;
     * docs/measurements/xmsg-round5-lane2-2026-12-14.md section 5; the same seen in a guest MON trace of
     * NFS-FSTAD-A00). MONXS's no-wait XFRCV straight after the send read before XROUT had run. With the
     * sender's port closed: not measured, stopped by name. */
    k = mon_xmsg_start(100u, test_atim2);
    CHECK(mon_xmsg_open(k, CLIENT, &port) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, sent, 90u, 0, &n) == 1);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, 0u, port) == 1);
    CHECK(mon_xrout_serve(k, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, port, &r) == MON_XM_ROU && r.msg == msg && r.length == 90u);
    CHECK(mon_xmsg_read(k, CLIENT, back, 90u, 0, &n) == 1 && n == 90u && back[1] == 2u
          && memcmp(back + 2, sent + 2, 88u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, sent, 90u, 0, &n) == 1);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, 0u, port) == 1);
    CHECK(mon_xmsg_close(k, CLIENT, port) == 1);
    why = NULL;
    CHECK(mon_xrout_serve(k, &why) == MON_XMSG_NOT_BUILT && why != NULL);
    mon_xmsg_stop(k);
}

/* XFWTF: the program waits on its own thread (mon_xmsg_wait) for the event counter the kernel
 * moves whenever a message is queued on a port (plan-xmsg section 7). */
static void test_wait(void)
{
    uint64_t events = 0;
    volatile int stop = 0;
    MonXmsg *k = mon_xmsg_start(102u, test_atim2);
    mon_xmsg_set_events(k, &events);
    uint16_t cport = 0, sport = 0, msg = 0;
    CHECK(mon_xmsg_open(k, SERVER, &sport) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cport) == 1);
    uint32_t smagic = 0;
    CHECK(mon_xmsg_p2m(k, SERVER, sport, &smagic) == 1);
    MonXmsgReceived rx;
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WTF, sport, &rx) == MON_XMSG_WAIT);
    uint64_t ticket = mon_xmsg_events(k);
    const MonXmsgWait w = { &stop, &events };
    CHECK(mon_xmsg_wait((void *)&w, ticket, 0) == MON_WAIT_TIMEOUT);   /* nothing came */
    CHECK(mon_xmsg_get(k, CLIENT, 16u, &msg) == 1);
    CHECK(mon_xmsg_events(k) == ticket);                              /* a buffer is no message on a port */
    CHECK(mon_xmsg_send(k, CLIENT, 0, smagic, cport) == 1);
    CHECK(mon_xmsg_events(k) != ticket);
    CHECK(mon_xmsg_wait((void *)&w, ticket, -1) == MON_WAIT_WOKEN);   /* the send wakes the wait */
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WTF, sport, &rx) == MON_XM_TNO);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    /* XROUT's answer to a letter is a message queued on the sender's port too. */
    ticket = mon_xmsg_events(k);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    {
        uint8_t letter[90];
        uint32_t n = 0;
        letter_bytes(letter);   /* NOTIS-DS-NO-D04's XSLET to *UEXPM, which nobody holds */
        CHECK(mon_xmsg_write(k, CLIENT, 0, letter, sizeof letter, 0, &n) == 1);
    }
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, cport) == 1);
    CHECK(mon_xmsg_events(k) == ticket);   /* a letter queued for XROUT is not on a port yet */
    const char *why = NULL;
    const int served = mon_xrout_serve(k, &why);
    CHECK(served == 1);
    CHECK(mon_xmsg_events(k) != ticket);
    /* The run ends: the wait is given up at once. */
    ticket = mon_xmsg_events(k);
    stop = 1;
    CHECK(mon_xmsg_wait((void *)&w, ticket, -1) == MON_WAIT_ABORTED);
    mon_xmsg_stop(k);
}

/* The hashed magic number XFRCV gives in A (RPORT): the XMSG kernel L03, MFRCV 126217B-126221B
 * (NDInsight XMSG-KERNEL-L03.BPUN, carved 2026-12-05): LDD 140,B (A the system, D the low word),
 * SHA ZIN 13 (A shifted left 11), REXO SD DA (A := A XOR D). Lane 2 (system 100) gave 021666B
 * for the low word 001666B (nd-lang probe MONXA K): 100 << 11 is 020000B in 16 bits. */
static void test_hashed_magic(void)
{
    CHECK(mon_xmsg_hashed_magic((100u << 16) | 001666u) == 021666u);   /* MONXA E, K */
    CHECK(mon_xmsg_hashed_magic((100u << 16) | 002050u) == 022050u);
    CHECK(mon_xmsg_hashed_magic((900u << 16) | 001666u) == 021666u);   /* 900 << 11 = 020000B too */
    CHECK(mon_xmsg_hashed_magic((102u << 16) | 001666u) == (uint16_t)(030000u ^ 001666u));
    /* a port of 100B or more: bit 13 of the low word meets the system's bits - XOR, not OR */
    CHECK(mon_xmsg_hashed_magic((100u << 16) | (0100u << 7) | 5u) == (uint16_t)(020000u ^ 020005u));
    CHECK(mon_xmsg_hashed_magic((100u << 16) | (0100u << 7) | 5u) == 000005u);
}

/* The XSNAM letter of the real XMP-100-1-B02 XMPOPNM (sintranx MON-LOG of RXECHO): serial S,
 * service B (102B), length 8, parameter -1 of 5 bytes XECHO; 12 bytes. And XPING's XSLET letter
 * to XECHO with PING 1 after the parameters; 18 bytes. */
static const uint8_t XSNAM_XECHO[12] = {0123, 0102, 0, 010, 0377, 5, 'X', 'E', 'C', 'H', 'O', 0};
static const uint8_t XSLET_XECHO[18] = {0173, 0101, 0, 010, 0377, 5, 'X', 'E', 'C', 'H', 'O', 0,
                                        'P', 'I', 'N', 'G', ' ', '1'};

/* One letter from task's port to XROUT, served. Returns what mon_xrout_serve gave. */
static int letter(MonXmsg *k, MonXmsgTask task, uint16_t port, const uint8_t *b, uint32_t n,
                  uint32_t options, uint16_t *msg, const char **why)
{
    uint32_t w = 0;
    CHECK(mon_xmsg_get(k, task, n, msg) == 1);
    CHECK(mon_xmsg_write(k, task, 0u, b, n, 0, &w) == 1 && w == n);
    CHECK(mon_xmsg_send_xrout(k, task, options, port) == 1);
    *why = NULL;
    return mon_xrout_serve(k, why);
}

/* XROUT's names, nd-lang probes MONXT and MONXV on lane 2 (docs/measurements/xmsg-names-2026-12-05.md):
 * XSNAM answered in the same element, type XMROU, 4 bytes long: serial, status, length 0 (XRSOK 0,
 * XRDDF 3 when another port has the name); an XSLET to a held name goes to the holder's port as it
 * was sent, type XMROU, the sender's magic, nothing back to the sender; the name goes when its
 * port is closed (XFCLS, and the end of the program). */
static void test_xrout_names(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, op = 0, cp = 0, msg = 0, msg2 = 0;
    uint32_t n = 0, smagic = 0, cmagic = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, sp, &smagic) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);   /* XFROU alone, as XMPOPNM */
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 4u && r.sender_magic == smagic);
    CHECK(mon_xmsg_read(k, SERVER, back, 12u, 0, &n) == 1 && n == 4u);
    CHECK(back[0] == 0123u && back[1] == 0u && back[2] == 0u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);

    /* The same name from another port: XRDDF. */
    CHECK(mon_xmsg_open(k, OTHER, &op) == 1);
    CHECK(letter(k, OTHER, op, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, OTHER, 0u, op, &r) == MON_XM_ROU && r.msg == msg && r.length == 4u);
    CHECK(mon_xmsg_read(k, OTHER, back, 12u, 0, &n) == 1 && n == 4u && back[1] == 3u && back[2] == 0u);
    CHECK(mon_xmsg_release(k, OTHER) == 1);

    /* XPING's letter to the held name: on the holder's port, as sent. */
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_p2m(k, CLIENT, cp, &cmagic) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_XECHO, 18u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == 0);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 18u && r.sender_magic == cmagic);
    CHECK(mon_xmsg_read(k, SERVER, back, 18u, 0, &n) == 1 && n == 18u && memcmp(back, XSLET_XECHO, 18u) == 0);
    /* XFMST of the letter (nd-lang probe MONXZ O, R on lane 2): type XMROU, the SENDER's magic
     * number (the client's, not XROUT's), the length; the same after the read. */
    {
        uint32_t len = 0, magic = 0;
        int type = -1;
        CHECK(mon_xmsg_status(k, SERVER, msg, &len, &type, &magic) == 1);
        CHECK(type == MON_XM_ROU && magic == cmagic && len == 18u);
        CHECK(mon_xmsg_release(k, SERVER) == 1);
        /* a released element: XEBFC (MONXZ T) */
        CHECK(mon_xmsg_status(k, SERVER, msg, &len, &type, &magic) == MON_XE_BFC);
    }

    /* The holder closes its port: the name is gone, a secure letter comes back XRUNN. */
    CHECK(mon_xmsg_close(k, SERVER, sp) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_XECHO, 18u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 18u);
    CHECK(mon_xmsg_read(k, CLIENT, back, 18u, 0, &n) == 1 && back[1] == 2u);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* Now OTHER may have it; its program ends and the name goes with it (MONXV). */
    CHECK(letter(k, OTHER, op, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, OTHER, 0u, op, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_read(k, OTHER, back, 12u, 0, &n) == 1 && n == 4u && back[1] == 0u);
    mon_xmsg_task_end(k, OTHER);
    CHECK(letter(k, CLIENT, cp, XSLET_XECHO, 18u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_read(k, CLIENT, back, 18u, 0, &n) == 1 && back[1] == 2u);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* The holder's port closed while its program still holds a letter delivered by the name:
     * lane 2 then answered the next letters out of order (MONXT ] c); stopped by name. */
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_XECHO, 18u, 0u, &msg2, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg2);
    CHECK(mon_xmsg_close(k, SERVER, sp) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_XECHO, 18u, MON_XF_OPT_SEC, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "named port was closed") != NULL && strstr(why, "M70") == NULL);
    mon_xmsg_stop(k);

    /* A second name for a port that has one, and the same name again from its holder: not
     * measured, stopped by name. */
    k = mon_xmsg_start(100u, test_atim2);
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "XECHO") != NULL);
    mon_xmsg_stop(k);
}

/* XSGIN (82) to the local XROUT, nd-lang probe MONZI on lane 2 (docs/measurements/
 * xrout-held-letter-2026-12-09.md), sent secure as DS-SERVICE-C02 sends it (XFSND 023014B):
 * the local system's own name answers 00 00 00 04 02 02 <the local number>; a name XROUT does
 * not know answers 00 02 00 00 (XRUNN, no parameters). The name of a named port is not measured:
 * stopped by name. */
static void test_xrout_xsgin(void)
{
    static const uint8_t own[12] = {0, 0122, 0, 010, 0377, 5, 'L', 'A', 'N', 'E', 'A', 0};
    static const uint8_t other[14] = {0, 0122, 0, 012, 0377, 8, 'S', 'I', 'N', 'T', 'R', 'A', 'N', 'X'};
    static const uint8_t port_name[12] = {0, 0122, 0, 010, 0377, 5, 'X', 'E', 'C', 'H', 'O', 0};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t cp = 0, sp = 0, msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    mon_xmsg_set_name(k, "LANEA");
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);

    CHECK(letter(k, CLIENT, cp, own, 12u, MON_XF_OPT_SEC, &msg, &why) == 1);   /* MONZI 2 */
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 8u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 12u, 0, &n) == 1 && n == 8u);
    {
        static const uint8_t want[8] = {0, 0, 0, 4, 2, 2, 0, 0144};
        CHECK(memcmp(back, want, 8u) == 0);
    }
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    CHECK(letter(k, CLIENT, cp, other, 14u, MON_XF_OPT_SEC, &msg, &why) == 1);   /* MONZI 3 */
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 4u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 14u, 0, &n) == 1 && n == 4u);
    CHECK(back[0] == 0u && back[1] == 2u && back[2] == 0u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, CLIENT, cp, port_name, 12u, MON_XF_OPT_SEC, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "XSGIN XECHO, the name of a port") != NULL);
    mon_xmsg_stop(k);
}

/* A program's XMSG at its end, nd-lang probes MONZJ then MONZI on lane 2 (docs/measurements/
 * xmsg-release-at-program-end-2026-12-09.md): MONZJ opened a port, took a buffer, sent the XSGNI
 * letter to XROUT secure and ended (MON 0, and ESCAPE) without reading the answer; the next program
 * got the same port (11B) and the same element (XFGET A 161616B), and XROUT answered it as usual.
 * In ndmonlib a letter XROUT stops on by name stays XROUT's current one; the stop ends the program,
 * and at that end the letter goes as the unread answer went on lane 2 (BUGS M107). */
static void test_xrout_program_end(void)
{
    static const uint8_t gni[4] = {0, 0105, 0, 0};
    static const uint8_t other[14] = {0, 0122, 0, 012, 0377, 8, 'S', 'I', 'N', 'T', 'R', 'A', 'N', 'X'};
    static const uint8_t port_name[12] = {0, 0122, 0, 010, 0377, 5, 'X', 'E', 'C', 'H', 'O', 0};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t cp = 0, cp2 = 0, sp = 0, msg = 0, msg2 = 0;
    uint32_t w = 0;
    const char *why = NULL;
    MonXmsgReceived r;
    mon_xmsg_set_name(k, "LANEA");   /* MONZI run B's local name */

    /* MONZJ: answered, never read, the program ends. */
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    /* As MONZJ: XFGET 2000B, the 4-byte letter written into it, XFSND 023014B. */
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, gni, 4u, 0, &w) == 1 && w == 4u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, cp) == 1);
    CHECK(mon_xrout_serve(k, &why) == 1);
    mon_xmsg_task_end(k, CLIENT);
    CHECK(mon_xmsg_open(k, OTHER, &cp2) == 1 && cp2 == cp);
    CHECK(letter(k, OTHER, cp2, other, 14u, MON_XF_OPT_SEC, &msg2, &why) == 1 && msg2 == msg);
    CHECK(mon_xmsg_receive(k, OTHER, 0u, cp2, &r) == MON_XM_ROU && r.length == 4u);
    CHECK(mon_xmsg_release(k, OTHER) == 1);
    mon_xmsg_task_end(k, OTHER);

    /* A letter XROUT stops on by name: the stop ends the program; the next program's letter is
     * answered, not refused with "still holds a letter". */
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(letter(k, CLIENT, cp, port_name, 12u, MON_XF_OPT_SEC, &msg, &why) == MON_XMSG_NOT_BUILT);
    mon_xmsg_task_end(k, CLIENT);
    CHECK(mon_xmsg_open(k, OTHER, &cp2) == 1 && cp2 == cp);
    CHECK(letter(k, OTHER, cp2, other, 14u, MON_XF_OPT_SEC, &msg2, &why) == 1);
    CHECK(why == NULL || strstr(why, "still holds") == NULL);
    CHECK(msg2 == msg);   /* the held letter's element is free again */
    CHECK(mon_xmsg_receive(k, OTHER, 0u, cp2, &r) == MON_XM_ROU && r.length == 4u);
    mon_xmsg_stop(k);
}

/* Two XMSG kernels in one process (sintranx PLAN L4): each has its own system name, so XSGIN of
 * its own name gives its own number (MONZI 2 as above) with no process-wide name set. */
static void test_two_kernels_own_names(void)
{
    static const uint8_t lanea[12] = {0, 0122, 0, 010, 0377, 5, 'L', 'A', 'N', 'E', 'A', 0};
    static const uint8_t laneb[12] = {0, 0122, 0, 010, 0377, 5, 'L', 'A', 'N', 'E', 'B', 0};
    MonXmsg *ka = mon_xmsg_start(100u, test_atim2);
    MonXmsg *kb = mon_xmsg_start(200u, test_atim2);
    uint16_t cpa = 0, cpb = 0, msg = 0;
    uint32_t n = 0;
    uint8_t back[16];
    const char *why = NULL;
    MonXmsgReceived r;
    mon_xmsg_system_set_name("");
    mon_xmsg_set_name(ka, "LANEA");
    mon_xmsg_set_name(kb, "LANEB");
    CHECK(strcmp(mon_xmsg_name_of(ka), "LANEA") == 0 && strcmp(mon_xmsg_name_of(kb), "LANEB") == 0);
    CHECK(mon_xmsg_open(ka, CLIENT, &cpa) == 1);
    CHECK(mon_xmsg_open(kb, CLIENT, &cpb) == 1);

    CHECK(letter(ka, CLIENT, cpa, lanea, 12u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(ka, CLIENT, 0u, cpa, &r) == MON_XM_ROU && r.length == 8u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(ka, CLIENT, back, 12u, 0, &n) == 1 && n == 8u);
    CHECK(back[1] == 0u && back[6] == 0u && back[7] == 0144u);   /* 100 */
    CHECK(mon_xmsg_release(ka, CLIENT) == 1);

    CHECK(letter(kb, CLIENT, cpb, laneb, 12u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(kb, CLIENT, 0u, cpb, &r) == MON_XM_ROU && r.length == 8u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(kb, CLIENT, back, 12u, 0, &n) == 1 && n == 8u);
    CHECK(back[1] == 0u && back[6] == 0u && back[7] == 0310u);   /* 200 */
    CHECK(mon_xmsg_release(kb, CLIENT) == 1);

    /* A's name is not B's: XSGIN LANEA on B is not the local row (the MONZI 3 answer, 2). */
    CHECK(letter(kb, CLIENT, cpb, lanea, 12u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(kb, CLIENT, 0u, cpb, &r) == MON_XM_ROU && r.length == 4u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(kb, CLIENT, back, 12u, 0, &n) == 1 && n == 4u && back[1] == 2u);
    CHECK(mon_xmsg_release(kb, CLIENT) == 1);
    mon_xmsg_stop(ka);
    mon_xmsg_stop(kb);
}

/* The XSCRS letter nd-lang's OCHATSV sends through XMP-500-B02 XMPOPCN (sintranx MON-LOG): serial
 * S, service 120B, length 20B, parameter -1 *CHAT, parameter 2 16 (seats), parameter 3 1; and an
 * XSLET to *CHAT with HI. */
static const uint8_t XSCRS_CHAT[20] = {0123, 0120, 0, 020, 0377, 5, '*', 'C', 'H', 'A', 'T', 0,
                                       2, 2, 0, 020, 3, 2, 0, 1};
static const uint8_t XSLET_CHAT[14] = {0173, 0101, 0, 010, 0377, 5, '*', 'C', 'H', 'A', 'T', 0, 'H', 'I'};

/* XSCRS (120B), nd-lang probe MONYB on lane 2 (docs/measurements/xmsg-xscrs-2026-12-05.md there):
 * answered as XSNAM - the same element, XMROU, 4 bytes, XRSOK (E), XRDDF from another port (L); an
 * XSLET to the name reaches the holder as sent with the sender's magic, nothing back (S, V). A letter
 * past the seats given (COSMOS Programmer Guide ND-60.164.3 3.3: XROUT takes one per letter it
 * forwards; not measured on lane 2) stops by name. */
static void test_xrout_xscrs(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, op = 0, cp = 0, msg = 0;
    uint32_t n = 0, cmagic = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSCRS_CHAT, 20u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.length == 4u);
    CHECK(mon_xmsg_read(k, SERVER, back, 20u, 0, &n) == 1 && n == 4u && back[0] == 0123u && back[1] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_open(k, OTHER, &op) == 1);
    CHECK(letter(k, OTHER, op, XSCRS_CHAT, 20u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, OTHER, 0u, op, &r) == MON_XM_ROU && r.length == 4u);
    CHECK(mon_xmsg_read(k, OTHER, back, 20u, 0, &n) == 1 && back[1] == 3u);
    CHECK(mon_xmsg_release(k, OTHER) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_p2m(k, CLIENT, cp, &cmagic) == 1);
    for (int i = 0; i < 16; i++) {
        CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
        CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == 0);
        CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.length == 14u
              && r.sender_magic == cmagic);
        CHECK(mon_xmsg_read(k, SERVER, back, 14u, 0, &n) == 1 && n == 14u && memcmp(back, XSLET_CHAT, 14u) == 0);
        CHECK(mon_xmsg_release(k, SERVER) == 1);
    }
    /* The 17th: no seat left. It comes back to the sender, not secure and still returned, in the
     * same element, type XMROU, the whole letter with byte 1 = 30 (XRBUS, "Service points busy",
     * XMSG-PL-VALUES-L.INCL); nothing on the holder's port (nd-lang probe MONYC S, b on lane 2). */
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == 0);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 14u
          && r.sender_magic == cmagic);
    CHECK(mon_xmsg_read(k, CLIENT, back, 14u, 0, &n) == 1 && n == 14u && back[0] == 0173u && back[1] == 30u
          && memcmp(back + 2, XSLET_CHAT + 2, 12u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    /* the same with XFSEC: not measured, stopped by name */
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, MON_XF_OPT_SEC, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "seat") != NULL);
    mon_xmsg_stop(k);

    /* XSCRS with parameter 2 (the seats) and no parameter 3, the form of NOTIS-DS DSBS (2 seats, *BASERVER)
     * and DSDS (25, *DSSERVER): answered XRSOK, and the name takes as many letters as parameter 2 says.
     * nd-lang probe MXSA on lane 2 (2 seats, nothing reads the holder's port): the first two non-secure
     * XSLETs got nothing back at the no-wait XFRCV, the third to ninth came back whole, byte 1 = XRBUS
     * (075436B ...). Probe MXSB (25 seats): all nine got nothing back. nd-lang
     * docs/measurements/xmsg-200b-plan-2026-12-18.md section 5. */
    for (int f = 0; f < 2; f++) {
        const uint8_t seats = f == 0 ? 2u : 25u;
        const uint8_t with_p2[16] = {0123, 0120, 0, 014, 0377, 5, '*', 'C', 'H', 'A', 'T', 0, 2, 2, 0, seats};
        k = mon_xmsg_start(100u, test_atim2);
        CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
        CHECK(letter(k, SERVER, sp, with_p2, 16u, 0u, &msg, &why) == 1);
        CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.length == 4u);
        CHECK(mon_xmsg_read(k, SERVER, back, 20u, 0, &n) == 1 && n == 4u && back[0] == 0123u && back[1] == 0u);
        CHECK(mon_xmsg_release(k, SERVER) == 1);
        CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
        for (int i = 0; i < 9; i++) {
            CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
            if (i < (int)seats) {
                CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == 0);
            } else {
                CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 14u);
                CHECK(mon_xmsg_read(k, CLIENT, back, 14u, 0, &n) == 1 && n == 14u && back[1] == 30u);
                CHECK(mon_xmsg_release(k, CLIENT) == 1);
            }
        }
        mon_xmsg_stop(k);
    }

    /* XSCRS without parameter 2: parameter -1 alone (nd-lang probes MXRA, MXRF, MXRG *XFTG on lane 2) and
     * parameter -1 with parameter 3 = 1 (MXRA, MXRH, MXRI; the form of COS-XFTRA-E02 and VISI-SERVER-A05).
     * Answered XRSOK; the name takes no letter: each non-secure XSLET (XFSND 2014B) comes back to the
     * sender, type XMROU, whole, byte 1 = XRBUS, nothing on the holder's port (MXRI: nine of nine, each
     * read back as 075436B ...). nd-lang docs/measurements/xmsg-round5-lane2-2026-12-14.md section 1.
     * Parameter 2 = 0 with no parameter 3 (WP-PRINT's letter, 051520 000014 177406 "client" 001002 000000):
     * the same, XRSOK then XRBUS, nothing on the holder's port (nd-lang probes MXRP, MXRQ; section 6). */
    static const uint8_t only_p1[12] = {0123, 0120, 0, 010, 0377, 5, '*', 'C', 'H', 'A', 'T', 0};
    static const uint8_t p3_only[16] = {0123, 0120, 0, 014, 0377, 5, '*', 'C', 'H', 'A', 'T', 0, 3, 2, 0, 1};
    static const uint8_t p2_zero[16] = {0123, 0120, 0, 014, 0377, 5, '*', 'C', 'H', 'A', 'T', 0, 2, 2, 0, 0};
    const uint8_t *forms[3] = {only_p1, p3_only, p2_zero};
    const uint32_t lens[3] = {12u, 16u, 16u};
    for (int f = 0; f < 3; f++) {
        k = mon_xmsg_start(100u, test_atim2);
        CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
        CHECK(letter(k, SERVER, sp, forms[f], lens[f], 0u, &msg, &why) == 1);
        CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.length == 4u);
        CHECK(mon_xmsg_read(k, SERVER, back, 20u, 0, &n) == 1 && n == 4u && back[1] == 0u);
        CHECK(mon_xmsg_release(k, SERVER) == 1);
        CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
        for (int i = 0; i < 9; i++) {
            CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
            CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == 0);
            CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg && r.length == 14u);
            CHECK(mon_xmsg_read(k, CLIENT, back, 14u, 0, &n) == 1 && n == 14u && back[0] == 0173u && back[1] == 30u
                  && memcmp(back + 2, XSLET_CHAT + 2, 12u) == 0);
            CHECK(mon_xmsg_release(k, CLIENT) == 1);
        }
        mon_xmsg_stop(k);
    }
}

/* The XSNAM letter of IDB-XREF (sintranx MON-LOG 2026-12-18): serial 0, 102B, the length field 36B (30) in a
 * 30-byte letter - the field counts the whole letter, the 4-byte header too - parameter -1 of 20B bytes
 * "A-XREF-OUT" and six spaces, then 8 zero bytes, sent secure (XFSND 3014B). nd-lang probe MXTA on lane 2
 * (docs/measurements/xmsg-200b-plan-2026-12-18.md section 7): XROUT answered in the same element, XMROU,
 * 4 bytes, serial 0, XRSOK. A length field over the letter by any other amount is not measured. */
static void test_xrout_idb_xref_length(void)
{
    static const uint8_t idb[30] = {0, 0102, 0, 036, 0377, 020, 'A', '-', 'X', 'R', 'E', 'F', '-', 'O', 'U', 'T',
                                    ' ', ' ', ' ', ' ', ' ', ' ', 0, 0, 0, 0, 0, 0, 0, 0};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, idb, 30u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.length == 4u);
    CHECK(mon_xmsg_read(k, SERVER, back, 32u, 0, &n) == 1 && n == 4u && back[0] == 0u && back[1] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    /* IDB-XREF's second letter: XSLET (101B), field 74B in a 60-byte letter, -1 "A-DBSERV-IN" and spaces, -2 of
     * 2 bytes "A-", sent secure. nd-lang probe MXTB on lane 2: back on the sending port, XMROU, the whole 60
     * bytes, byte 1 = 041B (33, XRUKS), the rest as sent. */
    static const uint16_t w2[30] = {000501, 000074, 0177420, 040455, 042102, 051505, 051126, 026511, 047040, 020040,
                                    020040, 0177002, 040455, 020040, 020040, 020040, 020040, 020040, 020040, 020040,
                                    0, 0, 040455, 054122, 042506, 026517, 052524, 020040, 020040, 020040};
    uint8_t let2[60], back2[64];
    for (int i = 0; i < 30; i++) {
        let2[2 * i] = (uint8_t)(w2[i] >> 8);
        let2[2 * i + 1] = (uint8_t)w2[i];
    }
    CHECK(letter(k, SERVER, sp, let2, 60u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.length == 60u);
    CHECK(mon_xmsg_read(k, SERVER, back2, 64u, 0, &n) == 1 && n == 60u && back2[0] == 1u && back2[1] == 041u
          && memcmp(back2 + 2, let2 + 2, 58u) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    /* a field 2 bytes over the whole letter: not measured, stopped by name */
    uint8_t over[30];
    memcpy(over, idb, 30u);
    over[3] = 040u;
    CHECK(mon_xmsg_open(k, OTHER, &sp) == 1);
    CHECK(letter(k, OTHER, sp, over, 30u, MON_XF_OPT_SEC, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "XRMTL") != NULL);
    mon_xmsg_stop(k);
}

/* XSNSP (121B), nd-lang probe MONYC on lane 2 (docs/measurements/xmsg-xsnsp-2026-12-05.md there),
 * with a connection port of ONE seat (XSCRS parameter 2 = 1): the first XSLET reaches the holder,
 * the second comes back XRBUS; the letter of the real XMP-500-B02 XMPINFC (nd-lang's OCHATSV,
 * sintranx MON-LOG: serial 0, service 121B, length 4, parameter 1 = 1), sent with XFROU alone from
 * the connection port, is answered there in the same element, type XMROU, 4 bytes: serial, XRSOK,
 * length 0; the next XSLET reaches the holder again. An XSNSP with parameter 2 and no parameter 1
 * (the first MONYC run) is answered XRMMP (6) in the same way and gives no seat. */
static const uint8_t XSCRS_CHAT1[20] = {0123, 0120, 0, 020, 0377, 5, '*', 'C', 'H', 'A', 'T', 0,
                                        2, 2, 0, 1, 3, 2, 0, 1};
static const uint8_t XSNSP_ONE[8] = {0, 0121, 0, 4, 1, 2, 0, 1};
static const uint8_t XSNSP_P2[8] = {0, 0121, 0, 4, 2, 2, 0, 1};
static void test_xrout_xsnsp(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, cp = 0, op = 0, msg = 0;
    uint32_t n = 0, smagic = 0, cmagic = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, sp, &smagic) == 1);
    CHECK(letter(k, SERVER, sp, XSCRS_CHAT1, 20u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.length == 4u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_p2m(k, CLIENT, cp, &cmagic) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);           /* L: the seat */
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg); /* M */
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);           /* S: none left */
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg); /* b */
    CHECK(mon_xmsg_read(k, CLIENT, back, 14u, 0, &n) == 1 && back[1] == 30u);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* W: XSNSP 1, answered on the server's port (\) */
    CHECK(letter(k, SERVER, sp, XSNSP_ONE, 8u, 0u, &msg, &why) == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 4u && r.sender_magic == smagic);
    CHECK(mon_xmsg_read(k, SERVER, back, 8u, 0, &n) == 1 && n == 4u);
    CHECK(back[0] == 0u && back[1] == 0u && back[2] == 0u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    /* [ and _: a seat again */
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == 0);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.sender_magic == cmagic);
    CHECK(mon_xmsg_release(k, SERVER) == 1);

    /* parameter 2 and no parameter 1: XRMMP, no seat */
    CHECK(letter(k, SERVER, sp, XSNSP_P2, 8u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU && r.msg == msg && r.length == 4u);
    CHECK(mon_xmsg_read(k, SERVER, back, 8u, 0, &n) == 1 && n == 4u && back[1] == 6u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, CLIENT, cp, XSLET_CHAT, 14u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == 0);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU && r.msg == msg);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    /* not measured, stopped by name: a count of 0 */
    mon_xmsg_stop(k);
    k = mon_xmsg_start(100u, test_atim2);
    static const uint8_t zero[8] = {0, 0121, 0, 4, 1, 2, 0, 0};
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(letter(k, SERVER, sp, XSCRS_CHAT1, 20u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(letter(k, SERVER, sp, zero, 8u, 0u, &msg, &why) == MON_XMSG_NOT_BUILT);
    CHECK(why && strstr(why, "XSNSP") != NULL);
    mon_xmsg_stop(k);
}

/* XSNSP from a port that is not a connection port, nd-lang probe MONYD on lane 2
 * (docs/measurements/xmsg-xsnsp-2026-12-05.md there, section MONYD): from a port named with XSNAM
 * (as the chat server's CHAT-ADMIN and trunk ports, XMPOPNM) it is answered on that port in the
 * same element, type XMROU, 4 bytes: serial, XRNSE (31, "This is not a service port"), length 0
 * (MONYD L, M); from a port with no name the same with XRUNM (7, "Unknown magic number") (T, U).
 * XMSG-PL-VALUES-L.INCL lines 253, 277. */
static void test_xrout_xsnsp_not_service(void);

/* XSLET with parameter -2, a remote system name, measured on lane 2 with the real CHATSV RT-started
 * by ndchat's CHATRT:MODE and CHAT-MON START-TRUNK 102 / 103 (nd-lang
 * docs/measurements/xmsg-chat-chain-lane2-2026-12-06.md; nd100x ND100X_GUEST_MON_TRACE): the trunk
 * port, named CHAT-TRUNK with XSNAM, sends with XFROU alone (XFSND T 002014B) the 32-byte letter
 * below (serial 173B, XSLET, length 18, -1 CHAT-TRUNK, -2 "D102", then 10 bytes past the declared
 * length). XROUT gave the whole 32 bytes back to the sending port, byte 1 = 33 (XRUKS, "Unknown
 * remote system name or number", XMSG-PL-VALUES-L.INCL line 279), every other byte as sent; CHATSV
 * read it there as an XROUT message of 32 bytes. Nothing reached the holder of CHAT-TRUNK as a
 * letter. The same for D100 and D103 (nine letters). */
static const uint8_t XSNAM_TRUNK[16] = {0123, 0102, 0, 014, 0377, 012, 'C', 'H', 'A', 'T', '-', 'T', 'R', 'U', 'N', 'K'};
static const uint8_t XSLET_D102[32] = {0173, 0101, 0, 022, 0377, 012, 'C', 'H', 'A', 'T', '-', 'T', 'R', 'U',
                                       'N', 'K', 0376, 4, 'D', '1', '0', '2', '0', 0, 0, 6, 0, 'F', 'J', 'E', 'L', 'L'};
static void test_xrout_remote_system(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t tp = 0, msg = 0;
    uint32_t n = 0, tmagic = 0;
    uint8_t back[40];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &tp) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, tp, &tmagic) == 1);
    CHECK(letter(k, SERVER, tp, XSNAM_TRUNK, 16u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, tp, &r) == MON_XM_ROU && r.length == 4u);
    CHECK(mon_xmsg_read(k, SERVER, back, 4u, 0, &n) == 1 && back[1] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    const int st = letter(k, SERVER, tp, XSLET_D102, 32u, 0u, &msg, &why);
    CHECK(st == 1);
    if (st != 1) printf("  why: %s\n", why ? why : "(none)");
    CHECK(mon_xmsg_receive(k, SERVER, 0u, tp, &r) == MON_XM_ROU && r.msg == msg && r.length == 32u);
    CHECK(mon_xmsg_read(k, SERVER, back, 32u, 0, &n) == 1 && n == 32u && back[0] == 0173u && back[1] == 33u
          && memcmp(back + 2, XSLET_D102 + 2, 30u) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, tp, &r) == 0);   /* nothing else: not delivered to the holder */
    mon_xmsg_stop(k);
}

/* A secure XSLET with parameter -2 naming a system that is not defined: the letter of the real
 * COS-CONN-TO-E02 at C-T: CONNECT-TO NOSUCH, 00 41 00 12 FF 07 "*TADADM" 00 FE 06 "NOSUCH", sent with
 * XFROU + XFSEC (XFSND T 003014B). nd-lang probe MONMS on lane 2 (docs/measurements/
 * cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 4): XFRCV+XFWTF on the sending port gave T 2
 * (XMROU), X 26B, and XFREA read the 22 bytes as sent with byte 1 = 33 (XRUKS): the same as the
 * non-secure letter above. */
static const uint8_t XSLET_NOSUCH[22] = {0, 0101, 0, 022, 0377, 7, '*', 'T', 'A', 'D', 'A', 'D', 'M', 0,
                                         0376, 6, 'N', 'O', 'S', 'U', 'C', 'H'};
static void test_xrout_remote_system_secure(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t tp = 0, msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &tp) == 1);
    const int st = letter(k, SERVER, tp, XSLET_NOSUCH, 22u, MON_XF_OPT_SEC, &msg, &why);
    CHECK(st == 1);
    if (st != 1) printf("  why: %s\n", why ? why : "(none)");
    CHECK(mon_xmsg_receive(k, SERVER, 0u, tp, &r) == MON_XM_ROU && r.msg == msg && r.length == 22u);
    CHECK(mon_xmsg_read(k, SERVER, back, 22u, 0, &n) == 1 && n == 22u && back[0] == 0u && back[1] == 33u
          && memcmp(back + 2, XSLET_NOSUCH + 2, 20u) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, tp, &r) == 0);
    mon_xmsg_stop(k);
}

static void test_xrout_xsnsp_not_service(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, op = 0, msg = 0;
    uint32_t n = 0, smagic = 0, omagic = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, sp, &smagic) == 1);
    CHECK(letter(k, SERVER, sp, XSNAM_XECHO, 12u, 0u, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    why = NULL;
    CHECK(letter(k, SERVER, sp, XSNSP_ONE, 8u, 0u, &msg, &why) == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k, SERVER, 0u, sp, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 4u && r.sender_magic == smagic);
    CHECK(mon_xmsg_read(k, SERVER, back, 8u, 0, &n) == 1 && n == 4u);
    CHECK(back[0] == 0u && back[1] == 31u && back[2] == 0u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, SERVER) == 1);

    CHECK(mon_xmsg_open(k, OTHER, &op) == 1);
    CHECK(mon_xmsg_p2m(k, OTHER, op, &omagic) == 1);
    why = NULL;
    CHECK(letter(k, OTHER, op, XSNSP_ONE, 8u, 0u, &msg, &why) == 1);
    memset(&r, 0, sizeof r);
    CHECK(mon_xmsg_receive(k, OTHER, 0u, op, &r) == MON_XM_ROU);
    CHECK(r.msg == msg && r.length == 4u && r.sender_magic == omagic);
    CHECK(mon_xmsg_read(k, OTHER, back, 8u, 0, &n) == 1 && n == 4u);
    CHECK(back[0] == 0u && back[1] == 7u && back[2] == 0u && back[3] == 0u);
    CHECK(mon_xmsg_release(k, OTHER) == 1);
    mon_xmsg_stop(k);
}

/* XFRCV while the task already has a current message, nd-lang probes MONYE and MONYF on lane 2
 * (docs/measurements/xmsg-receive-with-current-2026-12-06.md there): two messages AA and BB sent to
 * the own port; XFRCV 040015B takes AA, XFRCV 040015B again (AA still current) takes BB and makes it
 * current (MONYE J, K); AA is not queued again (MONYE O) and is still the task's: XFSCM to it is
 * taken and XFREA reads AA (MONYF K, L). The same with a message of the task's own XFGET current:
 * the received one becomes current (MONYE V, W). */
static void test_receive_with_current(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t sp = 0, msg = 0, own = 0;
    uint32_t smagic = 0, n = 0;
    uint8_t buf[8];
    MonXmsgReceived r1, r2, r3;
    CHECK(mon_xmsg_open(k, SERVER, &sp) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, sp, &smagic) == 1);
    CHECK(mon_xmsg_get(k, SERVER, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(k, SERVER, 0, (const uint8_t *)"AA", 2u, -1, &n) == 1);
    CHECK(mon_xmsg_send(k, SERVER, 0, smagic, sp) == 1);
    CHECK(mon_xmsg_get(k, SERVER, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(k, SERVER, 0, (const uint8_t *)"BB", 2u, -1, &n) == 1);
    CHECK(mon_xmsg_send(k, SERVER, 0, smagic, sp) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WAK, sp, &r1) == MON_XM_TNO);
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WAK, sp, &r2) == MON_XM_TNO);
    CHECK(r2.msg != r1.msg && r2.length == 2u);
    CHECK(mon_xmsg_read(k, SERVER, buf, 2u, 0, &n) == 1 && n == 2u && memcmp(buf, "BB", 2) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0, sp, &r3) == 0);   /* AA is not queued again */
    CHECK(mon_xmsg_set_current(k, SERVER, r1.msg, sp) == 1);
    CHECK(mon_xmsg_read(k, SERVER, buf, 2u, 0, &n) == 1 && n == 2u && memcmp(buf, "AA", 2) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);

    CHECK(mon_xmsg_get(k, SERVER, 8u, &msg) == 1);
    CHECK(mon_xmsg_write(k, SERVER, 0, (const uint8_t *)"AA", 2u, -1, &n) == 1);
    CHECK(mon_xmsg_send(k, SERVER, 0, smagic, sp) == 1);
    CHECK(mon_xmsg_get(k, SERVER, 8u, &own) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, MON_XF_OPT_WAK, sp, &r3) == MON_XM_TNO);
    CHECK(r3.msg != own);
    CHECK(mon_xmsg_read(k, SERVER, buf, 2u, 0, &n) == 1 && n == 2u && memcmp(buf, "AA", 2) == 0);
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    mon_xmsg_stop(k);
}

/* An RT program is an XMSG task of its own: "RT-programs that call XMSG operate as ... a user task"
 * (COSMOS Programmer Guide ND-60.164.3, chapter 1, task), and XFM2P names a local port's owner by
 * the RT-index of its RT program (same guide, XFM2P). A session that runs an RT program
 * (MonSession.rt_program) is set up on terminal 1 (mon_session_init), so it has terminal 1's
 * background program too; its task must still not be that background program's. On lane 2 the
 * chat server CHATSER, RT-started, went on sending on its own ports after CHAT-MON, a program on
 * the console, had ended (nd-lang docs/measurements/xmsg-chat-chain-lane2-2026-12-06.md, steps 4
 * and 5). */
static void test_rt_program_task(void)
{
    printf("== an RT program is a task of its own ==\n");
    mon_xmsg_system_set_number(100u);
    mon_xmsg_system_start();
    MonSession term;
    MonSession rt;
    mon_session_init(&term);
    mon_session_init(&rt);
    MonRtProgram prog;
    memset(&prog, 0, sizeof prog);
    prog.address = MON_RT_TABLE_BASE;
    rt.rt_program = &prog;
    const MonXmsgTask term_task = mon_xmsg_session_task(&term);
    const MonXmsgTask rt_task = mon_xmsg_session_task(&rt);
    CHECK(term_task != 0u);
    CHECK(rt_task != 0u);
    CHECK(rt_task != term_task);

    /* The console program ends: the RT program's port stays its own. */
    uint16_t port = 0;
    CHECK(mon_xmsg_open(mon_xmsg_system(), rt_task, &port) == 1);
    mon_xmsg_session_end(&term);
    CHECK(mon_xmsg_port_owner(mon_xmsg_system(), port) == rt_task);
    mon_xmsg_session_end(&rt);
    CHECK(mon_xmsg_port_owner(mon_xmsg_system(), port) == 0u);
    mon_xmsg_system_stop();
}

/* XFWRI after a read of the last byte sets the length to 0 first (the whole-message-read flag of the
 * Communication Guide ND-60.134.2 4.3.2.4): nd-lang probe MONZC on lane 2. A part read: a write of 2 at 0
 * left the length 12 (G); after a whole read the same write gave 2 (J), and a write of 2 at -1 gave 2
 * (M: at 0); a received 2-byte message read whole, then 13 bytes written at 0: 13 (R). */
static uint32_t current_length(MonXmsg *k, MonXmsgTask task)
{
    uint16_t msg = 0;
    uint32_t length = 0, magic = 0;
    int type = 0;
    CHECK(mon_xmsg_current(k, task, &msg) == 1);
    CHECK(mon_xmsg_status(k, task, msg, &length, &type, &magic) == 1);
    return length;
}

static void test_write_after_whole_read(void)
{
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t p1 = 0, msg = 0;
    uint32_t m1 = 0, n = 0;
    uint8_t buf[16];
    MonXmsgReceived r;
    const uint8_t text[14] = { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N' };
    CHECK(mon_xmsg_open(k, SERVER, &p1) == 1);
    CHECK(mon_xmsg_p2m(k, SERVER, p1, &m1) == 1);
    CHECK(mon_xmsg_get(k, SERVER, 16u, &msg) == 1);
    CHECK(mon_xmsg_user_write(k, SERVER, 0, text, 10u, 0, &n) == 1);
    CHECK(mon_xmsg_user_read(k, SERVER, buf, 4u, 0, &n) == 1 && n == 4u);
    CHECK(mon_xmsg_user_write(k, SERVER, 0, text, 2u, 0, &n) == 1);
    CHECK(current_length(k, SERVER) == 10u);                         /* MONZC G */
    CHECK(mon_xmsg_user_read(k, SERVER, buf, 16u, 0, &n) == 1 && n == 10u);
    CHECK(mon_xmsg_user_write(k, SERVER, 0, text, 2u, 0, &n) == 1);
    CHECK(current_length(k, SERVER) == 2u);                          /* MONZC J */
    CHECK(mon_xmsg_user_read(k, SERVER, buf, 16u, 0, &n) == 1 && n == 2u);
    CHECK(mon_xmsg_user_write(k, SERVER, 0, text, 2u, -1, &n) == 1);
    CHECK(current_length(k, SERVER) == 2u);                          /* MONZC M */
    CHECK(mon_xmsg_send(k, SERVER, 0, m1, p1) == 1);
    CHECK(mon_xmsg_receive(k, SERVER, 0, p1, &r) == MON_XM_TNO && r.length == 2u);
    CHECK(mon_xmsg_user_read(k, SERVER, buf, 16u, 0, &n) == 1 && n == 2u);
    CHECK(mon_xmsg_user_write(k, SERVER, 0, text, 13u, 0, &n) == 1 && n == 13u);
    CHECK(current_length(k, SERVER) == 13u);                         /* MONZC R */
    CHECK(mon_xmsg_release(k, SERVER) == 1);
    mon_xmsg_stop(k);
}

/* XSGSY (75, 113B) to the local XROUT, nd-lang probe MONZK on lane 2 (docs/measurements/
 * xmsg-xsgsy-lane2-2026-12-09.md, command file XSGY1): system 100, names LANEB 200, SINTRANX 900,
 * RETROIO 901 (XSDRN), the route LANEB via SINTRANX (XSDSY), no link. The walk "first system at or
 * above N": 0 and 100 the local row (type 4, extra 100), 150 and 200 the route (200, type 2, extra
 * 900), 201 and 900 the end (all four parameters 0): a system with only a name has no row. */
static void xsgsy_case(MonXmsg *k, uint16_t port, uint16_t asked, uint16_t sys, uint16_t type, uint16_t extra)
{
    const uint8_t gsy[8] = {0, 0113, 0, 4, 1, 2, (uint8_t)(asked >> 8), (uint8_t)asked};
    const uint8_t want[20] = {0, 0, 0, 020, 1, 2, (uint8_t)(sys >> 8), (uint8_t)sys, 2, 2, 0, (uint8_t)type,
                              3, 2, (uint8_t)(extra >> 8), (uint8_t)extra, 4, 2, 0, 0};
    uint16_t msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    uint32_t w = 0;
    /* A buffer of 2000B bytes as MONZK takes (XFGET 2000B): the answer is longer than the letter. */
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, gsy, 8u, 0, &w) == 1 && w == 8u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, port) == 1);
    const int st = mon_xrout_serve(k, &why);
    CHECK(st == 1);
    if (st != 1) {
        printf("  XSGSY %u: %s\n", (unsigned)asked, why ? why : "(none)");
        return;
    }
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, port, &r) == MON_XM_ROU && r.msg == msg && r.length == 20u);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 20u, 0, &n) == 1 && n == 20u && memcmp(back, want, 20u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
}

static void test_xrout_xsgsy(void)
{
    static const uint8_t ok[4] = {1, 0, 0, 0};
    static const uint8_t drn_laneb[16] = {1, 0111, 0, 014, 0377, 5, 'L', 'A', 'N', 'E', 'B', 0, 2, 2, 0, 0310};
    static const uint8_t drn_sintranx[16] = {1, 0111, 0, 014, 0377, 8, 'S', 'I', 'N', 'T', 'R', 'A', 'N', 'X', 2, 2};
    static const uint8_t drn_retroio[16] = {1, 0111, 0, 014, 0377, 7, 'R', 'E', 'T', 'R', 'O', 'I', 'O', 0, 2, 2};
    static const uint8_t dsy[12] = {1, 0112, 0, 010, 1, 2, 0, 0310, 2, 2, 3, 0204};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t cp = 0, msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_set_privileged(k, CLIENT, 1) == 1);   /* XMSG-COMMAND gives XFPRV first: XSDRN needs it */
    xsgsy_case(k, cp, 0u, 100u, 4u, 100u);     /* run A: no set-up */
    xsgsy_case(k, cp, 150u, 0u, 0u, 0u);

    /* XSDRN's letter is 4 + 12 bytes; SINTRANX and RETROIO carry the number in the 2 bytes after
     * the 16 here, so they are built whole below. */
    uint8_t l[20];
    const uint8_t *drn[3] = {drn_laneb, drn_sintranx, drn_retroio};
    for (int i = 0; i < 3; i++) {
        uint32_t len = 16u;
        memcpy(l, drn[i], 16u);
        if (i > 0) {
            l[3] = 016;
            l[16] = 3;
            l[17] = (i == 1) ? 0204 : 0205;   /* 900, 901 */
            len = 18u;
        }
        CHECK(letter(k, CLIENT, cp, l, len, MON_XF_OPT_SEC, &msg, &why) == 1);
        CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
        CHECK(mon_xmsg_read(k, CLIENT, back, len, 0, &n) == 1 && n == 4u && memcmp(back, ok, 4u) == 0);
        CHECK(mon_xmsg_release(k, CLIENT) == 1);
    }
    CHECK(letter(k, CLIENT, cp, dsy, 12u, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    CHECK(mon_xmsg_read(k, CLIENT, back, 12u, 0, &n) == 1 && n == 4u && memcmp(back, ok, 4u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);

    xsgsy_case(k, cp, 0u, 100u, 4u, 100u);     /* run B */
    xsgsy_case(k, cp, 100u, 100u, 4u, 100u);
    xsgsy_case(k, cp, 150u, 200u, 2u, 900u);
    xsgsy_case(k, cp, 200u, 200u, 2u, 900u);
    xsgsy_case(k, cp, 201u, 0u, 0u, 0u);
    xsgsy_case(k, cp, 900u, 0u, 0u, 0u);
    mon_xmsg_stop(k);
}

/* One letter to the local XROUT; its 4-byte answer must be want (byte 1 the status). */
static void xrout_answer(MonXmsg *k, uint16_t cp, const uint8_t *l, uint32_t len, const uint8_t *want)
{
    uint16_t msg = 0;
    uint32_t n = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(letter(k, CLIENT, cp, l, len, MON_XF_OPT_SEC, &msg, &why) == 1);
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, len, 0, &n) == 1 && n == 4u && memcmp(back, want, 4u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
}

/* XMSG-COMMAND's refusals and REMOVE-SYSTEM, on lane 2 (nd-lang
 * docs/measurements/xmsg-command-lane2-2026-12-09.md section 8), system 100:
 *  - DEFINE-REMOTE-NAME,,LANEB,300 with LANEB already 200: 01 03 00 00 (XRDDF);
 *  - the same DEFINE-SYSTEM-ROUTE twice: Ok both times;
 *  - REMOVE-SYSTEM,,LANEB: 01 4A 00 04 01 02 00 C8, Ok, and the route walk has no row for 200;
 *    again, and for SINTRANX (no route): 01 0B 00 00 (XRISY); the name LANEB stays. */
static void test_xrout_remove_route(void)
{
    static const uint8_t ok[4] = {1, 0, 0, 0};
    static const uint8_t ddf[4] = {1, 3, 0, 0};
    static const uint8_t isy[4] = {1, 013, 0, 0};
    static const uint8_t drn_laneb[16] = {1, 0111, 0, 014, 0377, 5, 'L', 'A', 'N', 'E', 'B', 0, 2, 2, 0, 0310};
    static const uint8_t drn_laneb300[16] = {1, 0111, 0, 014, 0377, 5, 'L', 'A', 'N', 'E', 'B', 0, 2, 2, 1, 054};
    static const uint8_t drn_sintranx[18] = {1, 0111, 0, 016, 0377, 8, 'S', 'I', 'N', 'T', 'R', 'A', 'N', 'X',
                                             2, 2, 3, 0204};
    static const uint8_t dsy[12] = {1, 0112, 0, 010, 1, 2, 0, 0310, 2, 2, 3, 0204};
    static const uint8_t rm_laneb[8] = {1, 0112, 0, 4, 1, 2, 0, 0310};
    static const uint8_t rm_sintranx[8] = {1, 0112, 0, 4, 1, 2, 3, 0204};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t cp = 0;
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_set_privileged(k, CLIENT, 1) == 1);   /* XMSG-COMMAND gives XFPRV first: XSDRN needs it */
    xrout_answer(k, cp, drn_laneb, 16u, ok);
    xrout_answer(k, cp, drn_sintranx, 18u, ok);
    xrout_answer(k, cp, drn_laneb300, 16u, ddf);
    xrout_answer(k, cp, dsy, 12u, ok);
    xrout_answer(k, cp, dsy, 12u, ok);
    xsgsy_case(k, cp, 150u, 200u, 2u, 900u);
    xrout_answer(k, cp, rm_laneb, 8u, ok);
    xsgsy_case(k, cp, 150u, 0u, 0u, 0u);
    xrout_answer(k, cp, rm_laneb, 8u, isy);
    xrout_answer(k, cp, rm_sintranx, 8u, isy);
    xrout_answer(k, cp, drn_laneb, 16u, ddf);
    mon_xmsg_stop(k);
}

/* A second name for a number (nd-lang docs/measurements/xmsg-command-lane2-2026-12-09.md section 9):
 * DEFINE-REMOTE-NAME,,LANEB,200 then ,,OTHER,200 were both answered Ok, and COS-CONN-TO-E02's XSGNI
 * walk from 200/2 got 00 00 00 0E 01 04 00 C8 00 02 FE 05 "OTHER" 00: the next port word. */
static void test_xrout_second_name(void)
{
    static const uint8_t ok[4] = {1, 0, 0, 0};
    static const uint8_t drn_laneb[16] = {1, 0111, 0, 014, 0377, 5, 'L', 'A', 'N', 'E', 'B', 0, 2, 2, 0, 0310};
    static const uint8_t drn_other[16] = {1, 0111, 0, 014, 0377, 5, 'O', 'T', 'H', 'E', 'R', 0, 2, 2, 0, 0310};
    static const uint8_t gni[10] = {0, 0105, 0, 6, 1, 4, 0, 0310, 0, 2};
    static const uint8_t want[18] = {0, 0, 0, 016, 1, 4, 0, 0310, 0, 2, 0376, 5, 'O', 'T', 'H', 'E', 'R', 0};
    MonXmsg *k = mon_xmsg_start(100u, test_atim2);
    uint16_t cp = 0, msg = 0;
    uint32_t n = 0, w = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_set_privileged(k, CLIENT, 1) == 1);   /* XMSG-COMMAND gives XFPRV first: XSDRN needs it */
    xrout_answer(k, cp, drn_laneb, 16u, ok);
    xrout_answer(k, cp, drn_other, 16u, ok);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, gni, 10u, 0, &w) == 1 && w == 10u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, cp) == 1);
    const int st = mon_xrout_serve(k, &why);
    CHECK(st == 1);
    if (st != 1) {
        printf("  XSGNI 200/2: %s\n", why ? why : "(none)");
        mon_xmsg_stop(k);
        return;
    }
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 18u, 0, &n) == 1 && n == 18u && memcmp(back, want, 18u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    mon_xmsg_stop(k);
}

/* XSGNI with no parameter (COS-CONN-TO-E02's 00 45 00 00) on a system whose number is ABOVE a remote
 * name's: nd-lang docs/measurements/xsgni-own-name-lane2-2026-12-12.md, lane 2 B = 200 LANEB with LANEA
 * 100 defined: XROUT answered 00 00 00 0E 01 04 00 C8 00 01 FE 05 "LANEB" 00, the local row, not the
 * lower 100/1 LANEA (sintranx BUGS S82: CONNECT-TO printed REMOTE AND LOCAL SYSTEMS ARE THE SAME). */
static void test_xrout_gni_no_parameter_own_name(void)
{
    static const uint8_t ok[4] = {1, 0, 0, 0};
    static const uint8_t drn_lanea[16] = {1, 0111, 0, 014, 0377, 5, 'L', 'A', 'N', 'E', 'A', 0, 2, 2, 0, 0144};
    static const uint8_t gni[4] = {0, 0105, 0, 0};
    static const uint8_t want[18] = {0, 0, 0, 016, 1, 4, 0, 0310, 0, 1, 0376, 5, 'L', 'A', 'N', 'E', 'B', 0};
    MonXmsg *k = mon_xmsg_start(200u, test_atim2);
    uint16_t cp = 0, msg = 0;
    uint32_t n = 0, w = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    mon_xmsg_set_name(k, "LANEB");
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_set_privileged(k, CLIENT, 1) == 1);   /* XMSG-COMMAND gives XFPRV first: XSDRN needs it */
    xrout_answer(k, cp, drn_lanea, 16u, ok);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, gni, 4u, 0, &w) == 1 && w == 4u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, cp) == 1);
    const int st = mon_xrout_serve(k, &why);
    CHECK(st == 1);
    if (st != 1) {
        printf("  XSGNI no parameter: %s\n", why ? why : "(none)");
        mon_xmsg_stop(k);
        return;
    }
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 18u, 0, &n) == 1 && n == 18u && memcmp(back, want, 18u) == 0);
    if (n >= 12u && memcmp(back, want, 18u) != 0)
        printf("  XSGNI no parameter gave %.*s\n", (int)back[11], (const char *)&back[12]);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    mon_xmsg_stop(k);
}

/* XROUT takes a function code 1-15 as code + 63 (077-S3XROU 002514B-002522B: AND 377, then
 * 0 < A < 16 gives A + 77B, before the 33-slot table at 002414B; NDInsight
 * SINTRAN/XMSG/DOC/xrout-functions/105B-XSGNI). Code 6 is XSGNI (69). */
static void test_xrout_low_code_is_code_plus_63(void)
{
    static const uint8_t gni[4] = {0, 6, 0, 0};
    static const uint8_t want[18] = {0, 0, 0, 016, 1, 4, 0, 0310, 0, 1, 0376, 5, 'L', 'A', 'N', 'E', 'B', 0};
    MonXmsg *k = mon_xmsg_start(200u, test_atim2);
    uint16_t cp = 0, msg = 0;
    uint32_t n = 0, w = 0;
    uint8_t back[32];
    const char *why = NULL;
    MonXmsgReceived r;
    mon_xmsg_set_name(k, "LANEB");
    CHECK(mon_xmsg_open(k, CLIENT, &cp) == 1);
    CHECK(mon_xmsg_get(k, CLIENT, 02000u, &msg) == 1);
    CHECK(mon_xmsg_write(k, CLIENT, 0u, gni, 4u, 0, &w) == 1 && w == 4u);
    CHECK(mon_xmsg_send_xrout(k, CLIENT, MON_XF_OPT_SEC, cp) == 1);
    const int st = mon_xrout_serve(k, &why);
    CHECK(st == 1);
    if (st != 1) {
        printf("  XROUT code 6: %s\n", why ? why : "(none)");
        mon_xmsg_stop(k);
        return;
    }
    CHECK(mon_xmsg_receive(k, CLIENT, 0u, cp, &r) == MON_XM_ROU);
    memset(back, 0, sizeof back);
    CHECK(mon_xmsg_read(k, CLIENT, back, 18u, 0, &n) == 1 && n == 18u && memcmp(back, want, 18u) == 0);
    CHECK(mon_xmsg_release(k, CLIENT) == 1);
    mon_xmsg_stop(k);
}

int main(void)
{
    test_xrout_low_code_is_code_plus_63();
    test_xrout_gni_no_parameter_own_name();
    test_write_after_whole_read();
    test_rt_program_task();
    test_receive_with_current();
    test_xrout_xsnsp_not_service();
    test_xrout_remote_system();
    test_xrout_remote_system_secure();
    test_xrout_xsnsp();
    test_xrout_xscrs();
    test_xrout_idb_xref_length();
    test_xrout_names();
    test_xrout_xsgin();
    test_two_kernels_own_names();
    test_xrout_program_end();
    test_hashed_magic();
    test_wait();
    test_xrout_letter();
    test_port_order();
    test_random();
    test_magic();
    test_exchange();
    test_queue_order_and_errors();
    test_xrout_xsgsy();
    test_xrout_remove_route();
    test_xrout_second_name();
    printf("xmsg: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
