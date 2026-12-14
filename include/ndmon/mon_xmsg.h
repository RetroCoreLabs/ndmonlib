/*
 * mon_xmsg.h - the XMSG kernel of one emulated SINTRAN III, without a CPU (docs/plan-xmsg.md).
 *
 * Ports, magic numbers, message buffers, send and receive between the tasks of one system. The
 * MON 200B register door (ND-100) and the 512B/513B doors (ND-500) are built on top of this; the
 * network layer joins it later. Only the central SINTRAN thread calls it: no locks, no threads,
 * and it never waits - a call that would wait gives MON_XMSG_WAIT back to the door. The door then
 * has the program wait on its own thread (mon_xmsg_wait, below) for the event counter that this
 * core moves whenever a message is queued on a port: the one value read by another thread.
 *
 * Sources and proof levels (plan section 2):
 *  - Function numbers, option bits, message types, error numbers: ND's own constants, version M
 *    (NDInsight SINTRAN/XMSG/xmsg-constants.json). Documented.
 *  - What each function does: the COSMOS Programmer Guide ND-60.164.3 appendix A (version J),
 *    summarised in NDInsight SINTRAN/XMSG/DOC/XMSG-API.md section 3. Documented.
 *  - The magic number and its 7-bit random part: carved from the XMSG kernel L03 (ZCRMG 131055B,
 *    ZRAND 131152B, MFM2P 126774B; NDInsight SINTRAN/XMSG/DOC/XMSG-MAGIC-NUMBER-LAYOUT-CARVED-2026-07-26.md).
 *  - Table sizes: release notes ND-210373L section 1, VSX L defaults. Documented.
 * Nothing here is measured on lane 2 yet. What a program sees in its registers is the door's
 * business and is not decided here (BUGS.md M59).
 */
#ifndef MON_XMSG_H
#define MON_XMSG_H

#include <stdint.h>
#include "mon_types.h"   /* MonWaitResult */

#ifdef __cplusplus
extern "C" {
#endif

/* Function codes (XF*, the low byte of T at MON 200B). Version M constants. */
enum {
    MON_XF_DUM = 0, MON_XF_DCT = 1, MON_XF_GET = 2, MON_XF_REL = 3, MON_XF_RHD = 4,
    MON_XF_WHD = 5, MON_XF_REA = 6, MON_XF_WRI = 7, MON_XF_SCM = 8, MON_XF_MST = 9,
    MON_XF_OPN = 10, MON_XF_CLS = 11, MON_XF_SND = 12, MON_XF_RCV = 13, MON_XF_GST = 15, MON_XF_M2P = 22,
    MON_XF_P2M = 23
};

/* Option bits in T (bit numbers in the constants file; masks here). One bit has several names;
 * the function decides which one it is. */
#define MON_XF_OPT_TCM  (1u << 8)   /* XFTCM on XFSND (000414B in nd-lang probe MONYR) */
#define MON_XF_OPT_SEC  (1u << 9)   /* XFSEC: secure, returned to the sender if not delivered */
#define MON_XF_OPT_ROU  (1u << 10)  /* XFROU on XFSND: addressed to XROUT */
#define MON_XF_OPT_FWD  (1u << 11)  /* XFFWD on XFSND: forward (XROUT's own sends; 004014B) */
#define MON_XF_OPT_RES  (1u << 12)  /* XFRES on XFWRI: length to 0 before writing */
#define MON_XF_OPT_BNC  (1u << 12)  /* XFBNC on XFSND (010014B in MONYR): the same bit as XFRES */
#define MON_XF_OPT_HIP  (1u << 13)  /* XFHIP on XFSND: high priority, head of the queue */
#define MON_XF_OPT_RRO  (1u << 13)  /* XFRRO on XFSND with XFROU: A names the XROUT system (022014B) */
#define MON_XF_OPT_WAK  (1u << 14)  /* XFWAK on XFRCV: wake-up bit on the port when nothing is queued */
#define MON_XF_OPT_WTF  (1u << 15)  /* XFWTF: wait if the operation is not finished */

/* Message types (XM*), returned by receive. */
enum { MON_XM_TNO = 1, MON_XM_ROU = 2, MON_XM_THI = 3, MON_XM_TRE = 4, MON_XM_KIK = 5 };

/* User errors (XE*), version M constants; returned negative. */
enum {
    MON_XE_TMM = -4,   /* task is not allowed any more memory (XETMM, XMSG-VALUES-L.SYMB; XFGET past XFDMM's limit, nd-lang probe MONZT) */
    MON_XE_NIM = -5,   /* facility not yet implemented (XENIM; XFSND 004014B to another system, MONYR) */
    MON_XE_IBP = -6,  /* illegal message buffer pointer */
    MON_XE_BNY = -7,   /* message buffer not yours */
    MON_XE_NOP = -9,   /* no more ports available */
    MON_XE_NDM = -11,  /* no default message (no current message) */
    MON_XE_BFC = -13,  /* message is in a queue (XFREL of a freed id: nd-lang probe MONXO E) */
    MON_XE_IMA = -19,  /* invalid magic number */
    MON_XE_MFL = -20,  /* message space full */
    MON_XE_ILM = -21,  /* illegal message size */
    MON_XE_IPN = -22,  /* illegal port number */
    MON_XE_PRV = -23,  /* privileged function called without privilege (XEPRV: XFSIN without XFPRV, nd-lang probe MONZW) */
    MON_XE_PVR = -24,  /* privilege request refused (XEPVR: XFPRV from a user other than SYSTEM, nd-lang probe MXRK) */
    MON_XE_RNA = -25,  /* remote system not available (XERNA): a letter given up, returned XMTRE (nd-lang xmsg-repeat-resend-2026-12-07.md section 3) */
    MON_XE_NDP = -29,  /* no port open, so the default port is invalid (XENDP, XMSG-PL-VALUES-L.INCL; XFCLS of port 0 with none open: nd-lang probes MXRB, MXRE) */
    MON_XE_ITL = -30,  /* illegal transfer length for read/write (512B XFWRI of 4001B bytes: nd-lang G513C 14) */
    MON_XE_IDP = -31,  /* illegal displacement in read/write (XFWRI at the end of the buffer: G513C 12) */
    MON_XE_NRU = -37   /* XMSG not running */
};

/* Not XMSG values: answers the door must act on. */
#define MON_XMSG_WAIT      (-1000)  /* XFWTF given and nothing yet: the caller waits */
#define MON_XMSG_NOT_BUILT (-1001)  /* a case this kernel does not do yet: the door stops by name */

/* Sizes, VSX L defaults (ND-210373L section 1): X5PRT 200B ports, X4MES 400B messages,
 * X4MMX 4704B (2500) bytes the largest message. */
#define MON_XMSG_PORTS    128u
#define MON_XMSG_MESSAGES 256u
#define MON_XMSG_MAX_MSG  2500u

typedef struct MonXmsg MonXmsg;

/* A task: an XMSG user (a SINTRAN program; an ND-500 process's shadow task). Any non-zero number
 * the host chooses, the same for every call of one program. */
typedef uint32_t MonXmsgTask;

/* SINTRAN III's ATIM2: resident cell 004137B, the low word of the double word ATIME (004136B),
 * the basic time units (20 ms) counted on the clock level since the system start (L07
 * SYMBOL-1-LIST: ATIME = ATIM1 = 4136B, ATIM2 = 4137B; NPL MP-P2-2 ENT13 "ATIME; D+1; A:=A+C;
 * AD=:ATIME"; ND-820023-1 section on time counts: initialised to zero at start-up). ZRAND loads
 * its seed from this cell whenever the seed is 0 (BUGS.md M58), so the kernel reads it at that
 * moment, never once at the start. */
typedef uint16_t (*MonXmsgAtim2)(void);

/* ATIM2 of the emulated system: the low 16 bits of mon_clock_system_basic_units (11B). */
uint16_t mon_xmsg_system_atim2(void);

/* XMSG started on one system (START-XMSG). atim2 reads SINTRAN's ATIM2 (above); NULL when out of
 * memory or atim2 is NULL. */
MonXmsg *mon_xmsg_start(uint16_t system_number, MonXmsgAtim2 atim2);
/* STOP-XMSG: every port, message and task goes. NULL is allowed. */
void mon_xmsg_stop(MonXmsg *k);

/* The system number of the emulated SINTRAN III (MonSystem.xmsg_system_number), the high word of
 * every local magic number (ZCRMG: XSYID). The host gives it: sintranx from its setting, before it
 * starts XMSG; lane 2 is system 100. 0 = not given: no function that makes a magic number runs.
 * When XMSG is running its tables take the number at once. */
void mon_xmsg_system_set_number(uint16_t system_number);

/* The hashed magic number (RPORT) XFRCV gives in A for a sender: the XMSG kernel L03, MFRCV
 * 126217B-126221B (carved 2026-12-05): LDD 140,B; SHA ZIN 13; REXO SD DA - the system number
 * shifted left 11, XOR the low word, 16 bits. Lane 2, system 100: 020000B XOR the low word
 * (nd-lang probes MONXA K, MONXE F, MONXK H). */
uint16_t mon_xmsg_hashed_magic(uint32_t magic);

/* The local XMSG system name (MonSystem.xmsg_system_name), given by the host as SINTRAN III's
 * XMSG-COMMAND DEFINE-LOCAL-SYSTEM and DEFINE-REMOTE-NAME give it (lane 2: LANE2 = 100, sintranx
 * src/docs/analysis-tadadm-connect-to.md). "" = none. Cut at 15 characters. */
void mon_xmsg_system_set_name(const char *name);
/* The system name of one kernel (XROUT's local system row, XSGIN, CONNECT-TO's own name). The
 * system's kernel takes MonSystem.xmsg_system_name at its start and at every
 * mon_xmsg_system_set_name; a kernel made with mon_xmsg_start on its own starts with "", so two
 * kernels in one process each have their own (sintranx PLAN L4). Cut at 15 characters. */
void mon_xmsg_set_name(struct MonXmsg *k, const char *name);
/* The restart flag (0, 1 set, 2 set at the program's end) of background program background_no
 * (1..MON_BACKGROUND_MAX) as this kernel sees it: the system's kernel uses
 * MonSystem.background_restart, a kernel made on its own a table of its own. 0 for NULL or a number
 * out of range. */
uint8_t mon_xmsg_restart_flag(const struct MonXmsg *k, uint16_t background_no);
/* "" for NULL or no name. */
const char *mon_xmsg_name_of(const struct MonXmsg *k);

/* XMSG on the one emulated SINTRAN III (MonSystem.xmsg_starts). The host starts it as the SINTRAN
 * it stands for does (the lane-2 pack starts XMSG at boot; sintranx at its start); a MON 200B
 * before that stops by name. mon_init forgets it. */
void mon_xmsg_system_start(void);
void mon_xmsg_system_stop(void);
/* The starts since the system start; 0 when XMSG is not running. */
uint16_t mon_xmsg_system_starts(void);
/* The tables of the running XMSG (MonSystem.xmsg), NULL when not started. They are made with
 * MonSystem.xmsg_system_number (0 when the host gave none: the door then makes no magic number)
 * and the system's ATIM2 (mon_xmsg_system_atim2). */
struct MonXmsg *mon_xmsg_system(void);
/* A program of session s has gone back to the command processor or ended: XMSG disconnects its
 * task, as SINTRAN III does (guide appendix A 3.1.5, "On returning to the SINTRAN command
 * processor ... On logout/RT program termination"): its ports closed, its messages freed. The
 * host calls it at that moment, on the central thread. */
struct MonSession;
void mon_xmsg_session_end(struct MonSession *s);
/* The XMSG task of session s: for a session that runs an RT program (rt_program) that RT
 * program, by its RT description address; else its background program BAKnn (the RT program a background
 * program runs under, mon_session.h background_no); 0 for a session with none. */
MonXmsgTask mon_xmsg_session_task(const struct MonSession *s);

/* A program ends: its ports are closed and its messages freed. */
void mon_xmsg_task_end(MonXmsg *k, MonXmsgTask task);

/* XFOPN: open a port; *port its number (1-based): the free port closed last, or at the start the
 * lowest (nd-lang probe MONXC on lane 2). 1 or an XE error. */
int mon_xmsg_open(MonXmsg *k, MonXmsgTask task, uint16_t *port);
/* XFCLS: port 0 the default port (the task's port opened last that is still open; MON_XE_NDP when
 * it has none, nd-lang probes MXRB, MXRC, MXRD, MXRE on lane 2), negative every port of the task.
 * 1 or an XE error. Messages
 * queued on the port are freed (a secure one gives MON_XMSG_NOT_BUILT before anything is done). */
int mon_xmsg_close(MonXmsg *k, MonXmsgTask task, int32_t port);
/* The task that holds port (1-based) open; 0 when it is closed or out of range. */
MonXmsgTask mon_xmsg_port_owner(const MonXmsg *k, uint16_t port);
/* The open port port (1-based) was opened by an ND-500 program: set by the XFOPN handler on the
 * ND-500 door; XFM2P gives such a port's X as 177776B (nd-lang probe G513K) instead of the RT index
 * of the owner's RT description. 1 when set, 0 otherwise or for a closed port. */
void mon_xmsg_port_set_nd500(MonXmsg *k, uint16_t port);
int mon_xmsg_port_nd500(const MonXmsg *k, uint16_t port);
/* XFPRV: the task is privileged (on not 0) or no longer (on 0). Lane 2 (nd-lang probes MONZL and
 * MONZM, nd-lang docs/measurements/xsdrn-take-away-lane2-2026-12-13.md): after a program's XFPRV with
 * A -1, XROUT's XFM2P of the program's port, opened before the XFPRV, answered T 2; without the
 * XFPRV, T 1. XMSG-COMMAND and XROUT call XFPRV before XFOPN and XFM2P of their ports answered T 2
 * too, so it holds for the task's ports opened before and after it. XFPRV with A 0 taking it back
 * is the Communication Guide's (ND-60.134.2 4.5.1), not measured. 1, or an XE error or
 * MON_XMSG_NOT_BUILT (no room for the task record). */
int mon_xmsg_set_privileged(MonXmsg *k, MonXmsgTask task, int on);
/* 1 when the task has given XFPRV with A not 0 and not taken it back, else 0 (also for no task). */
int mon_xmsg_task_privileged(MonXmsg *k, MonXmsgTask task);
/* XFDMM: keep the bytes the task may own as message space (1, or MON_XE_NRU / MON_XMSG_NOT_BUILT);
 * the value given back, 0 when XFDMM was never given. Nothing checks it yet (BUGS.md M138). */
int mon_xmsg_set_max_memory(MonXmsg *k, MonXmsgTask task, uint16_t bytes);
uint16_t mon_xmsg_task_max_memory(MonXmsg *k, MonXmsgTask task);
/* XFSIN from a privileged program: the address of XMSG's basefield, 120200B as on lane 2 (nd-lang
 * probe MONZY). */
uint16_t mon_xmsg_tables_base(void);
/* XFABR: n words of XMSG's area from addr in bank (T bits 14-8) into out, from the kernel's
 * SINTRAN-layout tables (libxmsg src/libxmsg/kernel/xmsg_tables.h; BUGS.md M131). 1, or 0 and *why
 * naming what is not there or not measured. */
int mon_xmsg_tables_read(MonXmsg *k, uint16_t bank, uint16_t addr, uint16_t n, uint16_t *out,
                         const char **why);
/* 1 when the open port port (1-based) belongs to a task that is privileged (XFPRV), else 0. */
int mon_xmsg_port_privileged(MonXmsg *k, uint16_t port);
/* XFP2M: the magic number of one of the task's ports (0 = default). 1 or an XE error. */
int mon_xmsg_p2m(MonXmsg *k, MonXmsgTask task, uint16_t port, uint32_t *magic);
/* XFM2P: port and system of a magic number. 1 (remote), 2 (a local port) or an XE error. The
 * guide's 2 is "privileged owner"; which local ports give 2 and which 3 is not known, so 3 and
 * the privileged split are not given (BUGS.md M59). */
int mon_xmsg_m2p(MonXmsg *k, uint32_t magic, uint16_t *port, uint16_t *system);

/* XFGET: a buffer of nbytes bytes, which becomes the task's current message; *msg its number in
 * this kernel (1-based). 1 or an XE error. */
int mon_xmsg_get(MonXmsg *k, MonXmsgTask task, uint32_t nbytes, uint16_t *msg);
/* XFREL of message msg (1-based, as XFGET gave it): back to the pool. 1, MON_XE_IBP for 0 or a
 * message not in use, MON_XMSG_NOT_BUILT for another task's message (not measured). */
int mon_xmsg_release_msg(MonXmsg *k, MonXmsgTask task, uint16_t msg);
/* XFSCM: message msg (1-based) becomes the task's current message; with port >= 0 (0 = the
 * default port) also the port's. As the XMSG kernel L03 MFSCM 124530B (carved): YCHBA checks the
 * message and makes it current first, then YCHPT checks the port. 1, MON_XE_IBP (0 or past the
 * table), MON_XE_BFC (not in use), MON_XE_IPN (a port the task does not hold), or
 * MON_XMSG_NOT_BUILT (another task's message, or port 0 with no port open: not measured). */
int mon_xmsg_set_current(MonXmsg *k, MonXmsgTask task, uint16_t msg, int32_t port);
/* XFMST of message msg: its length, its type (MON_XM_* for a received message, 0 for a buffer of
 * the task's own XFGET) and the magic number of the port it was sent from (0 for an own buffer).
 * 1, MON_XE_BFC for a free element (nd-lang probe MONXZ T on lane 2: XFMST of a released message),
 * MON_XE_IBP for 0 or past the table, MON_XE_BNY for another task's message. For a letter XROUT
 * delivered by name the magic is the letter's SENDER (MONXZ O: XFP2M of the sending port, H). */
int mon_xmsg_status(MonXmsg *k, MonXmsgTask task, uint16_t msg, uint32_t *length, int *type,
                    uint32_t *sender_magic);
/* XFREL: the current message back to the pool. 1 or an XE error. */
int mon_xmsg_release(MonXmsg *k, MonXmsgTask task);
/* XFWHD: the first six bytes of the current message; length and displacement become 6. */
int mon_xmsg_write_header(MonXmsg *k, MonXmsgTask task, const uint8_t bytes[6]);
/* XFRHD: the first six bytes of the task's message msg; its displacement becomes 6 (MONXD). */
int mon_xmsg_read_header(MonXmsg *k, MonXmsgTask task, uint16_t msg, uint8_t bytes[6]);
/* The task's current message (a message pointer of -1, Communication Guide ND-60.134.2 appendix B):
 * 1 and *msg its number, or MON_XE_NDM when the task has none (nd-lang probe MONXH on lane 2: XFRHD
 * of -1 with no message, after the message was sent, after it was released). */
int mon_xmsg_current(MonXmsg *k, MonXmsgTask task, uint16_t *msg);

/* The event counter (XFWTF, sintranx plan-xmsg section 7): the core adds 1 to *events, atomically,
 * whenever a message is queued on a port (XFSND, XROUT's answer). The counter belongs to the host
 * and outlives the tables (MonSystem.xmsg_events for the system's XMSG); NULL: none is kept. */
void mon_xmsg_set_events(MonXmsg *k, uint64_t *events);
/* The counter now (0 with none): read on the central thread, in the same look that found nothing
 * queued, and given to the wait as its ticket, so no message is missed. */
uint64_t mon_xmsg_events(const MonXmsg *k);

/* What the wait of an XFRCV with XFWTF looks at; the door keeps it in the program's MonSession
 * (MonSession.xmsg_wait) for the length of the wait. */
typedef struct MonXmsgWait {
    const volatile int *stop;     /* the run's stop flag, or NULL */
    const uint64_t *events;       /* the system's event counter */
} MonXmsgWait;
/* MonCallWait.wait for XFWTF (mon_types.h), on the program's thread: MON_WAIT_WOKEN as soon as the
 * counter is not the ticket (a message was queued on some port: the call looks again),
 * MON_WAIT_ABORTED when the stop flag is set, MON_WAIT_TIMEOUT after timeout_ms (-1: none). Looks
 * every 2 ms; touches nothing but the two cells it is given. */
MonWaitResult mon_xmsg_wait(void *context, uint64_t ticket, int64_t timeout_ms);
/* XFWRI: n bytes at displacement disp (-1: at the current displacement, MONXD; odd: rounded up,
 * the byte skipped is 0);
 * options MON_XF_OPT_RES. *written the bytes written (cut at the buffer's size). 1 or an XE error. */
int mon_xmsg_write(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                   int32_t disp, uint32_t *written);
/* XFREA: up to n bytes from displacement disp (-1: from the current displacement). */
int mon_xmsg_read(MonXmsg *k, MonXmsgTask task, uint8_t *dst, uint32_t n, int32_t disp,
                  uint32_t *nread);
/* XFREA and XFWRI as a program makes them (the 200B, 512B and 513B door): as mon_xmsg_read and
 * mon_xmsg_write, with the whole-message-read flag - a read of the last byte sets it and puts the
 * displacement back at 0; the next write sets the length to 0 first (nd-lang probe MONZC). */
int mon_xmsg_user_read(MonXmsg *k, MonXmsgTask task, uint8_t *dst, uint32_t n, int32_t disp,
                       uint32_t *nread);
int mon_xmsg_user_write(MonXmsg *k, MonXmsgTask task, uint32_t options, const uint8_t *src, uint32_t n,
                        int32_t disp, uint32_t *written);

/* XFSND to magic number -1: the magic number of the current message's own last sender. 1, MON_XE_NDM
 * with no current message, MON_XMSG_NOT_BUILT for a message that is not a received XMTNO or XMTHI (why
 * in mon_xmsg_why). nd-lang probes MONZA, MONZD. */
int mon_xmsg_reply_magic(MonXmsg *k, MonXmsgTask task, uint32_t *magic);
/* XFSND: the current message to magic (0xFFFFFFFF: to the current message's own last sender, as
 * mon_xmsg_reply_magic),
 * from the task's port from_port (0 = default); options MON_XF_OPT_HIP. The message leaves the
 * task. 1, an XE error, or MON_XMSG_NOT_BUILT (another system, secure, to XROUT). */
int mon_xmsg_send(MonXmsg *k, MonXmsgTask task, uint32_t options, uint32_t magic, uint16_t from_port);
/* (mon_xmsg_send gives 2 for a secure message (MON_XF_OPT_SEC alone) to the magic number of a port
 * that has been closed: it is queued back on from_port as XMTRE with status XEIMA - nd-lang probe
 * MONYA on lane 2.) */

/* XROUT is an XMSG task of its own (owner, 2026-12-03: "own task, real hooks"; docs/plan-xmsg.md
 * section 5), not a SINTRAN program: this is its task number. It reaches the kernel only through
 * the functions below and the ordinary ones (read, write, release) under this number. */
#define MON_XMSG_XROUT_TASK 0xFFFF0001u

/* XFSND with XFROU: the current message, a letter, to the local XROUT, from the task's port
 * from_port (0 = default); options MON_XF_OPT_SEC (secure: returned to the sender if not
 * delivered). The letter is queued for XROUT (mon_xrout_serve takes it) and leaves the task.
 * 1 or an XE error. */
int mon_xmsg_send_xrout(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t from_port);
/* XROUT's hooks. take: the next letter queued for XROUT becomes the current message of
 * MON_XMSG_XROUT_TASK; 1, or 0 when none waits. answer: XROUT's current message goes back to the
 * port it was sent from as type XMROU (2), as lane 2 returned an XSLET letter (nd-lang probe MONXE);
 * 1, or MON_XMSG_NOT_BUILT when that port is closed (a secure return, not measured). */
int mon_xmsg_route_take(MonXmsg *k);
int mon_xmsg_route_answer(MonXmsg *k);
/* secure: 1 when XROUT's current letter was sent with XFSEC, 0 when not, or an XE error.
 * discard: XROUT's current letter is released, as XMSG does with a non-secure message it cannot
 * deliver (COSMOS Programmer Guide ND-60.164.3, XFSEC). 1 or an XE error. */
int mon_xmsg_route_secure(MonXmsg *k);
int mon_xmsg_route_discard(MonXmsg *k);

/* XROUT's name table (XSNAM, 102B). It belongs to XROUT; the kernel only keeps the room for it in
 * the system's XMSG record and kicks XROUT when a port closes (mon_xrout_port_closed), as SINTRAN's
 * port close kicks XROUT (5PKOC; docs/plan-xmsg.md section 5). A name is the bytes of the letter's
 * parameter -1, compared byte for byte (case folding not measured). */
#define MON_XROUT_NAMES    64u
#define MON_XROUT_NAME_MAX 32u
typedef struct MonXroutName {
    uint8_t  used;
    uint8_t  len;
    uint16_t port_index;    /* the holder: a port index of the kernel, and its random part */
    uint16_t random;
    uint8_t  name[MON_XROUT_NAME_MAX];
    uint8_t  connection;    /* given by XSCRS (a connection port), not XSNAM */
    uint16_t seats;         /* XSCRS: the seats left (parameter 2, one taken per letter forwarded) */
} MonXroutName;
MonXroutName *mon_xmsg_xrout_names(MonXmsg *k);   /* MON_XROUT_NAMES entries */
/* from: the port XROUT's current letter was sent from (index and random part); 1 when that port
 * is still open with that random part, 0 when not, or an XE error. */
int mon_xmsg_route_from(MonXmsg *k, uint16_t *port_index, uint16_t *random);
/* deliver: XROUT's current letter goes, as it was sent, to the port port_index (with the random
 * part random) as type XMROU with the sender's magic number (nd-lang probe MONXT T on lane 2).
 * 1, 0 when that port is no longer open with that random part, or an XE error. */
int mon_xmsg_route_deliver(MonXmsg *k, uint16_t port_index, uint16_t random);
/* 1 once a port that a letter was delivered to by name was closed while a program still held that
 * letter: lane 2 then answered the next XROUT letters out of order (MONXT ] c; BUGS.md M70). */
int mon_xmsg_route_out_of_order(const MonXmsg *k);
/* XROUT: the port index i was closed; its names go (MONXT X then ], MONXV F). */
void mon_xrout_port_closed(MonXmsg *k, uint16_t i);

/* XROUT: serve every letter queued for it, one at a time, as the real XROUT does when the kernel
 * kicks it (src/support/mon_xrout.c). 1, or MON_XMSG_NOT_BUILT with *why naming the service or
 * case that is not built (the letter is left with XROUT until the program that sent it ends:
 * mon_xmsg_task_end frees it then, BUGS M107). */
int mon_xrout_serve(MonXmsg *k, const char **why);

typedef struct MonXmsgReceived {
    int      type;          /* MON_XM_* */
    uint32_t sender_magic;  /* the port it was sent from */
    uint16_t port;          /* the port it arrived on */
    uint16_t msg;           /* now the task's current message */
    uint32_t length;        /* bytes in it */
    int      status;        /* an XMTRE (returned) message: why, an XE error (MONYA R: XEIMA) */
    uint16_t data0;         /* its bytes 0 and 1, byte 0 high (XFRRH's X, MONYG N) */
} MonXmsgReceived;

/* XFPST: the first message queued on the task's port (0 = default), left queued; *queued_count
 * the queue length. Its type (> 0) and *out filled (msg, sender_magic, data0), 0 when nothing is
 * queued, or an XE error. Communication Guide ND-60.134.2 4.3.1.3; nd-lang probe MONYG F, M. */
int mon_xmsg_port_status(MonXmsg *k, MonXmsgTask task, uint16_t port, MonXmsgReceived *out,
                         uint32_t *queued_count);
/* XFGST: the task's ports in the order opened last first (as XTPRT/XPCHN chain them), looked at
 * round from the one after port `after` (0 = the default port, the one opened last) to `after`
 * itself; the first with a message queued. Its type (> 0), *port and *queued_count (that port's
 * queue length) filled; 0 when none has one; MON_XE_IPN when `after` is not the task's open port,
 * MON_XE_NDP for 0 with none open. Communication Guide ND-60.134.2 4.3.1.4; nd-lang probes MXRJ,
 * MXRL on lane 2 (docs/measurements/xmsg-round5-lane2-2026-12-14.md section 2). */
int mon_xmsg_general_status(MonXmsg *k, MonXmsgTask task, uint16_t after, uint16_t *port,
                            uint32_t *queued_count);

/* XFALM (COSMOS Programmer Guide ND-60.164.3 3.2.4): count messages of nbytes bytes taken from
 * the free space and put on the task's Available Allocated Message List (AAML); an XFGET of that
 * size takes the last one put there first (nd-lang probe MONYG X), an XFREL puts it back. 1, or
 * MON_XMSG_NOT_BUILT for a case whose answer is not known (another size than the task's
 * allocated one, too few free messages, more than a message holds). */
int mon_xmsg_allocate(MonXmsg *k, MonXmsgTask task, uint32_t nbytes, uint32_t count);

/* XFRCV on the task's port (0 = default); options MON_XF_OPT_WTF, MON_XF_OPT_WAK. The message's
 * type (> 0), 0 when nothing is queued and no wait was asked, MON_XMSG_WAIT when the caller must
 * wait, or an XE error. A queued message is received with or without XFWAK (guide appendix A,
 * XMPFRCV: "Unless a message is already waiting on localPort, a 'wake up' bit will be set";
 * nd-lang probe MONXE F on lane 2) and clears the port's wake-up bit; with nothing queued XFWAK
 * sets it (MONXF C, J, K: T 0). */
int mon_xmsg_receive(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t port,
                     MonXmsgReceived *out);

/* What XFRCV (fn 13), XFRRH (32) or XFPST (14) with options does to the wake-up bit of the task's
 * port (0 = default) when the port is empty; called after the call itself. With XFWAK the bit is
 * set; with no option it is left or cleared as measured on lane 2 (XFRCV after XFRRH+XFWAK left;
 * XFRRH after XFRCV+XFWAK or XFPST+XFWAK, and XFPST after XFPST+XFWAK, cleared); any other pair, and
 * XFWTF on an armed port, gives MON_XMSG_NOT_BUILT. 0, MON_XMSG_NOT_BUILT or an XE error. */
int mon_xmsg_empty_port_wake(MonXmsg *k, MonXmsgTask task, uint16_t port, unsigned fn, uint32_t options);

/* What XFGST (fn 15) with options does when no port of the task has a message; called after the
 * call itself. XFWAK (a background program) sets the wake-up bit of every open port of the task, one
 * wake-up for all of them (the first message to any of them clears them all); no option clears such
 * an arming. Over an arming by XFRCV, XFRRH or XFPST, XFWTF, or an RT program: MON_XMSG_NOT_BUILT.
 * nd-lang probes MXGW, MXGX on lane 2. 0, MON_XMSG_NOT_BUILT or an XE error. */
int mon_xmsg_general_wake(MonXmsg *k, MonXmsgTask task, uint32_t options);

/* The wake-up bit of the task's port (0 = default): 1 set, 0 clear, or an XE error. A message to a
 * port whose bit an RT program set marks it REPEAT (mon_rt_woken); one whose bit a background
 * program set clears the bit and sets that program's restart flag (MonSystem.background_restart). */
int mon_xmsg_port_wake(const MonXmsg *k, MonXmsgTask task, uint16_t port);

/* The next 7-bit random part after seed (ZRAND, carved), for tests: *seed is updated; atim2 is
 * read each time the seed is 0. */
uint16_t mon_xmsg_next_random(uint16_t *seed, MonXmsgAtim2 atim2);

/* The system number this kernel was made with (XSYID). 0 for NULL. */
uint16_t mon_xmsg_system_number_of(const MonXmsg *k);

/* The text of the last MON_XMSG_NOT_BUILT the kernel gave from mon_xmsg_send or the network
 * functions below, naming the case; "" when there is none. */
const char *mon_xmsg_why(const MonXmsg *k);

/* ---- the network (docs/plan-xmsg.md step 7; BUGS.md M79) ----
 *
 * The kernel knows nothing of links, LAPB or sockets. A network module (mon_xmsg_net.h, built on
 * libxmsg) gives it this table; with none, a message to another system stops by name as before.
 * What crosses, measured on lane 2 (nd-lang docs/measurements/xmsg-remote-hdlc-2026-12-06.md,
 * probe MONYQ, SINTRAN III system 100 to a libxmsg node as system 901):
 *  - XFSND to a remote magic: sub-header frame flags 82h, role 00h (no option), 84h (XFSEC), 10h
 *    (XFHIP), 94h (XFSEC + XFHIP); XMCSM = the message's buffer size; source = the program's port.
 *  - XSLET with parameter -2, forwarded by XROUT to the remote XROUT (port word 0): frame flags 86h,
 *    role E4h, XMCSM = the buffer size, source = the port that sent the letter, the body unchanged.
 * XMCSM is the size of the message's buffer (the
 * XFGET size, which a received message keeps), not the body length. Lane 2 (nd-lang
 * docs/measurements/connect-to-remote-lane2-2026-12-08.md section 4): 0400h on the real CONNECT-TO's
 * letter and TAD open, 0108h on TAD data, 0008h on its 7DCON (a 6-byte body); the same program in
 * sintranx reserved 1024, 264 and 8 bytes for those messages (XFGET, measured 2026-12-08). Probes
 * MONYQ and MONYR reserved exactly their body (XFGET 6, 14, 20), which is why XMCSM looked like the
 * length there. */
typedef struct MonXmsgNetSend {
    uint16_t dst_system, dst_port;   /* the port word (port << 7 | random); 0 = XROUT */
    uint16_t src_system, src_port;
    uint8_t  frame_flags, role;
    uint16_t xmcsm;
    int      secure;                 /* returned to the sender if not delivered */
    int      forwarded;              /* a letter XROUT sent on (XFFWD) */
    const uint8_t *body;
    uint32_t length;
} MonXmsgNetSend;

typedef struct MonXmsgNetOps {
    void *ctx;
    /* Put one message on the link to dst_system. 1, or MON_XMSG_NOT_BUILT and *why. */
    int (*send)(void *ctx, const MonXmsgNetSend *s, const char **why);
    /* XROUT's XSLKI (START-LINK) on logical unit lu. 1, or MON_XMSG_NOT_BUILT and *why. */
    int (*link_start)(void *ctx, uint16_t lu, const char **why);
    /* 1 when a link to system is up and settled, 0 when not. Whether the reachability exchange
     * has been made is the network's business: a message sent before it waits there for it
     * (nd-lang docs/measurements/xmsg-remote-hdlc-2-2026-12-06.md section 5). */
    int (*reachable)(void *ctx, uint16_t system);
    /* How many messages sent to system are not yet acknowledged by it (on the link or waiting for
     * the reachability exchange); *acked_ms is the host time the last acknowledgement from it came
     * (0 before any). Used for XFSND with XFWTF to another system: on lane 2 that send returned
     * when the other system's acknowledgement of the message arrived (nd-lang
     * docs/measurements/tadadm-fd-xfwtf-lane2-2026-12-08.md). */
    int (*unacknowledged)(void *ctx, uint16_t system, uint32_t *acked_ms);
} MonXmsgNetOps;

/* The network table (copied); NULL takes it away. */
void mon_xmsg_set_net(MonXmsg *k, const MonXmsgNetOps *ops);
/* The table now, or NULL when none is given. */
const MonXmsgNetOps *mon_xmsg_net(const MonXmsg *k);

/* A message from another system for one of our ports (in->dst_port). It is queued there as XFRCV
 * T 1 (XMTNO) with the sender's magic = in->src_system and in->src_port as they stood in the
 * sub-header, whatever its frame flags and role (MONYQ section 5: 82/00, 82/84, 86/00, 96/00,
 * 92/00 all gave T 1). Its buffer is in->xmcsm bytes (TADADM on lane 2 wrote its 28-byte answer
 * over the 13-byte TAD open that came with XMCSM 0400h). 1, or MON_XMSG_NOT_BUILT (mon_xmsg_why) for a case not measured: a closed
 * port or a stale random part, a port with its wake-up bit set, no free message. */
int mon_xmsg_net_deliver(MonXmsg *k, const MonXmsgNetSend *in);
/* 1 when port_word (the 16-bit port word of a sub-header) names a port open here with that random
 * part, else 0. The link asks it before it acknowledges a data frame: a frame for a port that is not
 * open is refused with XEIMA and not acknowledged (BUGS.md M79 item 6). */
int mon_xmsg_net_port_open(const MonXmsg *k, uint16_t port_word);
/* The other side refused a message this kernel sent (sent: what went out). A secure message
 * refused XEIMA comes back to its port as XMTRE with status XEIMA and the destination's magic as
 * its sender (MONYQ section 4: XFRCV T 4 X 177755B, XFMST the destination, the bytes as sent).
 * 1, or MON_XMSG_NOT_BUILT for anything else (not measured). */
int mon_xmsg_net_returned(MonXmsg *k, const MonXmsgNetSend *sent, int status);
/* A datagram from another system for XROUT (port word 0): a letter. It is queued for the local
 * XROUT with the sender's magic = in->src_system and in->src_port; the caller then runs
 * mon_xrout_serve. 1, or MON_XMSG_NOT_BUILT (mon_xmsg_why). */
int mon_xmsg_net_letter(MonXmsg *k, const MonXmsgNetSend *in);
/* 1 when XROUT's current letter came from another system (mon_xmsg_net_letter), 0 when from a
 * local port, or an XE error. */
int mon_xmsg_route_remote(MonXmsg *k);
/* The sender's magic number of XROUT's current letter, 0 when XROUT holds none. */
uint32_t mon_xmsg_route_sender(MonXmsg *k);
/* The XMSG message type a message from another system is received as, by its role byte, as
 * measured on lane 2 (nd-lang xmsg-remote-hdlc-2026-12-06.md section 5 and
 * xmsg-remote-hdlc-2-2026-12-06.md sections 1 and 3): 00h, 84h -> XMTNO (1); 10h, 94h -> XMTHI
 * (3); E4h, 60h -> XMROU (2). 0 for any other role byte (not measured). */
int mon_xmsg_net_type_of_role(uint8_t role);
/* XFSND with XFROU + XFRRO (T 022014B) and A = another system: the current letter goes straight to
 * that system's XROUT (port word 0) from the task's port, not through the local XROUT (MONYR,
 * xmsg-remote-hdlc-2 section 6): frame flags 82h, role 00h, XMCSM the body length. options: 0,
 * or MON_XF_OPT_SEC, which stops by name (role 80h from the probe, C4h with XMCSM 0100h from
 * XMSG-COMMAND: what decides it is not measured). 1, an XE error or MON_XMSG_NOT_BUILT. */
int mon_xmsg_send_remote_xrout(MonXmsg *k, MonXmsgTask task, uint32_t options, uint16_t system,
                               uint16_t from_port);

/* XROUT's remote systems (XSDRN, DEF-REMOTE) and links (XSLKI). Kept in the kernel record for
 * room only, like the name table; they belong to XROUT (mon_xrout.c). */
#define MON_XROUT_REMOTES 16u
typedef struct MonXroutRemote {
    uint8_t  used;
    uint8_t  len;
    uint8_t  is_friend;     /* XSDAT sub-service 1 (DEFINE-FRIEND-SYSTEM) */
    uint16_t number;
    uint16_t seq;           /* the low half of the row's key (number, seq), 1..127, written once when
                             * the name is given (L07 077-S3XROU 005741-005756, 020061-020064) */
    uint8_t  name[MON_XROUT_NAME_MAX];
} MonXroutRemote;
/* XSDSY (74, DEFINE-SYSTEM-ROUTE): system is reached via the system via. */
#define MON_XROUT_ROUTES 16u
typedef struct MonXroutRoute {
    uint8_t  used;
    uint16_t system;
    uint16_t via;
} MonXroutRoute;
typedef struct MonXroutNet {
    MonXroutRemote remotes[MON_XROUT_REMOTES];
    MonXroutRoute routes[MON_XROUT_ROUTES];
    uint16_t links;         /* XSLKI letters answered */
} MonXroutNet;
MonXroutNet *mon_xmsg_xrout_net(MonXmsg *k);
/* What XROUT does for DEF-REMOTE (XSDRN) once the letter is read: the remote system name (1 to
 * MON_XROUT_NAME_MAX characters) is system number. Also the host's way in, for a link it was told
 * about in its own settings, as SINTRAN's start-up commands run XMSG-COMMAND DEF-REMOTE. 1, or
 * MON_XMSG_NOT_BUILT and *why (a name or number already defined, the local number, a full table:
 * not measured). */
int mon_xrout_define_remote(MonXmsg *k, const char *name, uint16_t number, const char **why);
/* What XROUT does for START-LINK (XSLKI) once the letter is read: the network starts link lu
 * (SABM). Also the host's way in, as SINTRAN's start-up commands run XMSG-COMMAND START-LINK. 1, or
 * MON_XMSG_NOT_BUILT and *why (a second link: its answer is not measured; no network attached). */
int mon_xrout_start_link(MonXmsg *k, uint16_t lu, const char **why);
/* The letter XROUT holds now (its current message) goes to another system as s describes (body
 * and length are filled here from the letter), then is released. 1, or MON_XMSG_NOT_BUILT. */
int mon_xmsg_route_forward(MonXmsg *k, MonXmsgNetSend *s, const char **why);

#ifdef __cplusplus
}
#endif

#endif /* MON_XMSG_H */
