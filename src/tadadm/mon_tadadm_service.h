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

typedef struct MonTadadmService {
    MonTadadm adm;
    MonXmsg *k;
    int phase;
    uint16_t port;     /* TADADM's port (11B on lane 2), named *TADADM */
    uint32_t magic;    /* its magic number (XFP2M) */
    uint16_t port2;    /* the second port the 28h record is sent to (14B on lane 2); 0 = not open */
    uint32_t magic2;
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
 *         first letter 18h), the 28h record on the second port, and DISCONN on a TAD's port. Any
 *         other message stops by name and is left with its holder.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_run(MonTadadmService *s, const char **why);

/** @brief ESCAPE typed on a bound TAD (the partner's type 08h letter is not built, M80: the host
 *         calls this). mon_tad_escape; for MON_TAD_ENTER the session is put on the list as the TAD's
 *         terminal (mon_session_add), the log-in starts (mon_login_begin: the header and ENTER into
 *         the session's console) and TADADM sends the partner FDh (section 5). For a partner on another
 *         system FDh stops by name (XFSND 121014B to another system: not measured).
 *  @param session The session the TAD's log-in runs in (a record the host made, mon_session_init).
 *  @param login The log-in record. @return MON_TAD_ENTER, MON_TAD_UNAVAILABLE or MON_TAD_STOP. */
int mon_tadadm_service_escape(MonTadadmService *s, MonTad *tad, MonSession *session, MonLogIn *login,
                              const char **why);

/** @brief The log-in on the TAD went through (MON_LOGIN_IN): mon_tad_logged_in, then FCh to the partner
 *         from TADADM's second port, which the partner answers with the 28h record (section 6 step 8).
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_logged_in(MonTadadmService *s, MonTad *tad, const char **why);

/** @brief LOGOUT on the TAD: mon_tad_logged_out, then FDh to the partner (section 6 step 9).
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_logged_out(MonTadadmService *s, MonTad *tad, const char **why);

/** @brief @TADADM: the line of the TAD with this number (mon_tadadm_list_line), or the NOT POSSIBLE
 *         text's first line when TADADM is not running.
 *  @return MON_TADADM_OK or MON_TADADM_STOP. */
int mon_tadadm_service_list(const MonTadadmService *s, uint16_t lu, char *line, size_t max, const char **why);

#ifdef __cplusplus
}
#endif

#endif /* MON_TADADM_SERVICE_H */
