/*
 * mon_xmsg.c - the XMSG kernel core of one emulated SINTRAN III (mon_xmsg.h, docs/plan-xmsg.md).
 *
 * Only the central SINTRAN thread calls this; it holds no locks and never waits. mon_xmsg_wait is
 * the one function run on a program's thread, and it reads only the event counter and a stop flag.
 */
#include "mon_wait.h"
#include "mon_xmsg.h"
#include "mon_session.h"
#include "mon_rt.h"   /* MonRtProgram.address: an RT program's task */
#include "mon_clock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libxmsg/kernel/xmsg_tables.h"   /* SINTRAN's XMSG tables (libxmsg, the kernel folder) */

#define NO_INDEX 0xFFFFu

/* XMSG L03 on SINTRAN III L, lane 2 (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md): the
 * basefield address XFSIN gives, the table addresses and sizes in it. */
#define TB_BASE    0120200u   /* XINIT; XFSIN's A (nd-lang probe MONZY) */
#define TB_XSHEA   0120522u   /* XSHEA: the 16 hash heads */
#define TB_X8PRT   0160023u   /* X8PRT */
#define TB_X8TSK   0152563u   /* X8TSK */
#define TB_X8SIR   0011670u   /* X8SIR, in bank XBTBK */
#define TB_XBTBK   7u         /* XBTBK */
#define TB_PORTS   0176u      /* X7PRT, XPLIM: 126 */
#define TB_TASKS   0120u      /* X7TSK, XTLIM: 80 */
#define TB_SYSTEMS 01000u     /* X7SIR: 512 */

/* A message: a buffer of XMSG's space, owned by one task or queued on one port. */
typedef struct XmsgMessage {
    int      in_use;
    MonXmsgTask owner;      /* 0 while queued on a port */
    uint16_t next;          /* the next message in a port queue, NO_INDEX at the end */
    int      type;          /* MON_XM_* once sent */
    uint32_t sender_magic;
    uint16_t from_index;    /* the port index it was sent from (a letter to XROUT goes back there) */
    int      secure;        /* a letter sent with XFSEC: returned to the sender if not delivered */
    int      from_remote;   /* a letter for XROUT that came from another system (mon_xmsg_net_letter) */
    uint16_t routed_to;     /* the port index XROUT delivered it to by name, NO_INDEX otherwise */
    int      return_status; /* an XMTRE message: the XE error XFRCV gives in X (MONYA R: XEIMA) */
    MonXmsgTask allocated_to; /* XFALM: the task it is allocated to, 0 for a normal message */
    int      in_aaml;       /* on that task's Available Allocated Message List: in_use, no owner */
    uint32_t aaml_order;    /* when it was put there: XFGET takes the last one put first */
    uint32_t size;          /* the size asked for at XFGET */
    uint32_t length;
    uint32_t disp;          /* current displacement */
    int      whole_read;    /* a program's XFREA read the last byte: its next XFWRI sets the length to 0 */
    uint8_t  data[MON_XMSG_MAX_MSG];
} XmsgMessage;

/* A port. The real kernel's port block is 7 words (ZCRMG divides by 7); this keeps what the
 * functions built so far need. */
typedef struct XmsgPort {
    int      open;
    MonXmsgTask owner;
    uint16_t random;        /* RNMAG, 1..126 */
    uint16_t head, tail;    /* message queue */
    uint16_t current;       /* the port's current message index (XFSCM with a port), NO_INDEX when none;
                             * nothing reads it yet (XMSG kernel L03 YSCMS 131174B keeps it) */
    int      wake;          /* the 'wake up' bit, set by XFRCV, XFRRH or XFPST with XFWAK on an empty port */
    uint8_t  wake_by;       /* the function (decimal, 13 XFRCV, 32 XFRRH, 14 XFPST) that set it */
    uint32_t opened_order;  /* to find the task's default port (the last opened) */
    uint8_t  opened_nd500;  /* opened by an ND-500 program (XFOPN through the ND-500 door); XFM2P's X */
} XmsgPort;

/* A task: what XMSG keeps per user. */
typedef struct XmsgTask {
    MonXmsgTask id;
    uint16_t current;       /* current message index, NO_INDEX when none */
    uint32_t alloc_size;    /* XFALM: the size of its allocated messages, 0 when none */
    uint8_t  privileged;    /* XFPRV with A not 0: XFM2P of its ports answers T 2 (mon_xmsg_set_privileged) */
    /* XFDMM's A, the bytes the task may own as message space (mon_xmsg_set_max_memory), when
     * has_max_memory; XFGET keeps to it (mon_xmsg_get). The limit before any XFDMM is not known. */
    uint16_t max_memory;
    uint8_t  has_max_memory;
} XmsgTask;

struct MonXmsg {
    uint16_t system;        /* XSYID */
    char name[16];          /* the local system name (mon_xmsg_set_name), "" none; one per kernel */
    /* The background programs' restart flags this kernel sets (MonSystem.background_restart for the
     * system's kernel, own_restart for a kernel made on its own: two kernels in one process). */
    uint8_t *restart;
    uint8_t own_restart[MON_BACKGROUND_MAX];
    uint16_t seed;          /* ZRAND's seed, 0 until first used */
    MonXmsgAtim2 atim2;     /* reads SINTRAN cell 004137B, ATIM2 (BUGS.md M58) */
    uint32_t open_count;
    /* The free ports, a stack: XFOPN takes the top, XFCLS puts the port back on top. Lane 2 gave
     * 7, 10B, 11B on a fresh boot, then after closing 10B it gave 10B again, and after closing 7
     * and then 10B it gave 10B (the last closed, not the lowest; nd-lang probe MONXC). */
    uint16_t free_ports[MON_XMSG_PORTS];
    uint16_t free_count;
    XmsgPort ports[MON_XMSG_PORTS];
    XmsgMessage messages[MON_XMSG_MESSAGES];
    XmsgTask tasks[MON_XMSG_PORTS];   /* at most one task per port opened, plus buffers only */
    uint16_t route_head, route_tail;  /* letters queued for XROUT (its routing port, XRPRT) */
    MonXroutName names[MON_XROUT_NAMES];   /* XROUT's (mon_xrout.c); kept here for room only */
    int      route_out_of_order;          /* mon_xmsg_route_out_of_order */
    uint64_t *events;       /* the host's event counter (mon_xmsg_set_events), or NULL */
    uint32_t aaml_clock;    /* the order messages are put on an AAML */
    MonXmsgNetOps net;      /* the network table (mon_xmsg_set_net); net.send NULL: none */
    MonXroutNet xrout_net;  /* XROUT's remote systems and links (mon_xrout.c) */
    char why[256];          /* mon_xmsg_why; holds any text[] that not_built is given (the longest is 240) */
    /* SINTRAN III's own XMSG tables (libxmsg src/libxmsg/kernel/xmsg_tables.h), in XMSG L03's
     * layout as lane 2 has it: what a privileged program reads with XFSIN and XFABR (BUGS.md M131).
     * THE STEP BEFORE THE MERGE (BUGS.md M132): these structs are kept alongside XmsgPort and
     * XmsgTask above and changed at the same points (tb_* below), not built for a read; whether
     * they replace XmsgPort and XmsgTask is the owner's decision. */
    XmsgBasefield tb_base;
    uint16_t tb_heads[XMSG_XSHEA_HEADS];
    XmsgSystemElement tb_systems[TB_SYSTEMS];
    XmsgPortElement tb_ports[TB_PORTS];
    XmsgTaskBlock tb_tasks[TB_TASKS];
};

/* A message was queued on a port: the counter a waiting XFRCV with XFWTF looks at moves. */
static void tb_ports_all(MonXmsg *k);
static void queued(MonXmsg *k)
{
    if (k->events) (void)__atomic_add_fetch(k->events, 1u, __ATOMIC_RELEASE);
    tb_ports_all(k);   /* a port's queue words changed */
}

/* ---- SINTRAN's tables (BUGS.md M131, M132) ------------------------------------------------------
 * Addresses and sizes are XMSG L03's as SINTRAN III L sets them up, the same on every boot (nd-lang
 * docs/measurements/xfabr-lane2-2026-12-13.md, the basefield and "A second run"). A port element is
 * a port of this kernel (index i: element i), a task block a task record (slot j: block j), the
 * system table holds the local system only (the remote systems' elements: tb_check_remote). */
#define TB_ELEM_PORT(i) ((uint16_t)(TB_X8PRT + XMSG_PORT_ELEMENT_WORDS * (uint32_t)(i)))
#define TB_ELEM_TASK(j) ((uint16_t)(TB_X8TSK + XMSG_TASK_BLOCK_WORDS * (uint32_t)(j)))
#define TB_ELEM_SYS(n)  ((uint16_t)(TB_X8SIR + XMSG_SYSTEM_ELEMENT_WORDS * (uint32_t)(n)))
/* The message id (MESAD) of message index m, as the 200B door gives it (XMSG_LANE2_FIRST_MESAD,
 * XMSG_MESAD_STEP there: nd-lang probes MONXB A, MONXA I). */
#define TB_MESAD(m) ((uint16_t)(0161610u + 3u * (uint32_t)(m)))

static void tb_basefield_init(MonXmsg *k)
{
    XmsgBasefield *b = &k->tb_base;
    memset(b, 0, sizeof *b);
    /* The words SINTRAN III L has at load time and XROUT's initialisation (lane 2, both runs the
     * same): the layout these tables are given out in. */
    b->xinit = 010214u;
    b->x8end = 0165510u;
    b->x7mmx = 04704u;   /* MON_XMSG_MAX_MSG, 2500 */
    b->x7fsz = 01160u;
    b->x7to1 = 0226u;
    b->x7to2 = 0310u;
    b->x7tra = 2u;
    b->x7mts = 030324u;
    b->x7rtv = 0534u;
    b->x7sir = TB_SYSTEMS;
    b->x7lnk = 4u;
    b->x7tsk = TB_TASKS;
    b->x7prt = TB_PORTS;
    b->x7mes = 0400u;    /* MON_XMSG_MESSAGES */
    b->x7com = 031u;
    b->x7frm = 024u;
    b->xqstr = 0120377u;
    b->xqend = 0120440u;
    b->x8fch = 0133426u;
    b->xbpbk = 6u;
    b->xbtbk = TB_XBTBK;
    b->xbbnk = 7u;
    b->xbstr = 052000u;
    b->xbebk = 7u;
    b->xbend = 0133760u;
    b->xbdes = 0120233u;
    b->x8lnk = 0152173u;
    b->x8tsk = TB_X8TSK;
    b->x8prt = TB_X8PRT;
    b->x8mes = 0161605u;
    b->x8com = 0163205u;
    b->x8frm = 0164450u;
    b->x8tra = 0165504u;
    b->x8fun = 0152113u;
    b->x8rtv = 010400u;
    b->x8sir = TB_X8SIR;
    b->x8mcb = 022670u;
    b->x8trb = 030010u;
    b->x8fbf = 034000u;
    b->x8lbf = 051777u;
    b->xshea = TB_XSHEA;
    b->xllim = 4u;
    b->xtlim = TB_TASKS;
    b->xplim = TB_PORTS;
    b->xmlim = 0400u;
    b->xdlim = 031u;
    b->xflim = 024u;
    /* owner decision 2026-12-13: 0, never read by XMSG-COMMAND - the crash words XCRAR XCRAP, the
     * level 14 words PSTAT S14BR XPVL XINDX, XBSAV XBBSC, XRFNA XRPRT XCPRN XRSYS, the kernel work
     * area XCTPT XSTAT XFUNC XPCLN XPDSP, the network layer XNCNA..XNXQH, the link counts XLFRE
     * XLUSE XLMAX XLCXL, XTFRE, XPLOC XPREM, the message counts and the swapped-in message header
     * XMFRE..XMPRT, XDFRE..XDTRN, XFFRE XFUSE XFMAX, the trace words XZRTA..XZTIC. */
}

/* The free port chain (XPFRE, then XPCHN of each free element): the free stack from the top, the
 * order XFOPN takes them (MONXC). Lane 2 at boot: 160122B, 160131B, ... each to the next, the last 0. */
static void tb_free_ports(MonXmsg *k)
{
    uint16_t prev = 0u;   /* 0: the head XPFRE not yet set */
    k->tb_base.xpfre = 0u;
    for (int32_t s = (int32_t)k->free_count - 1; s >= 0; s--) {
        const uint16_t i = k->free_ports[s];
        if (i >= TB_PORTS) continue;   /* no element: ports past X7PRT (tb_read stops) */
        memset(&k->tb_ports[i], 0, sizeof k->tb_ports[i]);
        if (prev == 0u) k->tb_base.xpfre = TB_ELEM_PORT(i);
        else k->tb_ports[prev - 1u].xpchn = TB_ELEM_PORT(i);
        prev = (uint16_t)(i + 1u);
    }
}

/* The queue words and the status of open port i, from the port record: after every change of its
 * queue, its current message or its wake-up bit. */
static void tb_port(MonXmsg *k, uint16_t i)
{
    if (i >= TB_PORTS || !k->ports[i].open) return;
    const XmsgPort *p = &k->ports[i];
    XmsgPortElement *e = &k->tb_ports[i];
    uint16_t n = 0u;
    for (uint16_t m = p->head; m != NO_INDEX && n < MON_XMSG_MESSAGES; m = k->messages[m].next) n++;
    /* XPSTA: 5PACT (bit 15) and 5PWAK (bit 4). 5PWAI (bit 2, a receive with wait done on this
     * port) is not kept yet (BUGS.md M132); 5PKOC (bit 0) and 5PROU (bit 3): owner decision
     * 2026-12-13: 0, never read by XMSG-COMMAND. */
    e->xpsta = (uint16_t)((1u << XMSG_5PACT) | (p->wake ? 1u << XMSG_5PWAK : 0u));
    e->xpchk = p->random;   /* the random part of the magic number (ZCRMG) */
    e->xpqhd = p->head != NO_INDEX ? TB_MESAD(p->head) : 0u;
    e->xplen = n;
    e->xpcms = p->current != NO_INDEX ? TB_MESAD(p->current) : 0u;
}

/* Every open port's queue words and status (tb_port): after a queue, a wake-up bit or a current
 * message changed. */
static void tb_ports_all(MonXmsg *k)
{
    for (uint16_t i = 0; i < TB_PORTS; i++) tb_port(k, i);
}

static uint16_t tb_count_open(const MonXmsg *k)
{
    uint16_t n = 0u;
    for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) n = (uint16_t)(n + (k->ports[i].open ? 1u : 0u));
    return n;
}

/* The task's slot (its index in tasks[]), or NO_INDEX. */
static uint16_t tb_task_slot(const MonXmsg *k, MonXmsgTask id)
{
    for (uint16_t j = 0; j < MON_XMSG_PORTS; j++)
        if (k->tasks[j].id == id && id != 0u) return j;
    return NO_INDEX;
}

/* XTRTA, the task's RT description address: an RT program's own (its task is that address,
 * mon_xmsg_session_task), a background program's from MonSystem.background_rt, else 0 (XROUT's
 * own task here, or a background program whose RT description address is not known). */
static uint16_t tb_rt_address(MonXmsgTask id)
{
    if (id >= MON_RT_TABLE_BASE && id <= 0xFFFFu) return (uint16_t)id;
    if (id >= 1u && id <= MON_BACKGROUND_MAX) {
        const MonSystem *sys = mon_system();
        for (size_t i = 0; i < sys->background_rt_count; i++)
            if (sys->background_rt[i].background_no == id) return sys->background_rt[i].address;
    }
    return 0u;
}

static void tb_task_counts(MonXmsg *k)
{
    uint16_t n = 0u;
    for (uint16_t j = 0; j < MON_XMSG_PORTS; j++) n = (uint16_t)(n + (k->tasks[j].id != 0u ? 1u : 0u));
    k->tb_base.xtuse = n;
    if (n > k->tb_base.xtmax) k->tb_base.xtmax = n;
}

/* A port was opened (index i) by task: its element, the task's port chain (XTPRT the newest, each
 * XPCHN the one opened before: lane 2 ports 3 -> 2 of XMFIDO, 8 -> 7 -> 4 of ERS3WD), the counts. */
static void tb_port_opened(MonXmsg *k, uint16_t i, MonXmsgTask task)
{
    tb_free_ports(k);
    const uint16_t j = tb_task_slot(k, task);
    if (j != NO_INDEX && j < TB_TASKS && k->tb_tasks[j].xtrta == 0u && k->tb_tasks[j].xtprt == 0u)
        k->tb_tasks[j].xtrta = tb_rt_address(task);   /* a block made now (tb_task_made) */
    if (i < TB_PORTS) {
        XmsgPortElement *e = &k->tb_ports[i];
        memset(e, 0, sizeof *e);
        e->xptpt = (j != NO_INDEX && j < TB_TASKS) ? TB_ELEM_TASK(j) : 0u;
        if (j != NO_INDEX && j < TB_TASKS) {
            e->xpchn = k->tb_tasks[j].xtprt;
            k->tb_tasks[j].xtprt = TB_ELEM_PORT(i);
        }
        tb_port(k, i);
    }
    k->tb_base.xpuse = tb_count_open(k);
    if (k->tb_base.xpuse > k->tb_base.xpmax) k->tb_base.xpmax = k->tb_base.xpuse;
    tb_task_counts(k);
}

/* Port index i was closed (its record is already cleared): out of its task's chain, on the free
 * chain. owner is the task it belonged to. */
static void tb_port_closed(MonXmsg *k, uint16_t i, MonXmsgTask owner)
{
    if (i < TB_PORTS) {
        const uint16_t addr = TB_ELEM_PORT(i);
        const uint16_t next = k->tb_ports[i].xpchn;
        const uint16_t j = tb_task_slot(k, owner);
        if (j != NO_INDEX && j < TB_TASKS) {
            if (k->tb_tasks[j].xtprt == addr) {
                k->tb_tasks[j].xtprt = next;
            } else {
                for (uint16_t q = 0; q < TB_PORTS; q++)
                    if (k->ports[q].open && k->tb_ports[q].xpchn == addr) k->tb_ports[q].xpchn = next;
            }
        }
    }
    tb_free_ports(k);
    k->tb_base.xpuse = tb_count_open(k);
}

/* A task record was made in slot j, or freed. */
static void tb_task_made(MonXmsg *k, uint16_t j, MonXmsgTask id)
{
    if (j >= TB_TASKS) return;
    XmsgTaskBlock *b = &k->tb_tasks[j];
    memset(b, 0, sizeof *b);
    /* owner decision 2026-12-13: 0, never read by XMSG-COMMAND - every word of a task block but
     * XTRTA and XTPRT (XTCHN XTSTA XTMEM XTCMS XTSTS, the save area, XTAPR..XTCON). */
    if (id != 0u) b->xtrta = tb_rt_address(id);
    tb_task_counts(k);
}

/* The local system's element, from XSYID: element 0 of the system table on hash head XSYID % 16
 * (XMSG-COMMAND M's own lookup FXSS1, `T2%16+XSHEA.`; lane 2: system 100 on head 4), the other
 * elements on the free chain XSFRE in order (lane 2: 011701B, 011712B, ...). */
static void tb_systems(MonXmsg *k)
{
    XmsgBasefield *b = &k->tb_base;
    memset(k->tb_systems, 0, sizeof k->tb_systems);
    memset(k->tb_heads, 0, sizeof k->tb_heads);
    b->xsyid = k->system;
    uint16_t first_free = 0u;
    if (k->system != 0u) {
        k->tb_systems[0].xssid = k->system;
        k->tb_heads[k->system % XMSG_XSHEA_HEADS] = TB_ELEM_SYS(0);
        first_free = 1u;
        b->xsuse = 1u;
        if (b->xsmus < 1u) b->xsmus = 1u;
    } else {
        b->xsuse = 0u;
    }
    b->xsfre = TB_ELEM_SYS(first_free);
    for (uint16_t n = first_free; n < TB_SYSTEMS; n++)
        k->tb_systems[n].xschn = n + 1u < TB_SYSTEMS ? TB_ELEM_SYS(n + 1u) : 0u;
}

static void tb_init(MonXmsg *k)
{
    tb_basefield_init(k);
    memset(k->tb_ports, 0, sizeof k->tb_ports);
    memset(k->tb_tasks, 0, sizeof k->tb_tasks);
    tb_free_ports(k);
    tb_systems(k);
}

uint16_t mon_xmsg_tables_base(void)
{
    return TB_BASE;
}

int mon_xmsg_tables_read(MonXmsg *k, uint16_t bank, uint16_t addr, uint16_t n, uint16_t *out,
                         const char **why)
{
    if (!k) {
        *why = "XFABR with XMSG not running: not measured";
        return 0;
    }
    /* A port or a task this kernel has but SINTRAN's tables have no element for */
    for (uint16_t i = TB_PORTS; i < MON_XMSG_PORTS; i++)
        if (k->ports[i].open) {
            *why = "XFABR: a port past X7PRT (126) is open; XMSG L03 has no element for it";
            return 0;
        }
    for (uint16_t j = TB_TASKS; j < MON_XMSG_PORTS; j++)
        if (k->tasks[j].id != 0u) {
            *why = "XFABR: a task past X7TSK (80) is kept; XMSG L03 has no block for it";
            return 0;
        }
    /* A remote system's element (link, sequence numbers, state, access bits, hops): not seen on
     * lane 2 - a DEF-REMOTE and DEFINE-FRIEND-SYSTEM with no link gave no element (nd-lang
     * xfabr-lane2-2026-12-13.md, run XFS2); one with a link was not measured (BUGS.md M131). */
    if (bank == TB_XBTBK && k->xrout_net.links != 0u) {
        *why = "XFABR of the system table with a link started: a remote system's element is not measured";
        return 0;
    }
    XmsgTables t;
    t.base = TB_BASE;
    t.basefield = k->tb_base;
    memcpy(t.heads, k->tb_heads, sizeof t.heads);
    t.systems = k->tb_systems;
    t.ports = k->tb_ports;
    t.tasks = k->tb_tasks;
    return xmsg_tables_read(&t, bank, addr, n, out, why);
}

/* ZRAND (kernel L03 131152B, carved): a zero seed is first loaded from SINTRAN's ATIM2; then
 * seed := seed * 012465B + 033031B (16 bits) and the low 7 bits are taken; 0 and 127 are drawn
 * again. */
uint16_t mon_xmsg_next_random(uint16_t *seed, MonXmsgAtim2 atim2)
{
    for (;;) {
        /* 131152B LDA seed; JAF: only a zero seed is loaded, LDA I *13 = mem[004137B] (ATIM2),
         * read at this moment. A seed that steps to 0 gives the random part 0, which is drawn
         * again, so the clock is read again then too. */
        if (*seed == 0u) *seed = atim2();
        *seed = (uint16_t)((uint32_t)*seed * 012465u + 033031u);
        const uint16_t r = (uint16_t)(*seed & 0x7Fu);
        if (r != 0u && r != 0x7Fu) return r;
    }
}

void mon_xmsg_system_start(void)
{
    MonSystem *sys = mon_system();
    mon_xmsg_stop(sys->xmsg);   /* a START-XMSG makes the tables again */
    sys->xmsg = mon_xmsg_start(sys->xmsg_system_number, mon_xmsg_system_atim2);
    if (sys->xmsg) {
        mon_xmsg_set_name(sys->xmsg, sys->xmsg_system_name);
        sys->xmsg->restart = sys->background_restart;
    }
    mon_xmsg_set_events(sys->xmsg, &sys->xmsg_events);
    if (sys->xmsg) sys->xmsg_starts = (uint16_t)(sys->xmsg_starts + 1u);
}

void mon_xmsg_system_set_number(uint16_t system_number)
{
    MonSystem *sys = mon_system();
    sys->xmsg_system_number = system_number;
    if (sys->xmsg) {
        sys->xmsg->system = system_number;
        tb_systems(sys->xmsg);   /* XSYID and the local system's element */
    }
}

void mon_xmsg_system_set_name(const char *name)
{
    MonSystem *sys = mon_system();
    (void)snprintf(sys->xmsg_system_name, sizeof sys->xmsg_system_name, "%s", name ? name : "");
    if (sys->xmsg) mon_xmsg_set_name(sys->xmsg, sys->xmsg_system_name);
}

void mon_xmsg_set_name(MonXmsg *k, const char *name)
{
    if (k) (void)snprintf(k->name, sizeof k->name, "%s", name ? name : "");
}

uint8_t mon_xmsg_restart_flag(const MonXmsg *k, uint16_t background_no)
{
    if (!k || background_no < 1u || background_no > MON_BACKGROUND_MAX) return 0u;
    return k->restart[background_no - 1u];
}

const char *mon_xmsg_name_of(const MonXmsg *k)
{
    return k ? k->name : "";
}

uint16_t mon_xmsg_hashed_magic(uint32_t magic)
{
    /* MFRCV 126217B LDD 140,B: A the system (high word), D the low word; 126220B SHA ZIN 13:
     * A := A << 11; 126221B REXO SD DA: A := A XOR D. */
    const uint16_t system = (uint16_t)(magic >> 16);
    return (uint16_t)(((uint32_t)system << 11) ^ (magic & 0xFFFFu));
}

void mon_xmsg_system_stop(void)
{
    MonSystem *sys = mon_system();
    mon_xmsg_stop(sys->xmsg);
    sys->xmsg = NULL;
    sys->xmsg_starts = 0u;
}

MonXmsg *mon_xmsg_system(void)
{
    return mon_system()->xmsg;
}

MonXmsgTask mon_xmsg_session_task(const MonSession *s)
{
    if (!s) return 0u;
    /* An RT program is a task of its own (COSMOS Programmer Guide ND-60.164.3 chapter 1, task: "RT-
     * programs that call XMSG operate as ... a user task"; XFM2P names a port's owner by its RT
     * program's RT-index). Its session is set up on terminal 1 (mon_session_init), so background_no
     * is terminal 1's and cannot tell it from the console's program: the RT description address
     * (MON_RT_TABLE_BASE and up, never a background number 1..MON_BACKGROUND_MAX) does. Lane 2: the
     * RT-started CHATSER kept its ports after CHAT-MON on the console ended (nd-lang
     * docs/measurements/xmsg-chat-chain-lane2-2026-12-06.md). */
    if (s->rt_program) return (MonXmsgTask)s->rt_program->address;
    return (MonXmsgTask)s->background_no;
}

void mon_xmsg_session_end(MonSession *s)
{
    const MonXmsgTask t = mon_xmsg_session_task(s);
    if (t != 0u) mon_xmsg_task_end(mon_system()->xmsg, t);
    /* A background program's restart flag still set at its end (nd-lang probe MONYO on lane 2: the
     * program was not started again): marked, so a later program's 104B stops by name. */
    if (s && !s->rt_program && t >= 1u && t <= MON_BACKGROUND_MAX
        && mon_system()->background_restart[t - 1u] == 1u)
        mon_system()->background_restart[t - 1u] = 2u;
}

uint16_t mon_xmsg_system_starts(void)
{
    return mon_system()->xmsg_starts;
}

uint16_t mon_xmsg_system_atim2(void)
{
    return (uint16_t)(mon_clock_system_basic_units() & 0xFFFFu);
}

MonXmsg *mon_xmsg_start(uint16_t system_number, MonXmsgAtim2 atim2)
{
    if (!atim2) return NULL;
    MonXmsg *k = calloc(1u, sizeof *k);
    if (!k) return NULL;
    k->system = system_number;
    k->atim2 = atim2;
    k->restart = k->own_restart;
    for (uint32_t i = 0; i < MON_XMSG_PORTS; i++) k->ports[i].head = k->ports[i].tail = NO_INDEX;
    /* The lowest port on top at the start (MONXC: 7, 10B, 11B in turn, the ports below 7 held by
     * lane 2's own XMSG programs). */
    for (uint32_t i = 0; i < MON_XMSG_PORTS; i++) k->free_ports[i] = (uint16_t)(MON_XMSG_PORTS - 1u - i);
    k->free_count = MON_XMSG_PORTS;
    for (uint32_t i = 0; i < MON_XMSG_PORTS; i++) k->tasks[i].current = NO_INDEX;
    k->route_head = k->route_tail = NO_INDEX;
    tb_init(k);
    return k;
}

void mon_xmsg_stop(MonXmsg *k)
{
    free(k);
}

/* The task record of id; made when make is set. NULL when there is none (or no room). */
static XmsgTask *task_of(MonXmsg *k, MonXmsgTask id, int make)
{
    XmsgTask *free_slot = NULL;
    for (uint32_t i = 0; i < MON_XMSG_PORTS; i++) {
        if (k->tasks[i].id == id) return &k->tasks[i];
        if (!free_slot && k->tasks[i].id == 0u) free_slot = &k->tasks[i];
    }
    if (!make || !free_slot || id == 0u) return NULL;
    memset(free_slot, 0, sizeof *free_slot);
    free_slot->id = id;
    free_slot->current = NO_INDEX;
    tb_task_made(k, (uint16_t)(free_slot - k->tasks), id);
    return free_slot;
}

/* The index of the task's port number (0 = its default port), or NO_INDEX. */
static uint16_t port_of(const MonXmsg *k, MonXmsgTask task, uint32_t port)
{
    if (port == 0u) {
        uint16_t best = NO_INDEX;
        for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
            const XmsgPort *p = &k->ports[i];
            if (p->open && p->owner == task &&
                (best == NO_INDEX || p->opened_order > k->ports[best].opened_order)) best = i;
        }
        return best;
    }
    if (port > MON_XMSG_PORTS) return NO_INDEX;
    const XmsgPort *p = &k->ports[port - 1u];
    return (p->open && p->owner == task) ? (uint16_t)(port - 1u) : NO_INDEX;
}

/* ZCRMG (kernel L03 131055B, carved): A = system, D = (port << 7) | random. */
static uint32_t magic_of(const MonXmsg *k, uint16_t index)
{
    const uint32_t low = ((uint32_t)(index + 1u) << 7) | k->ports[index].random;
    return ((uint32_t)k->system << 16) | (low & 0xFFFFu);
}

static void free_message(MonXmsg *k, uint16_t m)
{
    XmsgMessage *x = &k->messages[m];
    x->owner = 0u;
    if (x->allocated_to != 0u) {
        /* An allocated message released goes back on its task's AAML (COSMOS Programmer Guide
         * ND-60.164.3 3.2.4, XFALM; and XFREL: "put back on the original task's AAML"). */
        x->in_aaml = 1;
        x->next = NO_INDEX;
        x->aaml_order = ++k->aaml_clock;
        return;
    }
    x->in_use = 0;
}

int mon_xmsg_open(MonXmsg *k, MonXmsgTask task, uint16_t *port)
{
    if (!k) return MON_XE_NRU;
    if (k->free_count == 0u) return MON_XE_NOP;
    if (!task_of(k, task, 1)) return MON_XE_NOP;
    const uint16_t i = k->free_ports[--k->free_count];
    XmsgPort *p = &k->ports[i];
    p->open = 1;
    p->owner = task;
    p->random = mon_xmsg_next_random(&k->seed, k->atim2);
    p->wake = 0;
    p->head = p->tail = NO_INDEX;
    p->current = NO_INDEX;
    p->opened_order = ++k->open_count;
    p->opened_nd500 = 0u;
    tb_port_opened(k, i, task);
    *port = (uint16_t)(i + 1u);
    return 1;
}

void mon_xmsg_port_set_nd500(MonXmsg *k, uint16_t port)
{
    if (!k || port == 0u || port > MON_XMSG_PORTS) return;
    XmsgPort *p = &k->ports[port - 1u];
    if (p->open) p->opened_nd500 = 1u;
}

int mon_xmsg_port_nd500(const MonXmsg *k, uint16_t port)
{
    if (!k || port == 0u || port > MON_XMSG_PORTS) return 0;
    const XmsgPort *p = &k->ports[port - 1u];
    return p->open && p->opened_nd500 != 0u;
}

static void close_index(MonXmsg *k, uint16_t i)
{
    XmsgPort *p = &k->ports[i];
    const MonXmsgTask owner = p->owner;
    /* A letter delivered by name to this port and still held by a program (MONXT T, X). */
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++)
        if (k->messages[m].in_use && k->messages[m].owner != 0u && k->messages[m].routed_to == i)
            k->route_out_of_order = 1;
    mon_xrout_port_closed(k, i);   /* the port close kicks XROUT (5PKOC) */
    for (uint16_t m = p->head; m != NO_INDEX;) {
        const uint16_t next = k->messages[m].next;
        free_message(k, m);
        m = next;
    }
    memset(p, 0, sizeof *p);
    p->head = p->tail = NO_INDEX;
    p->current = NO_INDEX;
    k->free_ports[k->free_count++] = i;   /* back on top of the free stack (MONXC) */
    tb_port_closed(k, i, owner);
}

/* Every message queued on the port is freed. nd-lang probe MONXJ on lane 2 (case M, then P):
 * XROUT's answer queued on a port that was closed was gone when the port was opened again, and
 * its element was the first free one at the next XFGET. A message the task has received stays
 * its current message after the close (MONXJ U). */
int mon_xmsg_close(MonXmsg *k, MonXmsgTask task, int32_t port)
{
    if (!k) return MON_XE_NRU;
    if (port < 0) {
        for (uint16_t i = 0; i < MON_XMSG_PORTS; i++)
            if (k->ports[i].open && k->ports[i].owner == task) close_index(k, i);
        return 1;
    }
    const uint16_t i = port_of(k, task, (uint32_t)port);
    /* Port 0 with no port open: XENDP (-29), nd-lang probes MXRB A, H and MXRE H, N on lane 2. */
    if (i == NO_INDEX) return port == 0 ? MON_XE_NDP : MON_XE_IPN;
    close_index(k, i);
    return 1;
}

/* 1 when message x was sent to XROUT from a port the task owns, open with the random part it was
 * sent with. */
static int routed_from_task(const MonXmsg *k, const XmsgMessage *x, MonXmsgTask task)
{
    if (x->from_remote || x->from_index >= MON_XMSG_PORTS) return 0;
    const XmsgPort *p = &k->ports[x->from_index];
    return p->open && p->owner == task && magic_of(k, x->from_index) == x->sender_magic;
}

/* The letters the task sent to XROUT that XROUT has not answered: the one it holds after a stop by
 * name, and those queued behind it. On lane 2 XROUT's answer was on the sender's port at its next
 * call (MONXE), and an answer never read was gone when the program ended, by MON 0 and by ESCAPE:
 * the next program got the same port and the same element, and XROUT answered it (nd-lang probes
 * MONZJ, MONZI; docs/measurements/xmsg-release-at-program-end-2026-12-09.md). So at the program's
 * end these letters go as that answer went. What the service would have done besides answering
 * is not done; the stop by name said which service it was (BUGS M107). */
static void route_task_end(MonXmsg *k, MonXmsgTask task)
{
    XmsgTask *xt = task_of(k, MON_XMSG_XROUT_TASK, 0);
    if (xt && xt->current != NO_INDEX && routed_from_task(k, &k->messages[xt->current], task)) {
        free_message(k, xt->current);
        xt->current = NO_INDEX;
    }
    uint16_t prev = NO_INDEX;
    for (uint16_t m = k->route_head; m != NO_INDEX;) {
        const uint16_t next = k->messages[m].next;
        if (routed_from_task(k, &k->messages[m], task)) {
            if (prev == NO_INDEX) k->route_head = next;
            else k->messages[prev].next = next;
            if (k->route_tail == m) k->route_tail = prev;
            free_message(k, m);
        } else {
            prev = m;
        }
        m = next;
    }
}

void mon_xmsg_task_end(MonXmsg *k, MonXmsgTask task)
{
    if (!k) return;
    route_task_end(k, task);   /* before its ports close: the letters name them */
    /* The program's own messages first, then its ports: what it held goes with it, so no letter is
     * left in a program's hands when its named port closes (MONXV answered in order after MONXT
     * ended holding such a letter). */
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++)
        if (k->messages[m].in_use && k->messages[m].owner == task) free_message(k, m);
    (void)mon_xmsg_close(k, task, -1);
    /* Its allocated messages: what XMSG does with them at the task's end is not measured
     * (BUGS.md M77). Those on its AAML are freed; one another task holds becomes a normal one. */
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++) {
        XmsgMessage *x = &k->messages[m];
        if (!x->in_use || x->allocated_to != task) continue;
        x->allocated_to = 0u;
        if (x->in_aaml) {
            x->in_aaml = 0;
            x->in_use = 0;
        }
    }
    XmsgTask *t = task_of(k, task, 0);
    if (t) {
        const uint16_t j = (uint16_t)(t - k->tasks);
        memset(t, 0, sizeof *t);
        tb_task_made(k, j, 0u);
    }
}

int mon_xmsg_set_privileged(MonXmsg *k, MonXmsgTask task, int on)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = task_of(k, task, 1);
    if (!t) return MON_XMSG_NOT_BUILT;
    t->privileged = on ? 1u : 0u;
    return 1;
}

int mon_xmsg_set_max_memory(MonXmsg *k, MonXmsgTask task, uint16_t bytes)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = task_of(k, task, 1);
    if (!t) return MON_XMSG_NOT_BUILT;
    t->max_memory = bytes;
    t->has_max_memory = 1u;
    return 1;
}

uint16_t mon_xmsg_task_max_memory(MonXmsg *k, MonXmsgTask task)
{
    if (!k || task == 0u) return 0u;
    const XmsgTask *t = task_of(k, task, 0);
    return t ? t->max_memory : 0u;
}

int mon_xmsg_task_privileged(MonXmsg *k, MonXmsgTask task)
{
    if (!k || task == 0u) return 0;
    const XmsgTask *t = task_of(k, task, 0);
    return (t && t->privileged) ? 1 : 0;
}

int mon_xmsg_port_privileged(MonXmsg *k, uint16_t port)
{
    if (!k || port == 0u || port > MON_XMSG_PORTS) return 0;
    const XmsgPort *p = &k->ports[port - 1u];
    if (!p->open) return 0;
    const XmsgTask *t = task_of(k, p->owner, 0);
    return (t && t->privileged) ? 1 : 0;
}

MonXmsgTask mon_xmsg_port_owner(const MonXmsg *k, uint16_t port)
{
    if (!k || port == 0u || port > MON_XMSG_PORTS) return 0u;
    const XmsgPort *p = &k->ports[port - 1u];
    return p->open ? p->owner : 0u;
}

int mon_xmsg_p2m(MonXmsg *k, MonXmsgTask task, uint16_t port, uint32_t *magic)
{
    if (!k) return MON_XE_NRU;
    const uint16_t i = port_of(k, task, port);
    if (i == NO_INDEX) return MON_XE_IPN;
    *magic = magic_of(k, i);
    return 1;
}

/* The port index a local magic number names, or NO_INDEX (closed, or a stale random part). */
static uint16_t local_port_of_magic(const MonXmsg *k, uint32_t magic)
{
    const uint32_t port = (magic & 0xFFFFu) >> 7;
    if (port == 0u || port > MON_XMSG_PORTS) return NO_INDEX;
    const XmsgPort *p = &k->ports[port - 1u];
    if (!p->open || p->random != (magic & 0x7Fu)) return NO_INDEX;
    return (uint16_t)(port - 1u);
}

int mon_xmsg_m2p(MonXmsg *k, uint32_t magic, uint16_t *port, uint16_t *system)
{
    if (!k) return MON_XE_NRU;
    const uint16_t sys = (uint16_t)(magic >> 16);
    if (sys != k->system) {
        *port = (uint16_t)((magic & 0xFFFFu) >> 7);   /* MFM2P 127043B: low >> 7 */
        *system = sys;
        return 1;
    }
    const uint16_t i = local_port_of_magic(k, magic);
    if (i == NO_INDEX) return MON_XE_IMA;
    *port = (uint16_t)(i + 1u);
    *system = sys;
    return 2;
}

static int not_built(MonXmsg *k, const char *text);

/* XFDMM's limit at XFGET of nbytes: 1 when the task may take them, MON_XE_TMM when not, or
 * MON_XMSG_NOT_BUILT. nd-lang probe MONZT on lane 2 (docs/measurements/xfdmm-lane2-2026-12-14.md):
 * limit 100B, XFGET 100B taken, then XFGET 1 XETMM; after XFREL, XFGET 77B taken, then XFGET 2
 * XETMM; limit 0, XFGET 1 XETMM; limit 177777B, XFGET 10B taken (MONZV). So a task owns its XFGET
 * messages' sizes and may not go past the limit. Whether a size counts in bytes or rounded up to
 * words was not settled by those cases: when the two give different answers the call stops by name,
 * as it does for a task that has sent or queued messages (what they count is not measured). */
static int within_max_memory(MonXmsg *k, const XmsgTask *t, MonXmsgTask task, uint32_t nbytes)
{
    if (!t->has_max_memory) return 1;
    uint32_t bytes = 0u, words = 0u;
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++) {
        const XmsgMessage *x = &k->messages[m];
        if (!x->in_use || x->owner != task) continue;
        if (x->type != 0 || x->allocated_to != 0u)
            return not_built(k, "XFGET under an XFDMM limit while the task holds a sent or allocated message: "
                                "what it counts is not measured");
        bytes += x->size;
        words += (x->size + 1u) & ~1u;
    }
    const int by_bytes = bytes + nbytes <= t->max_memory;
    const int by_words = words + ((nbytes + 1u) & ~1u) <= t->max_memory;
    if (by_bytes != by_words)
        return not_built(k, "XFGET under an XFDMM limit where counting in bytes or in words gives different "
                            "answers: not measured");
    return by_bytes ? 1 : MON_XE_TMM;
}

int mon_xmsg_get(MonXmsg *k, MonXmsgTask task, uint32_t nbytes, uint16_t *msg)
{
    if (!k) return MON_XE_NRU;
    if (nbytes > MON_XMSG_MAX_MSG) return MON_XE_ILM;
    XmsgTask *t = task_of(k, task, 1);
    if (!t) return MON_XE_MFL;
    {
        const int st = within_max_memory(k, t, task, nbytes);
        if (st != 1) return st;
    }
    if (t->alloc_size != 0u && nbytes == t->alloc_size) {
        /* XFALM: "When an XFGET is executed by that task for a buffer of that size, XMSG will first
         * look at the task's AAML" (COSMOS Programmer Guide ND-60.164.3 3.2.4). Which one: nd-lang
         * probe MONYG X on lane 2 - after two were allocated, the second (161613B) came first. */
        uint16_t best = NO_INDEX;
        for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++) {
            const XmsgMessage *x = &k->messages[m];
            if (x->in_use && x->in_aaml && x->allocated_to == task
                && (best == NO_INDEX || x->aaml_order > k->messages[best].aaml_order)) best = m;
        }
        if (best != NO_INDEX) {
            XmsgMessage *x = &k->messages[best];
            const MonXmsgTask keep = x->allocated_to;
            memset(x, 0, sizeof *x - sizeof x->data);
            x->in_use = 1;
            x->allocated_to = keep;
            x->owner = task;
            x->next = NO_INDEX;
            x->routed_to = NO_INDEX;
            x->size = nbytes;
            memset(x->data, 0, nbytes);
            t->current = best;
            *msg = (uint16_t)(best + 1u);
            return 1;
        }
    }
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++) {
        XmsgMessage *x = &k->messages[m];
        if (x->in_use) continue;
        memset(x, 0, sizeof *x - sizeof x->data);
        x->in_use = 1;
        x->owner = task;
        x->next = NO_INDEX;
        x->routed_to = NO_INDEX;
        x->size = nbytes;
        memset(x->data, 0, nbytes);
        t->current = m;
        *msg = (uint16_t)(m + 1u);
        return 1;
    }
    return MON_XE_MFL;
}

int mon_xmsg_allocate(MonXmsg *k, MonXmsgTask task, uint32_t nbytes, uint32_t count)
{
    if (!k) return MON_XE_NRU;
    if (nbytes > MON_XMSG_MAX_MSG) return MON_XMSG_NOT_BUILT;   /* the error is not measured */
    XmsgTask *t = task_of(k, task, 1);
    if (!t) return MON_XMSG_NOT_BUILT;
    /* "All allocated messages for a given task must be of the same size": the answer to another
     * size is not in the guide and not measured. */
    if (t->alloc_size != 0u && t->alloc_size != nbytes) return MON_XMSG_NOT_BUILT;
    uint32_t free_count = 0;
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++)
        if (!k->messages[m].in_use) free_count++;
    /* "if the function fails, due to lack of buffer space, no messages are allocated"; its error
     * code is not given, so that case stops by name. */
    if (count > free_count) return MON_XMSG_NOT_BUILT;
    uint32_t done = 0;
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES && done < count; m++) {
        XmsgMessage *x = &k->messages[m];
        if (x->in_use) continue;
        memset(x, 0, sizeof *x - sizeof x->data);
        x->in_use = 1;
        x->next = NO_INDEX;
        x->routed_to = NO_INDEX;
        x->allocated_to = task;
        x->in_aaml = 1;
        x->aaml_order = ++k->aaml_clock;
        x->size = nbytes;
        done++;
    }
    if (count != 0u) t->alloc_size = nbytes;
    return 1;
}

int mon_xmsg_port_status(MonXmsg *k, MonXmsgTask task, uint16_t port, MonXmsgReceived *out,
                         uint32_t *queued_count)
{
    if (!k) return MON_XE_NRU;
    const uint16_t i = port_of(k, task, port);
    if (i == NO_INDEX) return MON_XE_IPN;
    const XmsgPort *p = &k->ports[i];
    uint32_t n = 0;
    for (uint16_t m = p->head; m != NO_INDEX; m = k->messages[m].next) n++;
    *queued_count = n;
    if (p->head == NO_INDEX) return 0;
    const XmsgMessage *x = &k->messages[p->head];
    out->type = x->type;
    out->sender_magic = x->sender_magic;
    out->port = (uint16_t)(i + 1u);
    out->msg = (uint16_t)(p->head + 1u);
    out->length = x->length;
    out->data0 = (uint16_t)((x->data[0] << 8) | x->data[1]);
    out->status = x->type == MON_XM_TRE ? x->return_status : 0;
    return x->type;
}

int mon_xmsg_general_status(MonXmsg *k, MonXmsgTask task, uint16_t after, uint16_t *port,
                            uint32_t *queued_count)
{
    if (!k) return MON_XE_NRU;
    const uint16_t start = port_of(k, task, after);
    if (start == NO_INDEX) return after == 0u ? MON_XE_NDP : MON_XE_IPN;
    /* the task's ports, opened last first (insertion by opened_order, at most MON_XMSG_PORTS) */
    uint16_t order[MON_XMSG_PORTS];
    uint32_t n = 0, at = 0;
    for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
        const XmsgPort *p = &k->ports[i];
        if (!p->open || p->owner != task) continue;
        uint32_t j = n++;
        while (j > 0u && k->ports[order[j - 1u]].opened_order < p->opened_order) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = i;
    }
    for (uint32_t j = 0; j < n; j++)
        if (order[j] == start) at = j;
    for (uint32_t s = 1; s <= n; s++) {
        const uint16_t i = order[(at + s) % n];
        const XmsgPort *p = &k->ports[i];
        if (p->head == NO_INDEX) continue;
        uint32_t q = 0;
        for (uint16_t m = p->head; m != NO_INDEX; m = k->messages[m].next) q++;
        *port = (uint16_t)(i + 1u);
        *queued_count = q;
        return k->messages[p->head].type;
    }
    return 0;
}

/* The task's current message, or NULL. */
static XmsgMessage *current_of(MonXmsg *k, MonXmsgTask task, XmsgTask **out_task)
{
    XmsgTask *t = task_of(k, task, 0);
    if (out_task) *out_task = t;
    if (!t || t->current == NO_INDEX) return NULL;
    XmsgMessage *x = &k->messages[t->current];
    return (x->in_use && x->owner == task) ? x : NULL;
}

void mon_xmsg_set_events(MonXmsg *k, uint64_t *events)
{
    if (k) k->events = events;
}

uint64_t mon_xmsg_events(const MonXmsg *k)
{
    return (k && k->events) ? __atomic_load_n(k->events, __ATOMIC_ACQUIRE) : 0u;
}

MonWaitResult mon_xmsg_wait(void *context, uint64_t ticket, int64_t timeout_ms)
{
    const MonXmsgWait *w = (const MonXmsgWait *)context;
    struct timespec t0, t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (w->stop && __atomic_load_n(w->stop, __ATOMIC_ACQUIRE)) return MON_WAIT_ABORTED;
        if (w->events && __atomic_load_n(w->events, __ATOMIC_ACQUIRE) != ticket) return MON_WAIT_WOKEN;
        if (timeout_ms >= 0) {
            (void)clock_gettime(CLOCK_MONOTONIC, &t1);
            const int64_t gone = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
            if (gone >= timeout_ms) return MON_WAIT_TIMEOUT;
        }
        mon_clock_hold(2);
    }
}

int mon_xmsg_current(MonXmsg *k, MonXmsgTask task, uint16_t *msg)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    if (!current_of(k, task, &t)) return MON_XE_NDM;
    *msg = (uint16_t)(t->current + 1u);
    return 1;
}

int mon_xmsg_release_msg(MonXmsg *k, MonXmsgTask task, uint16_t msg)
{
    if (!k) return MON_XE_NRU;
    if (msg == 0u || msg > MON_XMSG_MESSAGES) return MON_XE_IBP;
    /* A free element: XEBFC, "message is in a queue" (the free chain). nd-lang probe MONXO E on
     * lane 2: the id of a message freed by XFDCT; measured for that way of freeing only. */
    if (!k->messages[msg - 1u].in_use) return MON_XE_BFC;
    if (k->messages[msg - 1u].owner != task) return MON_XMSG_NOT_BUILT;
    free_message(k, (uint16_t)(msg - 1u));
    /* The kernel's YCHBA (L03 130162B, carved) makes the message current before MFREL frees it,
     * so the task has no current message after any XFREL: nd-lang probe MONXR K, L on lane 2
     * (XFREL of a message that was not current, then XFMST of -1: XENDM). */
    XmsgTask *t = task_of(k, task, 0);
    if (t) t->current = NO_INDEX;
    return 1;
}

int mon_xmsg_set_current(MonXmsg *k, MonXmsgTask task, uint16_t msg, int32_t port)
{
    if (!k) return MON_XE_NRU;
    if (msg == 0u || msg > MON_XMSG_MESSAGES) return MON_XE_IBP;
    const XmsgMessage *x = &k->messages[msg - 1u];
    if (!x->in_use) return MON_XE_BFC;                 /* MONXP N: a released message */
    if (x->owner != task) return MON_XMSG_NOT_BUILT;   /* another task's, or queued: not measured */
    XmsgTask *t = task_of(k, task, 0);
    if (!t) return MON_XMSG_NOT_BUILT;
    t->current = (uint16_t)(msg - 1u);
    if (port < 0) return 1;
    const uint16_t pi = port_of(k, task, (uint32_t)port);
    if (pi == NO_INDEX) return port == 0 ? MON_XMSG_NOT_BUILT : MON_XE_IPN;   /* MONXP J: XEIPN */
    k->ports[pi].current = (uint16_t)(msg - 1u);
    tb_port(k, pi);
    return 1;
}

int mon_xmsg_status(MonXmsg *k, MonXmsgTask task, uint16_t msg, uint32_t *length, int *type,
                    uint32_t *sender_magic)
{
    if (!k) return MON_XE_NRU;
    if (msg == 0u || msg > MON_XMSG_MESSAGES) return MON_XE_IBP;
    /* a free element: XEBFC, as XFREL of one (nd-lang probe MONXZ T on lane 2) */
    if (!k->messages[msg - 1u].in_use) return MON_XE_BFC;
    const XmsgMessage *x = &k->messages[msg - 1u];
    if (x->owner != task) return MON_XE_BNY;
    *length = x->length;
    *type = x->type;
    *sender_magic = x->type != 0 ? x->sender_magic : 0u;
    return 1;
}

int mon_xmsg_release(MonXmsg *k, MonXmsgTask task)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, task, &t);
    if (!x) return MON_XE_NDM;
    free_message(k, t->current);
    t->current = NO_INDEX;
    return 1;
}

int mon_xmsg_write_header(MonXmsg *k, MonXmsgTask task, const uint8_t bytes[6])
{
    if (!k) return MON_XE_NRU;
    XmsgMessage *x = current_of(k, task, NULL);
    if (!x) return MON_XE_NDM;
    if (x->size < 6u) return MON_XMSG_NOT_BUILT;   /* a header in a smaller buffer: not known */
    memcpy(x->data, bytes, 6u);
    /* Communication Guide ND-60.134.2 4.3.2.5: "increments the length parameter if necessary";
     * a new 10B buffer then had length 6 (nd-lang probe MONYG J on lane 2). */
    if (x->length < 6u) x->length = 6u;
    x->disp = 6u;
    return 1;
}

int mon_xmsg_read_header(MonXmsg *k, MonXmsgTask task, uint16_t msg, uint8_t bytes[6])
{
    if (!k) return MON_XE_NRU;
    if (msg == 0u || msg > MON_XMSG_MESSAGES) return MON_XE_IBP;
    const XmsgMessage *x = &k->messages[msg - 1u];
    if (!x->in_use) return MON_XE_IBP;
    if (x->owner != task) return MON_XE_BNY;
    memcpy(bytes, x->data, 6u);
    k->messages[msg - 1u].disp = 6u;   /* MONXD: the next XFWRI with -1 wrote at byte 6 */
    return 1;
}

static int write_message(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                         int32_t disp, uint32_t *written, int user);

int mon_xmsg_write(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                   int32_t disp, uint32_t *written)
{
    return write_message(k, task, options, src, n, disp, written, 0);
}

int mon_xmsg_user_write(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                        int32_t disp, uint32_t *written)
{
    return write_message(k, task, options, src, n, disp, written, 1);
}

static int write_message(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                         int32_t disp, uint32_t *written, int user)
{
    if (!k) return MON_XE_NRU;
    XmsgMessage *x = current_of(k, task, NULL);
    if (!x) return MON_XE_NDM;
    if (options & MON_XF_OPT_RES) x->length = 0u;
    /* -1: at the current displacement (nd-lang probe MONXD: after XFRHD, an XFWRI with -1 wrote
     * at byte 6, not at the end of the 96 bytes) */
    uint32_t at = (disp < 0) ? x->disp : (uint32_t)disp;
    /* nd-lang probes G513C and G513D on lane 2 (through 512B, the same XMSG kernel): at the end of
     * the buffer XEIDP, past its end XEILM, each with the message as it was. Not measured: a
     * displacement beyond the end, and an odd one near it. */
    if (at == x->size) return MON_XE_IDP;
    if (at > x->size || ((at & 1u) && at + 1u + n > x->size)) return MON_XMSG_NOT_BUILT;
    if (at + n > x->size) return MON_XE_ILM;
    /* A program's XFWRI after its XFREA read the last byte sets the length to 0 first (Communication
     * Guide ND-60.134.2 4.3.2.4, the whole-message-read flag): nd-lang probe MONZC on lane 2 - a write of
     * 2 at 0 after a whole read left the length 2, after a part read 12 (J, G). A refused write leaves
     * the message as it was (G513D). XROUT, TADADM and the TAD driver work on the buffer itself, as a
     * program with direct access does, and neither set nor use the flag. */
    if (user && x->whole_read) {
        x->whole_read = 0;
        x->length = 0u;
    }
    if (at & 1u) {   /* odd: rounded up, the byte passed over is filled (MONXD; G513D 14) */
        x->data[at] = 0u;
        at++;
    }
    const uint32_t count = n;
    memcpy(x->data + at, src, count);
    if (at + count > x->length) x->length = at + count;
    x->disp = at + count;
    *written = count;
    return 1;
}

int mon_xmsg_user_read(MonXmsg *k, MonXmsgTask task, uint8_t *dst, uint32_t n, int32_t disp,
                       uint32_t *nread)
{
    const int st = mon_xmsg_read(k, task, dst, n, disp, nread);
    if (st != 1 || *nread == 0u) return st;   /* a read of 0 bytes: not measured, the flag as it was */
    XmsgMessage *x = current_of(k, task, NULL);
    if (x->disp != x->length) return st;
    /* The last byte read: the whole-message-read flag, and the displacement back at 0 - a write at
     * -1 then went to byte 0 (nd-lang probe MONZC K to M on lane 2), a read at -1 starts again at 0
     * (MONXW I, MONXX I to K), and XFRHD still moves it to 6 for a write at -1 (MONXD I). */
    x->whole_read = 1;
    x->disp = 0u;
    return st;
}

int mon_xmsg_read(MonXmsg *k, MonXmsgTask task, uint8_t *dst, uint32_t n, int32_t disp,
                  uint32_t *nread)
{
    if (!k) return MON_XE_NRU;
    XmsgMessage *x = current_of(k, task, NULL);
    if (!x) return MON_XE_NDM;
    uint32_t at = (disp < 0) ? x->disp : (uint32_t)disp;
    /* X -1 (the current displacement) at the end of the message starts again at byte 0: nd-lang
     * probes MONXW I and MONXX I to K on lane 2 read bytes 0-1 of a 4-byte received message after
     * reading all 4, then 2-3, then 0-1. An explicit displacement past the end reads 0 bytes
     * (G513C 11). */
    if (disp < 0 && at >= x->length) at = 0u;
    if (at > x->length) at = x->length;
    const uint32_t left = x->length - at;
    const uint32_t count = (n < left) ? n : left;
    memcpy(dst, x->data + at, count);
    x->disp = at + count;
    *nread = count;
    return 1;
}

/* A port whose wake-up bit an RT program set (its task is its RT description address). */
static int rt_woken_port(const XmsgPort *p)
{
    return p->wake && p->owner >= MON_RT_TABLE_BASE
        && p->owner < MON_RT_TABLE_BASE + MON_RT_PROGRAMS_MAX * MON_RT_DESCRIPTION_WORDS;
}

/* A port whose wake-up bit a background program set (its task is its number nn of BAKnn). */
static int background_woken_port(const XmsgPort *p)
{
    return p->wake && p->owner >= 1u && p->owner <= MON_BACKGROUND_MAX;
}

/* 1 when a port of the task carries an arming by XFGST+XFWAK (mon_xmsg_general_wake) */
static int general_armed(const MonXmsg *k, MonXmsgTask task)
{
    for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
        const XmsgPort *p = &k->ports[i];
        if (p->open && p->owner == task && p->wake && p->wake_by == MON_XF_GST) return 1;
    }
    return 0;
}

/* Clears an arming by XFGST+XFWAK on every port of the task: it is one wake-up for all of them
 * (nd-lang probe MXGX: after a message to the first port woke the program, one to the second gave a
 * full 104B wait). */
static void clear_general(MonXmsg *k, MonXmsgTask task)
{
    for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
        XmsgPort *p = &k->ports[i];
        if (!p->open || p->owner != task || !p->wake || p->wake_by != MON_XF_GST) continue;
        p->wake = 0;
        tb_port(k, i);
    }
}

/* ---- the network (mon_xmsg.h MonXmsgNetOps; docs/plan-xmsg.md step 7; BUGS.md M79) ---- */

static int not_built(MonXmsg *k, const char *text)
{
    (void)snprintf(k->why, sizeof k->why, "%s", text);
    return MON_XMSG_NOT_BUILT;
}

/* XFSND of the task's current message x to magic, a port of another system, from port index from.
 * nd-lang probe MONYQ on lane 2 (docs/measurements/xmsg-remote-hdlc-2026-12-06.md section 3): the
 * four option forms below each went out as one data frame, frame flags 82h, the role byte per
 * option, XMCSM the body length, source the program's port; the call answered T 1, A 1 (also to a
 * closed port on the other side: the refusal comes later, mon_xmsg_net_returned). */
static int send_remote(MonXmsg *k, XmsgTask *t, XmsgMessage *x, uint32_t options, uint32_t magic,
                       uint16_t from)
{
    char text[200];
    const uint16_t system = (uint16_t)(magic >> 16);
    if (!k->net.send) {
        (void)snprintf(text, sizeof text,
                       "XFSND to a port of system %u: no network is attached to this XMSG",
                       (unsigned)system);
        return not_built(k, text);
    }
    /* XFFWD alone (T 004014B) to another system: T 177773B (XENIM), A D X as loaded, nothing on
     * the line (nd-lang probe MONYR, xmsg-remote-hdlc-2-2026-12-06.md section 6). The message is
     * left as it was: what became of it was not measured (BUGS.md M79). */
    if (options == MON_XF_OPT_FWD) return MON_XE_NIM;
    /* The role byte per option, MONYQ (first slice) and MONYR/MONYS (second slice, section 6):
     * XFTCM, XFWTF and XFWAK alone give no role bit, XFBNC gives 08h. */
    uint8_t role;
    if (options == 0u || options == MON_XF_OPT_TCM || options == MON_XF_OPT_WTF || options == MON_XF_OPT_WAK)
        role = 0x00u;
    else if (options == MON_XF_OPT_SEC) role = 0x84u;
    else if (options == MON_XF_OPT_HIP) role = 0x10u;
    else if (options == (MON_XF_OPT_SEC | MON_XF_OPT_HIP)) role = 0x94u;
    else if (options == MON_XF_OPT_BNC) role = 0x08u;
    else {
        (void)snprintf(text, sizeof text, "XFSND to system %u with options %06oB: the frame is not measured",
                       (unsigned)system, (unsigned)options);
        return not_built(k, text);
    }
    if (!k->net.reachable || k->net.reachable(k->net.ctx, system) != 1) {
        /* No link to that system is up and settled. With one, the network makes the reachability
         * exchange itself before the first message (xmsg-remote-hdlc-2 section 5); with none,
         * what SINTRAN does is not measured. */
        (void)snprintf(text, sizeof text, "XFSND to system %u: no link to it is up: not measured", /* BUGS.md M79 */
                       (unsigned)system);
        return not_built(k, text);
    }
    if (x->length == 0u) {
        (void)snprintf(text, sizeof text, "XFSND of an empty message to system %u: not measured", (unsigned)system);
        return not_built(k, text);
    }
    const uint32_t low = ((uint32_t)(from + 1u) << 7) | k->ports[from].random;
    MonXmsgNetSend s;
    memset(&s, 0, sizeof s);
    s.dst_system = system;
    s.dst_port = (uint16_t)(magic & 0xFFFFu);
    s.src_system = k->system;
    s.src_port = (uint16_t)low;
    s.frame_flags = 0x82u;
    s.role = role;
    s.xmcsm = (uint16_t)x->size;   /* the buffer size (mon_xmsg.h, the network) */
    s.secure = (options & MON_XF_OPT_SEC) != 0u;
    s.body = x->data;
    s.length = x->length;
    const char *why = "";
    const int st = k->net.send(k->net.ctx, &s, &why);
    if (st != 1) return not_built(k, why);
    free_message(k, t->current);   /* the message has left this system */
    t->current = NO_INDEX;
    return 1;
}

uint16_t mon_xmsg_system_number_of(const MonXmsg *k)
{
    return k ? k->system : 0u;
}

const char *mon_xmsg_why(const MonXmsg *k)
{
    return k ? k->why : "";
}

void mon_xmsg_set_net(MonXmsg *k, const MonXmsgNetOps *ops)
{
    if (!k) return;
    if (ops) k->net = *ops;
    else memset(&k->net, 0, sizeof k->net);
}

const MonXmsgNetOps *mon_xmsg_net(const MonXmsg *k)
{
    return (k && k->net.send) ? &k->net : NULL;
}

MonXroutNet *mon_xmsg_xrout_net(MonXmsg *k)
{
    return k ? &k->xrout_net : NULL;
}

/* A free message element, set up as queued (no owner), its buffer size bytes; NO_INDEX when the
 * space is full. */
static uint16_t take_free_message(MonXmsg *k, const uint8_t *body, uint32_t length, uint32_t size)
{
    for (uint16_t m = 0; m < MON_XMSG_MESSAGES; m++) {
        XmsgMessage *x = &k->messages[m];
        if (x->in_use) continue;
        memset(x, 0, sizeof *x - sizeof x->data);
        x->in_use = 1;
        x->next = NO_INDEX;
        x->routed_to = NO_INDEX;
        x->from_index = NO_INDEX;
        x->size = size;
        x->length = length;
        memcpy(x->data, body, length);
        return m;
    }
    return NO_INDEX;
}

static void queue_tail(MonXmsg *k, XmsgPort *p, uint16_t m)
{
    k->messages[m].next = NO_INDEX;
    if (p->tail == NO_INDEX) p->head = m;
    else k->messages[p->tail].next = m;
    p->tail = m;
    queued(k);
}

int mon_xmsg_net_port_open(const MonXmsg *k, uint16_t port_word)
{
    if (!k) return 0;
    const uint32_t pn = (uint32_t)port_word >> 7;
    return pn != 0u && pn <= MON_XMSG_PORTS && k->ports[pn - 1u].open
           && k->ports[pn - 1u].random == (port_word & 0x7Fu);
}

int mon_xmsg_net_deliver(MonXmsg *k, const MonXmsgNetSend *in)
{
    char text[240];
    if (!k) return MON_XE_NRU;
    k->why[0] = '\0';
    const uint32_t pn = (uint32_t)in->dst_port >> 7;
    if (in->dst_system != k->system) {
        (void)snprintf(text, sizeof text, "a message from system %u for system %u, not this one (%u): routing on is not built",
                       (unsigned)in->src_system, (unsigned)in->dst_system, (unsigned)k->system);
        return not_built(k, text);
    }
    if (!mon_xmsg_net_port_open(k, in->dst_port)) {
        /* The link refuses such a frame with XEIMA before it is acknowledged (mon_xmsg_net.c asks
         * mon_xmsg_net_port_open); a frame that gets here was acknowledged for a port that is not open. */
        (void)snprintf(text, sizeof text,
                       "a message from %u:%04X for port word %04X, which is not open here, came past the link's XEIMA "
                       "check: an acknowledged message for a closed port is not measured",
                       (unsigned)in->src_system, (unsigned)in->src_port, (unsigned)in->dst_port);
        return not_built(k, text);
    }
    XmsgPort *p = &k->ports[pn - 1u];
    /* A port whose wake-up bit a background program set: as for a message from this system (mon_xmsg_send,
     * MONYL, MONYP), the bit is cleared and the program's restart flag set. Lane 2: the real CONNECT-TO,
     * a background program waiting with XFPST+XFWAK, took TADADM's answer from the other system with
     * XFRCV T 1 (nd-lang docs/measurements/connect-to-remote-lane2-2026-12-08.md section 5 frame 3).
     * A port an RT program woke, or one with no owner that is either, is not measured. */
    const int background = background_woken_port(p);
    if (p->wake && !background) {
        (void)snprintf(text, sizeof text,
                       "a message from system %u for port %u, whose wake-up bit a program that is not a background "
                       "program set: not measured",
                       (unsigned)in->src_system, (unsigned)pn);
        return not_built(k, text);
    }
    const int type = mon_xmsg_net_type_of_role(in->role);
    if (type == 0) {
        (void)snprintf(text, sizeof text, "a message from %u:%04X with role byte %02Xh: the type it is received as is not measured",
                       (unsigned)in->src_system, (unsigned)in->src_port, (unsigned)in->role);
        return not_built(k, text);
    }
    if (in->xmcsm < in->length || in->xmcsm > MON_XMSG_MAX_MSG) {
        (void)snprintf(text, sizeof text, "a message from %u:%04X of %u bytes with XMCSM %u: a buffer smaller than its body "
                       "or larger than MON_XMSG_MAX_MSG is not measured",
                       (unsigned)in->src_system, (unsigned)in->src_port, (unsigned)in->length, (unsigned)in->xmcsm);
        return not_built(k, text);
    }
    const uint16_t m = take_free_message(k, in->body, in->length, in->xmcsm);
    if (m == NO_INDEX) return not_built(k, "a message from another system with the message space full: not measured");
    XmsgMessage *x = &k->messages[m];
    x->type = type;
    x->sender_magic = ((uint32_t)in->src_system << 16) | in->src_port;
    if (type == MON_XM_THI) {
        /* A high-priority message is queued at the head (NDInsight SINTRAN/XMSG/DOC/XMSG-API.md, XFHIP:
         * "queued at head -> type XMTHI"), the rule mon_xmsg_send follows for one from this system.
         * Where lane 2 put one that came from another system among messages already queued was not
         * seen on the line (it is inside the receiving SINTRAN). */
        x->next = p->head;
        p->head = m;
        if (p->tail == NO_INDEX) p->tail = m;
        queued(k);
    } else {
        queue_tail(k, p, m);
    }
    if (background) {
        /* an XFGST+XFWAK arming is one wake-up for all the program's ports (MXGX I, M; from this system) */
        if (p->wake_by == MON_XF_GST) clear_general(k, p->owner);
        p->wake = 0;
        k->restart[p->owner - 1u] = 1u;
        mon_wait_wake();   /* a 104B of that program waiting on its restart flag looks again */
        tb_ports_all(k);   /* the wake-up bit, after queued() */
    }
    return 1;
}

int mon_xmsg_net_type_of_role(uint8_t role)
{
    /* first slice section 5: 00 and 84 (frame flags 82, 86, 92, 96) gave T 1; second slice
     * section 3: E4 T 2, 10 and 94 T 3, 00 T 1; section 1: XROUT's answer from 901 with 60 gave T 2;
     * connect-to-remote-lane2-2026-12-08.md section 7: 40 (TADADM's answers) T 1, 54 (FD 00 from
     * TADADM's port) T 3, 60 (a letter handed back) T 2 */
    switch (role) {
    case 0x00u:
    case 0x40u:
    case 0x84u: return MON_XM_TNO;
    case 0x10u:
    case 0x54u:
    case 0x94u: return MON_XM_THI;
    case 0xE4u:
    case 0x60u: return MON_XM_ROU;
    default: return 0;
    }
}

int mon_xmsg_net_letter(MonXmsg *k, const MonXmsgNetSend *in)
{
    char text[200];
    if (!k) return MON_XE_NRU;
    k->why[0] = '\0';
    if (in->dst_system != k->system) {
        (void)snprintf(text, sizeof text, "a letter from system %u for XROUT of system %u, not this one (%u): not measured",
                       (unsigned)in->src_system, (unsigned)in->dst_system, (unsigned)k->system);
        return not_built(k, text);
    }
    if (in->xmcsm < in->length || in->xmcsm > MON_XMSG_MAX_MSG) {
        (void)snprintf(text, sizeof text, "a letter from %u:%04X of %u bytes with XMCSM %u: a buffer smaller than its body "
                       "or larger than MON_XMSG_MAX_MSG is not measured",
                       (unsigned)in->src_system, (unsigned)in->src_port, (unsigned)in->length, (unsigned)in->xmcsm);
        return not_built(k, text);
    }
    const uint16_t m = take_free_message(k, in->body, in->length, in->xmcsm);
    if (m == NO_INDEX) return not_built(k, "a letter from another system with the message space full: not measured");
    XmsgMessage *x = &k->messages[m];
    x->type = MON_XM_ROU;
    x->sender_magic = ((uint32_t)in->src_system << 16) | in->src_port;
    x->from_remote = 1;
    x->secure = 0;   /* the secure bit of a letter from another system is not known here */
    x->next = NO_INDEX;
    if (k->route_tail == NO_INDEX) k->route_head = m;
    else k->messages[k->route_tail].next = m;
    k->route_tail = m;
    return 1;
}

int mon_xmsg_route_remote(MonXmsg *k)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    return x->from_remote ? 1 : 0;
}

uint32_t mon_xmsg_route_sender(MonXmsg *k)
{
    if (!k) return 0u;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    return x ? x->sender_magic : 0u;
}

int mon_xmsg_send_remote_xrout(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t system,
                               uint16_t from_port)
{
    char text[200];
    if (!k) return MON_XE_NRU;
    k->why[0] = '\0';
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, task, &t);
    if (!x) return MON_XE_NDM;
    const uint16_t from = port_of(k, task, from_port);
    if (from == NO_INDEX) return MON_XE_IPN;
    if (options != 0u) {
        /* T 023014B: nd-lang probe MONYR sent an XSLET this way with role 80h and XMCSM the body
         * length; XMSG-COMMAND sent an XSDSY with role C4h and XMCSM 0100h (xmsg-remote-hdlc-2
         * sections 1 and 6). What makes the difference is not measured. */
        (void)snprintf(text, sizeof text,
                       "XFSND XFROU+XFRRO+%06oB to XROUT of %u: role 80h or C4h (XMCSM 0100h) seen, which one is "
                       "not measured", /* BUGS.md M79 */
                       (unsigned)options, (unsigned)system);
        return not_built(k, text);
    }
    if (!k->net.send) return not_built(k, "XFSND to the XROUT of another system: no network is attached");
    if (!k->net.reachable || k->net.reachable(k->net.ctx, system) != 1) {
        (void)snprintf(text, sizeof text, "XFSND to the XROUT of system %u: no link to it is up: not measured", (unsigned)system);
        return not_built(k, text);
    }
    if (x->length == 0u) return not_built(k, "XFSND of an empty letter to the XROUT of another system: not measured");
    MonXmsgNetSend s;
    memset(&s, 0, sizeof s);
    s.dst_system = system;
    s.dst_port = 0u;
    s.src_system = k->system;
    s.src_port = (uint16_t)(((uint32_t)(from + 1u) << 7) | k->ports[from].random);
    s.frame_flags = 0x82u;   /* MONYR: 82/00, XMCSM 000Eh = its XFGET 14, source the program */
    s.role = 0x00u;
    s.xmcsm = (uint16_t)x->size;
    s.body = x->data;
    s.length = x->length;
    const char *why = "";
    if (k->net.send(k->net.ctx, &s, &why) != 1) return not_built(k, why);
    free_message(k, t->current);
    t->current = NO_INDEX;
    return 1;
}

int mon_xmsg_net_returned(MonXmsg *k, const MonXmsgNetSend *sent, int status)
{
    char text[200];
    if (!k) return MON_XE_NRU;
    k->why[0] = '\0';
    /* A non-secure message refused XEIMA: the sender sees nothing - the call had returned T 1 and
     * none of nine later receives brought it back (nd-lang probe MONYR F,
     * xmsg-remote-hdlc-2-2026-12-06.md section 4). */
    if (status == MON_XE_IMA && !sent->secure && !sent->forwarded) return 1;
    /* XERNA: a letter given up (the line cut, mon_xmsg_net CUT_RETURN_MS), returned XMTRE as after a
     * resend give-up (nd-lang xmsg-repeat-resend-2026-12-07.md section 3: XFRCV T 4, X 177747B). */
    if ((status != MON_XE_IMA && status != MON_XE_RNA) || !sent->secure || sent->forwarded) {
        (void)snprintf(text, sizeof text,
                       "system %u refused a %s%s message from port word %04X with XMSG error %d: what the sender gets is not measured",
                       (unsigned)sent->dst_system, sent->secure ? "secure" : "non-secure",
                       sent->forwarded ? " forwarded" : "", (unsigned)sent->src_port, status);
        return not_built(k, text);
    }
    const uint32_t pn = (uint32_t)sent->src_port >> 7;
    if (pn == 0u || pn > MON_XMSG_PORTS || !k->ports[pn - 1u].open
        || k->ports[pn - 1u].random != (sent->src_port & 0x7Fu))
        return not_built(k, "a secure message refused by another system, whose sending port is closed: not measured");
    XmsgPort *p = &k->ports[pn - 1u];
    if (p->wake) return not_built(k, "a message returned by another system to a port whose wake-up bit is set: not measured");
    const uint16_t m = take_free_message(k, sent->body, sent->length, sent->xmcsm);
    if (m == NO_INDEX) return not_built(k, "a message returned by another system with the message space full: not measured");
    XmsgMessage *x = &k->messages[m];
    x->type = MON_XM_TRE;              /* MONYQ section 4: XFRCV T 4 */
    x->return_status = status;         /* XEIMA X 177755B; XERNA X 177747B */
    x->sender_magic = ((uint32_t)sent->dst_system << 16) | sent->dst_port;   /* XFMST: where it was sent */
    queue_tail(k, p, m);
    return 1;
}

int mon_xmsg_route_forward(MonXmsg *k, MonXmsgNetSend *s, const char **why)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    if (!k->net.send) {
        *why = "XROUT: a letter for another system, and no network is attached";
        return MON_XMSG_NOT_BUILT;
    }
    s->body = x->data;
    s->length = x->length;
    s->xmcsm = (uint16_t)x->size;   /* the buffer: MONYQ 0014h (its XFGET 20), CONNECT-TO 0400h (1024) */
    const int st = k->net.send(k->net.ctx, s, why);
    if (st != 1) return st;
    free_message(k, t->current);
    t->current = NO_INDEX;
    return 1;
}

/* XFSND to magic number -1 goes to the current message's own last sender, the FROM-PORT XMSG keeps in
 * the message descriptor (Communication Guide ND-60.134.2 4.6.2.3), not to the port the task received
 * from last: nd-lang probe MONZA on lane 2 received a message from P2, then one from P3, set the first
 * current again with XFSCM and sent it to -1; it reached P2 (rows P, Q, R). Measured for a received
 * XMTNO message and (probe MONZD) a received XMTHI one, sent with 001014B: it reached its sender as XMTNO; a letter
 * received by name (XMROU) reached the port that sent it to XROUT as XMTNO (probes XWRP, XWSR). A message from XFGET that was never received reached the sending port itself as
 * type 2 (rows U to W), which is not understood: not built, like every other type. */
int mon_xmsg_reply_magic(MonXmsg *k, MonXmsgTask task, uint32_t *magic)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, task, &t);
    if (!x) return MON_XE_NDM;
    /* A letter received by name (XMROU, type 2): its sender_magic is the port that sent it to XROUT. nd-lang probes XWRP
     * and XWSR on lane 2 (docs/measurements/rt-answer-letter-lane2-2026-12-19.md): XFSND 14B to -1 of it gave T 1, A 1,
     * and it reached that port as XMTNO, the bytes as they were - as RT UEXPS answers UE-FUNC-C. */
    if (x->type != MON_XM_TNO && x->type != MON_XM_THI && x->type != MON_XM_ROU) {
        (void)snprintf(k->why, sizeof k->why, "XFSND to -1 of a message of type %d (only a received XMTNO, XMTHI or XMROU is measured)",
                       x->type);
        return MON_XMSG_NOT_BUILT;
    }
    *magic = x->sender_magic;
    return 1;
}

int mon_xmsg_send(MonXmsg *k, MonXmsgTask task, uint32_t options, uint32_t magic, uint16_t from_port)
{
    if (!k) return MON_XE_NRU;
    k->why[0] = '\0';
    if (options & MON_XF_OPT_ROU) return MON_XMSG_NOT_BUILT;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, task, &t);
    if (!x) return MON_XE_NDM;
    const uint16_t from = port_of(k, task, from_port);
    if (from == NO_INDEX) return MON_XE_IPN;
    if (magic == 0xFFFFFFFFu) {
        const int r = mon_xmsg_reply_magic(k, task, &magic);
        if (r != 1) return r;
    }
    if ((magic >> 16) != k->system) return send_remote(k, t, x, options, magic, from);
    /* XFSEC with another option bit is not measured, but for XFHIP (XFSND 121014B, nd-lang probe
     * MONYG L on lane 2: delivered to an open port and received as XMTHI) */
    if ((options & MON_XF_OPT_SEC) && options != MON_XF_OPT_SEC
        && options != (MON_XF_OPT_SEC | MON_XF_OPT_HIP)) return MON_XMSG_NOT_BUILT;
    const uint16_t to = local_port_of_magic(k, magic);
    if (to == NO_INDEX && options == (MON_XF_OPT_SEC | MON_XF_OPT_HIP))
        return MON_XMSG_NOT_BUILT;   /* a secure high-priority message to a closed port: not measured */
    if (to == NO_INDEX && (options & MON_XF_OPT_SEC)) {
        /* A secure message to the magic number of a port that has been closed comes back to the
         * sending port: type XMTRE, the destination's magic number as its sender, the status
         * XEIMA that XFRCV gives in X, the length kept for XFMST (nd-lang probe MONYA Q to S on
         * lane 2). A magic number whose port is open again under another random part, or one
         * never given, is not measured. */
        const uint32_t pn = (magic & 0xFFFFu) >> 7;
        if (pn == 0u || pn > MON_XMSG_PORTS || k->ports[pn - 1u].open) return MON_XMSG_NOT_BUILT;
        XmsgPort *back = &k->ports[from];
        if (rt_woken_port(back) || background_woken_port(back))
            return MON_XMSG_NOT_BUILT;   /* a wake-up by a returned message: not measured */
        const uint16_t m = t->current;
        x->owner = 0u;
        x->routed_to = NO_INDEX;
        x->sender_magic = magic;
        x->type = MON_XM_TRE;
        x->return_status = MON_XE_IMA;
        x->next = NO_INDEX;
        if (back->tail == NO_INDEX) back->head = m;
        else k->messages[back->tail].next = m;
        back->tail = m;
        t->current = NO_INDEX;
        queued(k);
        return 2;
    }
    if (to == NO_INDEX) return MON_XE_IMA;
    /* A message to a port whose wake-up bit a running RT program set: SINTRAN starts that program
     * again after its end (nd-lang probe MONYJ on lane 2, the program's own message XFSND 14B;
     * mon_rt_woken). Not running, or no host to do it: not built. */
    if (rt_woken_port(&k->ports[to]) && mon_rt_woken((unsigned)k->ports[to].owner) != 0)
        return MON_XMSG_NOT_BUILT;
    /* A message to a port whose wake-up bit a background program set: its restart flag is set, and
     * its next 104B comes back at once (nd-lang probes MONYL H, U, \ and MONYP H on lane 2: 0 basic
     * time units of 250). One wake-up for each setting of the bit: a second message, the bit not set
     * again, gave no flag (MONYM K, MONYL N); two messages before one 104B gave one (MONYP b, c). */
    if (background_woken_port(&k->ports[to])) {
        if (k->ports[to].wake_by == MON_XF_GST) clear_general(k, k->ports[to].owner);   /* MXGX I, M */
        k->ports[to].wake = 0;
        k->restart[k->ports[to].owner - 1u] = 1u;
        mon_wait_wake();   /* a 104B of that program waiting on its restart flag looks again */
    }

    const uint16_t m = t->current;
    x->owner = 0u;
    x->routed_to = NO_INDEX;   /* sent on: no longer the letter delivered by name */
    x->sender_magic = magic_of(k, from);
    /* a secure message delivered is received as XMTNO (MONYA H) */
    x->type = (options & MON_XF_OPT_HIP) ? MON_XM_THI : MON_XM_TNO;
    x->return_status = 0;
    XmsgPort *p = &k->ports[to];
    if (x->type == MON_XM_THI) {
        x->next = p->head;
        p->head = m;
        if (p->tail == NO_INDEX) p->tail = m;
    } else {
        x->next = NO_INDEX;
        if (p->tail == NO_INDEX) p->head = m;
        else k->messages[p->tail].next = m;
        p->tail = m;
    }
    t->current = NO_INDEX;
    queued(k);
    return 1;
}

int mon_xmsg_receive(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t port,
                     MonXmsgReceived *out)
{
    if (!k) return MON_XE_NRU;
    const uint16_t i = port_of(k, task, port);
    if (i == NO_INDEX) return MON_XE_IPN;
    XmsgPort *p = &k->ports[i];
    if (p->head == NO_INDEX) {
        if ((options & MON_XF_OPT_WAK) && !general_armed(k, task)) {
            /* over an XFGST+XFWAK arming mon_xmsg_empty_port_wake stops the pair by name */
            p->wake = 1;
            p->wake_by = MON_XF_RCV;   /* XFRRH says so itself (mon_xmsg_empty_port_wake) */
        }
        tb_port(k, i);
        return (options & MON_XF_OPT_WTF) ? MON_XMSG_WAIT : 0;
    }
    p->wake = 0;
    XmsgTask *t = task_of(k, task, 0);
    if (!t) return MON_XE_IPN;
    /* A current message already: the received one becomes current and the old one stays the task's,
     * not current and not queued again (nd-lang probes MONYE J, K, O and MONYF K, L on lane 2:
     * XFSCM back to it was taken); with a message of the task's own XFGET current the received one
     * becomes current too (MONYE V, W). */

    const uint16_t m = p->head;
    XmsgMessage *x = &k->messages[m];
    p->head = x->next;
    if (p->head == NO_INDEX) p->tail = NO_INDEX;
    x->next = NO_INDEX;
    x->owner = task;
    x->disp = 0u;
    t->current = m;
    tb_port(k, i);
    out->type = x->type;
    out->sender_magic = x->sender_magic;
    out->port = (uint16_t)(i + 1u);
    out->msg = (uint16_t)(m + 1u);
    out->length = x->length;
    out->data0 = (uint16_t)((x->data[0] << 8) | x->data[1]);
    out->status = x->type == MON_XM_TRE ? x->return_status : 0;
    return x->type;
}

int mon_xmsg_general_wake(MonXmsg *k, MonXmsgTask task, uint32_t options)
{
    if (!k) return MON_XE_NRU;
    /* XFGST with XFWAK when no port of the program has a message (nd-lang probes MXGW and MXGX on lane 2,
     * a background program of SYSTEM; docs/measurements/monb11-2026-12-14.md there): T 0, X 0, A D as
     * loaded, and a message that then reaches ANY of the program's ports makes its next 104B come back
     * at once - the port opened first (MXGW F, I, J) or the one opened last (MXGW U, X, Y). One wake-up
     * for the arming: after the message to the first port woke it, one to the second gave a full wait
     * (MXGX E, H, I, L, M). Kept here as the wake-up bit of every open port of the program, set by
     * XFGST (wake_by 15), all cleared together (clear_general). */
    if (options == MON_XF_OPT_WAK) {
        if (!(task >= 1u && task <= MON_BACKGROUND_MAX)) {
            /* An RT program (nd-lang probe XWRT on lane 2, one port open): T 0, X 0, A D as loaded,
             * and a letter by name to the port restarts it from its 135B (mon_xmsg_route_deliver).
             * With more ports open it is not measured. */
            if (!(task >= MON_RT_TABLE_BASE && task < MON_RT_TABLE_BASE + MON_RT_PROGRAMS_MAX * MON_RT_DESCRIPTION_WORDS))
                return MON_XMSG_NOT_BUILT;
            unsigned open = 0;
            for (uint16_t i = 0; i < MON_XMSG_PORTS; i++)
                if (k->ports[i].open && k->ports[i].owner == task) open++;
            if (open != 1u) return MON_XMSG_NOT_BUILT;
        }
        for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
            const XmsgPort *p = &k->ports[i];
            if (p->open && p->owner == task && p->wake && p->wake_by != MON_XF_GST)
                return MON_XMSG_NOT_BUILT;   /* a port armed by XFRCV, XFRRH or XFPST already: not measured */
        }
        for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
            XmsgPort *p = &k->ports[i];
            if (!p->open || p->owner != task) continue;
            p->wake = 1;
            p->wake_by = MON_XF_GST;
            tb_port(k, i);
        }
        return 0;
    }
    if (options == 0u) {
        /* XFGST with no option and none waiting clears an XFGST+XFWAK arming (MXGW M, N, then a message
         * to the port and a full 104B wait, R). Over an arming by another call: not measured. */
        for (uint16_t i = 0; i < MON_XMSG_PORTS; i++) {
            const XmsgPort *p = &k->ports[i];
            if (p->open && p->owner == task && p->wake && p->wake_by != MON_XF_GST) return MON_XMSG_NOT_BUILT;
        }
        clear_general(k, task);
        return 0;
    }
    return MON_XMSG_NOT_BUILT;   /* XFWTF with none waiting: the wait is not measured */
}

int mon_xmsg_empty_port_wake(MonXmsg *k, MonXmsgTask task, uint16_t port, unsigned fn, uint32_t options)
{
    if (!k) return MON_XE_NRU;
    const uint16_t i = port_of(k, task, port);
    if (i == NO_INDEX) return MON_XE_IPN;
    XmsgPort *p = &k->ports[i];
    if (p->head != NO_INDEX) return 0;
    if (options & MON_XF_OPT_WAK) {
        /* an arming by XFGST+XFWAK still standing (on any of the task's ports): this pair is not measured */
        if (general_armed(k, task)) return MON_XMSG_NOT_BUILT;
        p->wake = 1;
        p->wake_by = (uint8_t)fn;
        tb_port(k, i);
        return 0;
    }
    if (!p->wake) return 0;
    if (options != 0u) return MON_XMSG_NOT_BUILT;   /* XFWTF on an armed port: not measured */
    /* An arming by XFGST+XFWAK: XFRRH with no option on one empty port clears it on every port of the
     * task (nd-lang probe MXGX R, S, W on lane 2: a message to the other port then gave a full 104B
     * wait), and so does XFGST with no option and none waiting (MXGW M, N, R; mon_xmsg_general_wake).
     * The other calls on such a port are not measured. */
    if (p->wake_by == MON_XF_GST) {
        if (fn != 32u) return MON_XMSG_NOT_BUILT;
        clear_general(k, task);
        return 0;
    }
    /* The pairs measured on lane 2 (a background program; nd-lang docs/measurements/xmsg-background-wake-2026-12-06.md there). */
    if (fn == MON_XF_RCV && p->wake_by == 32u) return 0;   /* MONYP D: left (H woken) */
    if ((fn == 32u && (p->wake_by == MON_XF_RCV || p->wake_by == 14u))   /* MONYP L, MONYM Q */
        || (fn == 14u && p->wake_by == 14u)) {                           /* MONYP T */
        p->wake = 0;
        tb_port(k, i);
        return 0;
    }
    return MON_XMSG_NOT_BUILT;
}

int mon_xmsg_port_wake(const MonXmsg *k, MonXmsgTask task, uint16_t port)
{
    if (!k) return MON_XE_NRU;
    const uint16_t i = port_of(k, task, port);
    if (i == NO_INDEX) return MON_XE_IPN;
    return k->ports[i].wake ? 1 : 0;
}

/* ---- letters to XROUT (docs/plan-xmsg.md section 5) ---- */

int mon_xmsg_send_xrout(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t from_port)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, task, &t);
    if (!x) return MON_XE_NDM;
    const uint16_t from = port_of(k, task, from_port);
    if (from == NO_INDEX) return MON_XE_IPN;
    const uint16_t m = t->current;
    x->owner = 0u;
    x->routed_to = NO_INDEX;   /* sent on: no longer the letter delivered by name */
    x->sender_magic = magic_of(k, from);
    x->from_index = from;
    x->secure = (options & MON_XF_OPT_SEC) != 0u;
    x->type = MON_XM_ROU;
    x->next = NO_INDEX;
    if (k->route_tail == NO_INDEX) k->route_head = m;
    else k->messages[k->route_tail].next = m;
    k->route_tail = m;
    t->current = NO_INDEX;
    return 1;
}

int mon_xmsg_route_take(MonXmsg *k)
{
    if (!k) return MON_XE_NRU;
    if (k->route_head == NO_INDEX) return 0;
    XmsgTask *t = task_of(k, MON_XMSG_XROUT_TASK, 1);
    if (!t) return MON_XE_MFL;
    if (t->current != NO_INDEX) return MON_XMSG_NOT_BUILT;   /* XROUT holds one letter at a time */
    const uint16_t m = k->route_head;
    XmsgMessage *x = &k->messages[m];
    k->route_head = x->next;
    if (k->route_head == NO_INDEX) k->route_tail = NO_INDEX;
    x->next = NO_INDEX;
    x->owner = MON_XMSG_XROUT_TASK;
    x->disp = 0u;
    t->current = m;
    return 1;
}

int mon_xmsg_route_secure(MonXmsg *k)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    return x->secure ? 1 : 0;
}

int mon_xmsg_route_discard(MonXmsg *k)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    free_message(k, t->current);
    t->current = NO_INDEX;
    return 1;
}

int mon_xmsg_route_answer(MonXmsg *k)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    if (x->from_remote || x->from_index >= MON_XMSG_PORTS) return MON_XMSG_NOT_BUILT;   /* mon_xrout.c answers those itself */
    XmsgPort *p = &k->ports[x->from_index];
    /* The port it came from, still open with the same random part: else the letter would be a
     * secure return of its own, not measured. */
    if (!p->open || magic_of(k, x->from_index) != x->sender_magic) return MON_XMSG_NOT_BUILT;
    if (rt_woken_port(p)) return MON_XMSG_NOT_BUILT;   /* a wake-up by a routed answer: not measured */
    /* A background program's port armed for a wake-up: the answer wakes it as a message from a port does.
     * nd-lang probe MXWA on lane 2 (docs/measurements/monb12-2026-12-14.md section 3): armed after the
     * XFWRI by XFGST 040017B, XFPST 040016B or XFRCV 040015B, the XRUNN answer to an XSLET to a name nobody
     * holds brought the next 104B back at once (0 units of 250); not armed, it waited its full time.
     * An arming by XFRRH with XFWAK was not part of the probe and stops by name. */
    const int wake = background_woken_port(p);
    if (wake && p->wake_by != MON_XF_GST && p->wake_by != MON_XF_RCV && p->wake_by != 14u) {
        (void)snprintf(k->why, sizeof k->why,
                       "XROUT's answer to port %u, armed for a wake-up by XFRRH with XFWAK: not measured",
                       (unsigned)x->from_index);
        return MON_XMSG_NOT_BUILT;
    }
    const uint16_t m = t->current;
    x->owner = 0u;
    x->type = MON_XM_ROU;   /* lane 2: XFRCV gave T 2 (XMROU) for the returned letter (MONXE) */
    x->next = NO_INDEX;
    if (p->tail == NO_INDEX) p->head = m;
    else k->messages[p->tail].next = m;
    p->tail = m;
    t->current = NO_INDEX;
    queued(k);
    if (wake) {
        if (p->wake_by == MON_XF_GST) clear_general(k, p->owner);   /* one wake-up for all its ports (MXGX) */
        p->wake = 0;
        k->restart[p->owner - 1u] = 1u;
        mon_wait_wake();   /* a 104B of that program waiting on its restart flag looks again */
        tb_ports_all(k);   /* the wake-up bit, after queued() */
    }
    return 1;
}

MonXroutName *mon_xmsg_xrout_names(MonXmsg *k)
{
    return k ? k->names : NULL;
}

int mon_xmsg_route_from(MonXmsg *k, uint16_t *port_index, uint16_t *random)
{
    if (!k) return MON_XE_NRU;
    XmsgTask *t = NULL;
    const XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    *port_index = x->from_index;
    *random = (uint16_t)(x->sender_magic & 0x7Fu);
    if (x->from_remote || x->from_index >= MON_XMSG_PORTS) return 0;
    const XmsgPort *p = &k->ports[x->from_index];
    return (p->open && magic_of(k, x->from_index) == x->sender_magic) ? 1 : 0;
}

int mon_xmsg_route_deliver(MonXmsg *k, uint16_t port_index, uint16_t random)
{
    if (!k) return MON_XE_NRU;
    if (port_index >= MON_XMSG_PORTS) return 0;
    XmsgTask *t = NULL;
    XmsgMessage *x = current_of(k, MON_XMSG_XROUT_TASK, &t);
    if (!x) return MON_XE_NDM;
    XmsgPort *p = &k->ports[port_index];
    if (!p->open || p->random != random) return 0;
    if (rt_woken_port(p)) {
        /* A letter by name to the port an RT program armed with XFGST+XFWAK while it waits in 135B:
         * the 135B comes back (nd-lang probes XWRT, XWSN on lane 2). The arming goes with it, as for
         * a background program (MXGX). Any other wake-up of an RT program by a routed letter: not measured. */
        /* Armed with XFRCV + XFWAK while the program waits in HOLD (104B), as RT UEXPS waits: nd-lang probe XWHO
         * with XWSN on lane 2 (docs/measurements/rt-hold-letter-lane2-2026-12-19.md): the HOLD ended at once, the
         * letter waited in the port (XFGST 17B T 1, XFRCV T 2 with it as sent), no REPEAT, not started again. */
        if (p->wake_by == 13u && mon_rt_cut_hold((unsigned)p->owner) == 0) {
            p->wake = 0;
        } else if (p->wake_by != MON_XF_GST) {
            (void)snprintf(k->why, sizeof k->why,
                           "XROUT: a letter by name to a port the RT program at %06oB armed with %s + XFWAK, while it "
                           "is not in HOLD (104B): what it does to the program is not measured",
                           (unsigned)p->owner, p->wake_by == 13u ? "XFRCV" : p->wake_by == 32u ? "XFRRH" : "XFPST");
            return MON_XMSG_NOT_BUILT;
        } else {
            if (mon_rt_restart_waiting((unsigned)p->owner) != 0)
                return not_built(k, "XROUT: a letter by name to a port an RT program armed with XFGST + XFWAK while it "
                                    "does not wait in 135B: not measured");
            clear_general(k, p->owner);
        }
    }
    const uint16_t m = t->current;
    x->owner = 0u;
    x->type = MON_XM_ROU;   /* MONXT T: XFRCV on the holder's port gave T 2 */
    x->routed_to = port_index;
    x->disp = 0u;
    x->next = NO_INDEX;
    if (p->tail == NO_INDEX) p->head = m;
    else k->messages[p->tail].next = m;
    p->tail = m;
    t->current = NO_INDEX;
    queued(k);
    return 1;
}

int mon_xmsg_route_out_of_order(const MonXmsg *k)
{
    return k ? k->route_out_of_order : 0;
}
