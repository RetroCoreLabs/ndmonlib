/*
 * mon_login.h - the log-in of one terminal, byte by byte, as SINTRAN III VSX/500 L did it on lane 2
 * (nd-lang docs/measurements/log-in-out-2026-12-02.md section 1).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * All calls on the thread that owns the SINTRAN state; none waits. The text goes to the session's
 * console. The host: ESCAPE on a free terminal -> mon_login_begin; each byte -> mon_login_byte;
 * at MON_LOGIN_CHECK it reads the user's values (mon_password_read), runs mon_password_check on any
 * thread, and calls mon_login_done - for a wrong one after mon_login_delay_ms. Bytes typed until then
 * are the host's to hold. mon_login_tick every 15 s, also while the host checks.
 */
#ifndef MON_LOGIN_H
#define MON_LOGIN_H

#include <stdbool.h>
#include <stdint.h>

#include "mon_password.h"
#include "mon_session.h"

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    MON_LOGIN_MORE = 0,    /**< go on */
    MON_LOGIN_CHECK = 1,   /**< name and password are there: check, then mon_login_done */
    MON_LOGIN_IN = 2,      /**< logged in: the host prints its "@" */
    MON_LOGIN_ABORTED = 3  /**< nobody logged in for 8 ticks: the terminal is free again */
};

/** The log-in on its way. user and password: what to check at MON_LOGIN_CHECK. */
typedef struct MonLogIn
{
    MonSession *session;
    uint8_t state; /* ndmonlib's */
    uint8_t ticks;
    size_t user_len;
    size_t password_len;
    char user[MON_PASSWORD_TEXT_MAX + 1u];     /**< the name as typed; nothing is folded */
    char password[MON_PASSWORD_TEXT_MAX + 2u]; /**< one longer than the longest, so the check says
                                                    so; a NUL typed counts as nothing (inference) */
} MonLogIn;

/** @brief ESCAPE on a free terminal: the header and "ENTER ". Also after a LOGOUT on the same session.
 *         While the system is unavailable (MonSystem.unavailable) a terminal other than 1 gets "SYSTEM UNAVAILABLE"
 *         and the SET-UNAVAILABLE text instead; each ESCAPE then gets it again and the next mon_login_tick answers
 *         MON_LOGIN_ABORTED with nothing printed (the terminal is free).
 *  @param l The log-in. @param session Its session. */
void mon_login_begin(MonLogIn *l, MonSession *session);

/** @brief The date line and the version line (" SINTRAN III - VSX/500 L" CR LF) on the session's console, the
 *         bytes mon_login_begin prints after its first CR LF; for a host that prints them at boot.
 *  @param session The session whose console gets them. */
void mon_login_print_header(MonSession *session);

/** @brief One typed byte: echo, name editing (ctrl-A and DEL take a character back, ctrl-Q the line),
 *         CR, ESCAPE. The password is not echoed and not edited.
 *  @param l The log-in. @param ch The byte. @return MON_LOGIN_MORE or MON_LOGIN_CHECK. */
int mon_login_byte(MonLogIn *l, uint8_t ch);

/** @brief What the failed attempt waits before its answer: n-1 seconds for the n-th since a log-in.
 *  @param l The log-in. @return Milliseconds, to wait before mon_login_done with false. */
uint32_t mon_login_delay_ms(const MonLogIn *l);

/** @brief The answer. Right: the user is set (mon_session_set_user), CR LF "OK" CR LF. Wrong, or no
 *         such user: CR LF, an empty line, "ENTER ". Wipes the password.
 *  @param l The log-in. @param right The check said so.
 *  @return MON_LOGIN_IN or MON_LOGIN_MORE. */
int mon_login_done(MonLogIn *l, bool right);

/** @brief The 15 s tick: two BELs; at the eighth since the begin or a wrong attempt the ABORTED text,
 *         the date line and --EXIT--.
 *  @param l The log-in. @return MON_LOGIN_MORE or MON_LOGIN_ABORTED. */
int mon_login_tick(MonLogIn *l);

#ifdef __cplusplus
}
#endif

#endif /* MON_LOGIN_H */
