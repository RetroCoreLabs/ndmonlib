/*
 * mon_tadadm_service.h - TADADM run as a service on ndmonlib's own XMSG kernel (mon_xmsg.h), with
 * the side of SINTRAN III's TAD driver that was measured, as close to what lane 2 did as was measured
 * (nd-lang docs/measurements/tad-login-lane2-2026-12-07.md section 6, the guest MON trace of TADADM and
 * CONNECT-TO; nd-lang xmsg-tadadm-functions-2026-12-06.md; sintranx src/docs/analysis-tadadm-connect-to.md
 * "Measured on lane 2", TADADM's start-up in order). BUGS.md M80.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * TADADM is an XMSG task of its own (MON_TADADM_TASK), like XROUT: it reaches the kernel only through
 * the kernel's functions, never through a CPU or the MON 200B door. The TAD driver's ports belong to a
 * second task (MON_TAD_DRIVER_TASK): on lane 2 the driver is level-10 code of SINTRAN, not a program.
 *
 * The host hook: the host calls mon_tadadm_service_run on the thread that owns the SINTRAN state and
 * the XMSG kernel (sintranx: its kernel thread) whenever the kernel's event counter moved
 * (mon_xmsg_events) and after mon_xrout_serve. Nothing here waits, starts a thread or touches the host.
 *
 * Every case that was not measured stops: MON_TADADM_STOP with *why naming it.
 */
#ifndef MON_TADADM_SERVICE_H
#define MON_TADADM_SERVICE_H

#include <stdint.h>

#include "mon_login.h"
#include "mon_tad_driver.h"
#include "mon_tadadm.h"
#include "mon_xmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* TADADM's XMSG task (on lane 2 the RT program TADAD) and the TAD driver's. Task numbers are the
 * host's choice (mon_xmsg.h); these sit beside MON_XMSG_XROUT_TASK. */
#define MON_TADADM_TASK 0xFFFF0002u
#define MON_TAD_DRIVER_TASK 0xFFFF0003u

/* Where the start-up stands. */
enum {
    MON_TADADM_SVC_STOPPED = 0,
    MON_TADADM_SVC_WAIT_GNI = 1,  /* the XSGNI letter is with XROUT */
    MON_TADADM_SVC_WAIT_NAME = 2, /* the XSNAM letter is with XROUT */
    MON_TADADM_SVC_SERVING = 3    /* *TADADM named: connect letters and requests are served */
};

/* The host's part, called from mon_tadadm_service_run (never re-enter the service from it; act on the
 * event afterwards): event is a MON_TAD_EV_ value of mon_tad_driver.h. At MON_TAD_EV_ENTER the host gives
 * the session record the TAD's log-in runs in (made with mon_session_init) and a log-in record; the
 * service puts the session on the list as the TAD's terminal and starts the log-in. At
 * MON_TAD_EV_CHECK it checks the name and password (l->login) and calls mon_tadadm_service_login_done;
 * at MON_TAD_EV_INPUT the session reads the line from its console; at MON_TAD_EV_ESCAPE_PROGRAM it stops
 * the program and prints its prompt (mon_tadadm_service_prompt); at MON_TAD_EV_DISCONNECTED it ends the
 * session. Return 1, or 0 to stop (the service then stops by name). */
typedef int (*MonTadHostFn)(void *host, MonTadLink *l, int event, MonSession **session, MonLogIn **login);

typedef struct MonTadadmService {
    MonTadadm adm;
    MonXmsg *k;
    int phase;
    uint16_t port;     /* TADADM's port (11B on lane 2), named *TADADM */
    uint32_t magic;    /* its magic number (XFP2M) */
    uint16_t port2;    /* the second port the 28h record is sent to (14B on lane 2); 0 = not open */
    uint32_t magic2;
    MonTadHostFn host_fn; /* set by the host before START-TADADM */
    void *host;
    MonTadLink links[MON_TAD_LINKS]; /* the TAD driver's side of each bound TAD */
    /* TADADM's HOLD loop (mon_tadadm_service_tick): the counter at 111147B of segment 036, -20 at start;
     * the host time the current 3 s HOLD ends; whether the loop has started (the first tick). */
    int poll_counter;
    uint32_t hold_end_ms;
    bool poll_started;
    /* The FD walk: the links it takes (made at the rebuild, 115005B), the next one, whether a walk is
     * running, the host time the walk has reached, and the system whose acknowledgement of the last
     * FD (XFSND 121014B, XFWTF) is awaited (0: none). */
    uint8_t walk[MON_TAD_LINKS];
    uint32_t walk_len, walk_pos;
    bool walking;
    uint32_t step_ms;
    uint16_t fd_wait_system;
} MonTadadmService;

/** @brief START-TADADM: TADADM's start-up, in the measured order - XFPRV (A -1; nothing is kept, as
 *         in the MON 200B door), XFOPN, XFP2M, XFGET, the XSGNI letter `00 45 00 06 01 04 <system> 00 00`
 *         sent XFSND+XFSEC+XFROU. The rest (the answer, XSNAM *TADADM sent XFROU, its answer with
 *         XFRRH+XFWTF) is done by mon_tadadm_service_run after XROUT served the letters.
 *  @param s The service. @param k The running XMSG kernel of this system.
 *  @param why Set at MON_TADADM_STOP. @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_start(MonTadadmService *s, MonXmsg *k, const char **why);

/** @brief STOP-TADADM: running cleared; TADADM closes its port (XFCLS on port 11B, measured). On lane 2
 *         it then went on looping without ending; here nothing more is served. */
void mon_tadadm_service_stop(MonTadadmService *s);

/** @brief The host hook: everything queued for TADADM and the TAD driver's ports, one message at a
 *         time - XROUT's answers in the start-up, the routed connect letter (free/busy answer), the
 *         connect request (the TAD's port, XFP2M, XFM2P, the bind, the 28-byte answer, the driver's
 *         first letter 18h), the 28h record on the second port, and the partner's letters on each
 *         TAD's port (mon_tad_driver.h; the host hears of them through host_fn). Any other message
 *         stops by name.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_run(MonTadadmService *s, const char **why);

/** @brief The answer to MON_TAD_EV_CHECK. Right: mon_login_done (the driver sends CR LF, 7ECKM 01, "OK",
 *         7SYCN 0006, 7CESC 01: nd-lang docs/measurements/tad-driver-wire-2026-12-07.md section 3), then
 *         mon_tad_logged_in and, for a partner on this system, FCh from TADADM's second port, which the
 *         partner answers with the 28h record (tad-login-lane2-2026-12-07.md section 6 step 8). To a
 *         partner on another system no FCh was sent (tad-driver-wire section 5). A wrong password on a
 *         TAD: not measured on the wire, stops.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_login_done(MonTadadmService *s, MonTad *tad, bool right, const char **why);

/** @brief The host's prompt on the TAD: 7SYCN 000Ah, the prompt text, 7RFI (section 3 and 4).
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_prompt(MonTadadmService *s, MonTad *tad, const char *prompt, const char **why);

/** @brief After LOGOUT ran on the TAD's session (mon_command_logout sends the driver's letters of
 *         tad-driver-wire section 5): mon_tad_logged_out, then FDh to a partner on this system
 *         (tad-login-lane2 section 6 step 9; none was sent to a partner on another system).
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_logged_out(MonTadadmService *s, MonTad *tad, const char **why);

/** @brief TADADM's HOLD loop and its FD poll (nd-lang docs/measurements/tadadm-fd-step-lane2-2026-12-08.md;
 *         segment 036 S3TAD 114715B-115123B). TADADM HOLDs 3 s (MON 104B) again and again; each HOLD's end
 *         counts the counter at 111147B up from -20. When it reaches 0 the list of TADs is made again and the
 *         counter set to -20: with no TAD in the list the call HOLDs (20 HOLDs per round); with TADs in it the
 *         call returns past its HOLD into the walk, one FD (`00 00 00 02 FD 00`, a 6-byte buffer, XFSND
 *         121014B from TADADM's own port) per TAD, then HOLDs - 19 HOLDs per round, an FD every 57 s plus
 *         the sends' time (57.10-57.20 s on lane 2 to another system, whose acknowledgement the send waits
 *         for; 57.000 s to a partner on this system, nd-lang docs/measurements/tadadm-fd-local-lane2-2026-12-08.md).
 *         Every bound TAD is in the walk; the check at 110006B was not read (BUGS.md M79).
 *         The host calls this on the service's thread with any monotonic milliseconds, often enough (the
 *         loop runs on whole 3 s HOLDs); the first call after START-TADADM starts the first HOLD.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_tick(MonTadadmService *s, uint32_t now_ms, const char **why);

/** What the HOLD loop waits for next (mon_tadadm_service_wake). */
typedef enum {
    MON_TADADM_WAKE_NONE = 0,  /* not serving: no tick is needed */
    MON_TADADM_WAKE_AT = 1,    /* the next tick is due at *due_ms (a HOLD ends then, or the loop starts) */
    MON_TADADM_WAKE_ON_ACK = 2 /* the FD's XFSND (XFWTF) waits for the other system's acknowledgement:
                                * tick again when input has come on the link; no time is due */
} MonTadadmWake;

/** @brief When the host must call mon_tadadm_service_tick next, so that each HOLD ends at its own
 *         millisecond and not at the host's next poll (lane 2: the next FD 56.988-57.000 s after the
 *         previous FD's return, nd-lang docs/measurements/tadadm-fd-xfwtf-lane2-2026-12-08.md). Read it
 *         after each tick, on the service's thread.
 *  @param now_ms The host time now. @param due_ms Set at MON_TADADM_WAKE_AT: the host time the next tick
 *         is due (now_ms when it is due at once).
 *  @return A MonTadadmWake. */
int mon_tadadm_service_wake(const MonTadadmService *s, uint32_t now_ms, uint32_t *due_ms);

/** @brief @TADADM: the line of the TAD with this number (mon_tadadm_list_line), or the NOT POSSIBLE
 *         text's first line when TADADM is not running.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_list(const MonTadadmService *s, uint16_t lu, char *line, size_t max, const char **why);

#ifdef __cplusplus
}
#endif

#endif /* MON_TADADM_SERVICE_H */
