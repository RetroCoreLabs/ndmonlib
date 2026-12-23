/*
 * mon_password.h - the passwords of the users of USERS.JSON, and the user of a session.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * A user has two values (docs/users-json.md):
 *   "ndfs.password"  SINTRAN III's 16-bit word (bytes 18-19 of the user entry), 0 to 65535;
 *   "password"       "pbkdf2-sha256:<count>:<salt, 32 hex digits>:<hash, 64 hex digits>".
 * No word (or word 0) and no "password": the user has no password.
 *
 * Which thread: mon_password_read, _store, _clear and mon_session_set_user read the SINTRAN
 * root and are called on the thread that owns the SINTRAN state. mon_password_word, _make,
 * _check and _wipe use no record and may run on any thread; _make and _check are slow.
 *
 * A typed text is a C string without its CR. Every character counts, with bit 7 off and with
 * 141B to 175B taken as 101B to 135B, as LOGIN does (measured on lane 2, nd-lang
 * docs/measurements/log-in-out-2026-12-02.md section 2). The word and the hash are both of the
 * text folded that way, so a text that is right in one place is right in the other. The host's
 * text is to be ASCII: the bytes of UTF-8 would be cut to 7 bits one by one.
 */
#ifndef MON_PASSWORD_H
#define MON_PASSWORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mon_session.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MON_PASSWORD_WORD_KEY "ndfs.password"
#define MON_PASSWORD_HASH_KEY "password"

/** The longest typed text, in characters. SINTRAN III's own limit is not measured: 40 count. */
#define MON_PASSWORD_TEXT_MAX 255u
/** The PBKDF2 count of a new hash, and the largest one that is read. */
#define MON_PASSWORD_COUNT     600000u
#define MON_PASSWORD_COUNT_MAX 10000000u
/** "pbkdf2-sha256:10000000:" + 32 + ":" + 64 + NUL, rounded up. */
#define MON_PASSWORD_HASH_SIZE 128u

/** What the functions return: 0 and up is an answer, below 0 nothing was done. */
enum
{
    MON_PASSWORD_OK = 0,         /**< done; mon_password_check: the text is right */
    MON_PASSWORD_WRONG = 1,      /**< check: the text is not right */
    MON_PASSWORD_WORD_ONLY = 2,  /**< check: right by the word, there is no hash: the user is to
                                      choose a password before going on */
    MON_PASSWORD_WORD_DIFFERS = 3, /**< check: right by the hash, but the word is there and is
                                      not of this text: for the log, the log-in is good */
    MON_PASSWORD_NO_FILE = -1,   /**< there is no USERS.JSON in the SINTRAN root */
    MON_PASSWORD_BAD_FILE = -2,  /**< USERS.JSON is not valid JSON or has no "users" list */
    MON_PASSWORD_NO_USER = -3,   /**< USERS.JSON does not name the user */
    MON_PASSWORD_BAD_VALUE = -4, /**< a value has the wrong form; why names the key */
    MON_PASSWORD_CHANGED = -5,   /**< store: the values are not what the caller read */
    MON_PASSWORD_NOT_WRITTEN = -6, /**< USERS.JSON could not be written; it is as it was */
    MON_PASSWORD_TOO_LONG = -7,  /**< the text is longer than MON_PASSWORD_TEXT_MAX */
    MON_PASSWORD_WORD_ZERO = -8, /**< make: a text that is not empty has the word 0 (SINTRAN III
                                      takes that as no password) */
    MON_PASSWORD_NO_RANDOM = -9  /**< make: the host gave no random salt */
};

/** The two values of a user. All zero: no password. */
typedef struct MonPasswordValues
{
    bool     has_word;
    uint16_t word;
    bool     has_hash;
    char     hash[MON_PASSWORD_HASH_SIZE];
} MonPasswordValues;

/** @brief The text of a return value, for a log. Never holds a password.
 *  @param rc A MON_PASSWORD_ value. @return A constant text. */
const char *mon_password_text(int rc);

/** @brief SINTRAN III's word of a typed text. Any thread.
 *  @param text The text; NULL is the empty text. @return The word; 0 for the empty text. */
uint16_t mon_password_word(const char *text);

/** @brief Whether the values mean "no password" (no hash, and no word or word 0). Any thread.
 *  @param v The values. @return true when the user has no password. */
bool mon_password_is_none(const MonPasswordValues *v);

/** @brief A user's two values, copied out of USERS.JSON. SINTRAN thread.
 *  @param user The user name, case does not count.
 *  @param out Receives the values; all zero unless MON_PASSWORD_OK. A key that is not there is
 *             "none"; a key of the wrong form is MON_PASSWORD_BAD_VALUE.
 *  @param why Receives the reason when below 0; may be NULL.
 *  @param why_max Its size.
 *  @return MON_PASSWORD_OK, _NO_FILE, _BAD_FILE, _NO_USER or _BAD_VALUE. */
int mon_password_read(const char *user, MonPasswordValues *out, char *why, size_t why_max);

/** @brief Both values of a new password, with a new salt. Slow; any thread.
 *  @param text The text; the empty text gives "no password".
 *  @param out Receives the values; all zero unless MON_PASSWORD_OK.
 *  @return MON_PASSWORD_OK, _TOO_LONG, _WORD_ZERO or _NO_RANDOM. */
int mon_password_make(const char *text, MonPasswordValues *out);

/** @brief Whether a typed text is the password. Slow when there is a hash; any thread.
 *         The hash decides when there is one, else the word; with no password only the empty
 *         text is right.
 *  @param text The typed text.
 *  @param v The values mon_password_read gave.
 *  @return MON_PASSWORD_OK, _WRONG, _WORD_ONLY, _WORD_DIFFERS, _TOO_LONG or _BAD_VALUE. */
int mon_password_check(const char *text, const MonPasswordValues *v);

/** @brief Stores both values in one write, only if the user's values are still `was`. Every
 *         other key is kept. SINTRAN thread.
 *  @param user The user name.
 *  @param was What mon_password_read gave.
 *  @param now What mon_password_make gave (both values, or neither: both keys taken out).
 *  @param why Receives the reason when below 0; may be NULL.
 *  @param why_max Its size.
 *  @return MON_PASSWORD_OK, _CHANGED, _NOT_WRITTEN, _BAD_VALUE, or as mon_password_read. */
int mon_password_store(const char *user, const MonPasswordValues *was,
                       const MonPasswordValues *now, char *why, size_t why_max);

/** @brief Takes both values out, as mon_password_store with no password. SINTRAN thread.
 *  @param user The user name.
 *  @param was What mon_password_read gave.
 *  @param why Receives the reason when below 0; may be NULL.
 *  @param why_max Its size.
 *  @return As mon_password_store. */
int mon_password_clear(const char *user, const MonPasswordValues *was, char *why, size_t why_max);

/** @brief Overwrites a text or values in a way the compiler keeps. Any thread.
 *  @param p The memory. @param size Its bytes. */
void mon_password_wipe(void *p, size_t size);

/** @brief Checks that USERS.JSON names the user and makes it the user of the session, in
 *         capitals, logged in. Checks no password. A log-in of the user entry: the enter count
 *         goes up by 1 and the last-entered time is written (mon_config_user_entered); NULL, or
 *         another user, gives the count of the user this session counted back. SINTRAN thread.
 *  @param s The session; NULL is the console session.
 *  @param user The user name, case does not count. NULL: nobody (after a log-out); the user is then
 *              the empty text and the session is not logged in. Always MON_PASSWORD_OK.
 *  @return MON_PASSWORD_OK, or _NO_FILE, _BAD_FILE, _NO_USER and the session is as it was. */
int mon_session_set_user(MonSession *s, const char *user);

/** @brief As mon_session_set_user, for 241B NewUser: the terminal's enter moves from the user it is on
 *         to `user` (that user's enter count +1 and its last-entered time written, the other's -1);
 *         with no enter counted (an RT program) nothing moves (lane B, probes ENTA and ENTB on lane 2,
 *         2026-12-23).
 *  @param s The session; NULL is the console session. @param user The user name, or NULL.
 *  @return As mon_session_set_user. */
int mon_session_switch_user(MonSession *s, const char *user);

/** @brief As mon_session_switch_user, for 242B OldUser: the enter moves back to `user` and that user's
 *         last-entered time is left as it was (probe ENTA on lane 2, 2026-12-23).
 *  @param s The session; NULL is the console session. @param user The user name.
 *  @return As mon_session_set_user. */
int mon_session_back_user(MonSession *s, const char *user);

#ifdef __cplusplus
}
#endif

#endif /* MON_PASSWORD_H */
