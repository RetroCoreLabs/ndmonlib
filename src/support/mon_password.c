/*
 * mon_password.c - the passwords of USERS.JSON, and the user of a session (mon_password.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_password.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <errno.h>
#include <sys/random.h>
#include <unistd.h>
#endif

#include "cJSON.h"
#include "mon_auth_hash.h"
#include "mon_users.h"

#define SCHEME    "pbkdf2-sha256:"
#define SALT_SIZE 16u

const char *mon_password_text(int rc)
{
    switch (rc)
    {
    case MON_PASSWORD_OK:
        return "right";
    case MON_PASSWORD_WRONG:
        return "wrong";
    case MON_PASSWORD_WORD_ONLY:
        return "right by the SINTRAN word, there is no hash";
    case MON_PASSWORD_WORD_DIFFERS:
        return "right by the hash, the SINTRAN word is of another text";
    case MON_PASSWORD_NO_FILE:
        return "there is no USERS.JSON";
    case MON_PASSWORD_BAD_FILE:
        return "USERS.JSON is not valid JSON or has no users list";
    case MON_PASSWORD_NO_USER:
        return "USERS.JSON does not name the user";
    case MON_PASSWORD_BAD_VALUE:
        return "a password value has the wrong form";
    case MON_PASSWORD_CHANGED:
        return "the password values are not what was read";
    case MON_PASSWORD_NOT_WRITTEN:
        return "USERS.JSON could not be written";
    case MON_PASSWORD_TOO_LONG:
        return "the text is too long";
    case MON_PASSWORD_WORD_ZERO:
        return "the SINTRAN word of the text is 0";
    case MON_PASSWORD_NO_RANDOM:
        return "the host gave no random salt";
    default:
        return "unknown";
    }
}

/* One character as LOGIN takes it: bit 7 off, 141B to 175B to 101B to 135B (lane 2; a grave
 * accent 140B, 176B and 177B are not folded). */
static uint8_t fold(char c)
{
    uint8_t b = (uint8_t)((unsigned char)c & 0x7Fu);
    if (b >= 0x61u && b <= 0x7Du)
    {
        b = (uint8_t)(b - 0x20u);
    }
    return b;
}

uint16_t mon_password_word(const char *text)
{
    uint16_t acc = 0;
    for (size_t i = 0; text != NULL && text[i] != '\0'; i++)
    {
        acc = (uint16_t)(((uint32_t)acc << 3u) | ((uint32_t)acc >> 13u));
        acc = (uint16_t)(acc + fold(text[i]));
    }
    return acc;
}

bool mon_password_is_none(const MonPasswordValues *v)
{
    return v == NULL || (!v->has_hash && (!v->has_word || v->word == 0u));
}

void mon_password_wipe(void *p, size_t size)
{
    mon_auth_wipe(p, size);
}

/* Fills buf with random bytes of the host. 0, or -1. */
static int host_random(uint8_t *buf, size_t size)
{
#if defined(_WIN32)
    return BCryptGenRandom(NULL, buf, (ULONG)size, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0 ? 0 : -1;
#elif defined(__linux__)
    ssize_t n;
    do
    {
        n = getrandom(buf, size, 0); /* up to 256 bytes come whole */
    } while (n < 0 && errno == EINTR);
    return (n == (ssize_t)size) ? 0 : -1;
#else
    return getentropy(buf, size);
#endif
}

/* The text folded into buf (no NUL). 0, or -1 when it does not fit. */
static int fold_text(const char *text, uint8_t buf[MON_PASSWORD_TEXT_MAX], size_t *len)
{
    size_t n = 0;
    for (; text != NULL && text[n] != '\0'; n++)
    {
        if (n >= MON_PASSWORD_TEXT_MAX)
        {
            return -1;
        }
        buf[n] = fold(text[n]);
    }
    *len = n;
    return 0;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

/* 2 * n hex digits at p into out. 0, or -1. A NUL is no digit, so p may be shorter. */
static int read_hex(const char *p, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        int hi = hex_value(p[2u * i]);
        int lo = (hi < 0) ? -1 : hex_value(p[(2u * i) + 1u]);
        if (lo < 0)
        {
            return -1;
        }
        out[i] = (uint8_t)((hi * 16) + lo);
    }
    return 0;
}

/* The parts of a "password" value. 0, or -1 when the form is wrong. */
static int parse_hash(const char *p, uint32_t *count, uint8_t salt[SALT_SIZE],
                      uint8_t hash[MON_AUTH_SHA256_SIZE])
{
    uint32_t n = 0;
    size_t digits = 0;

    if (strncmp(p, SCHEME, strlen(SCHEME)) != 0)
    {
        return -1;
    }
    p += strlen(SCHEME);
    while (*p >= '0' && *p <= '9' && n <= MON_PASSWORD_COUNT_MAX)
    {
        n = (n * 10u) + (uint32_t)(*p - '0');
        p++;
        digits++;
    }
    if (digits == 0u || n == 0u || n > MON_PASSWORD_COUNT_MAX || *p != ':')
    {
        return -1;
    }
    p++;
    if (read_hex(p, salt, SALT_SIZE) != 0 || p[2u * SALT_SIZE] != ':')
    {
        return -1;
    }
    p += (2u * SALT_SIZE) + 1u;
    if (read_hex(p, hash, MON_AUTH_SHA256_SIZE) != 0 || p[2u * MON_AUTH_SHA256_SIZE] != '\0')
    {
        return -1;
    }
    *count = n;
    return 0;
}

/* Whether a "password" value has the right form. */
static bool hash_is_good(const char *p)
{
    uint32_t count;
    uint8_t salt[SALT_SIZE];
    uint8_t hash[MON_AUTH_SHA256_SIZE];
    return strlen(p) < MON_PASSWORD_HASH_SIZE && parse_hash(p, &count, salt, hash) == 0;
}

static void put_hex(char *out, const uint8_t *p, size_t n)
{
    static const char k_digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++)
    {
        out[2u * i] = k_digits[p[i] >> 4u];
        out[(2u * i) + 1u] = k_digits[p[i] & 0x0Fu];
    }
    out[2u * n] = '\0';
}

int mon_password_make(const char *text, MonPasswordValues *out)
{
    uint8_t folded[MON_PASSWORD_TEXT_MAX];
    uint8_t salt[SALT_SIZE];
    uint8_t hash[MON_AUTH_SHA256_SIZE];
    char salt_hex[(2u * SALT_SIZE) + 1u];
    char hash_hex[(2u * MON_AUTH_SHA256_SIZE) + 1u];
    size_t len = 0;
    int rc = MON_PASSWORD_OK;

    memset(out, 0, sizeof *out);
    if (fold_text(text, folded, &len) != 0)
    {
        rc = MON_PASSWORD_TOO_LONG;
    }
    else if (len > 0u && mon_password_word(text) == 0u)
    {
        rc = MON_PASSWORD_WORD_ZERO;
    }
    else if (len > 0u && host_random(salt, sizeof salt) != 0)
    {
        rc = MON_PASSWORD_NO_RANDOM;
    }
    else if (len > 0u)
    {
        /* The arguments are good by construction, so it cannot fail. */
        (void)mon_auth_pbkdf2_sha256(folded, len, salt, sizeof salt, MON_PASSWORD_COUNT, hash,
                                     sizeof hash);
        put_hex(salt_hex, salt, sizeof salt);
        put_hex(hash_hex, hash, sizeof hash);
        out->has_word = true;
        out->word = mon_password_word(text);
        out->has_hash = true;
        (void)snprintf(out->hash, sizeof out->hash, SCHEME "%u:%s:%s",
                       (unsigned)MON_PASSWORD_COUNT, salt_hex, hash_hex); /* fits: 120 */
    }
    mon_auth_wipe(folded, sizeof folded);
    return rc;
}

int mon_password_check(const char *text, const MonPasswordValues *v)
{
    uint8_t folded[MON_PASSWORD_TEXT_MAX];
    uint8_t salt[SALT_SIZE];
    uint8_t want[MON_AUTH_SHA256_SIZE];
    uint8_t got[MON_AUTH_SHA256_SIZE];
    uint32_t count = 0;
    size_t len = 0;
    int rc = MON_PASSWORD_WRONG;

    if (fold_text(text, folded, &len) != 0)
    {
        rc = MON_PASSWORD_TOO_LONG;
    }
    else if (mon_password_is_none(v))
    {
        rc = (len == 0u) ? MON_PASSWORD_OK : MON_PASSWORD_WRONG;
    }
    else if (!v->has_hash)
    {
        rc = (mon_password_word(text) == v->word) ? MON_PASSWORD_WORD_ONLY : MON_PASSWORD_WRONG;
    }
    else if (!hash_is_good(v->hash) || parse_hash(v->hash, &count, salt, want) != 0)
    {
        rc = MON_PASSWORD_BAD_VALUE;
    }
    else if (mon_auth_pbkdf2_sha256(folded, len, salt, sizeof salt, count, got, sizeof got) == 0 &&
             mon_auth_equal_ct(want, got, sizeof got))
    {
        rc = (v->has_word && mon_password_word(text) != v->word) ? MON_PASSWORD_WORD_DIFFERS
                                                                 : MON_PASSWORD_OK;
    }
    mon_auth_wipe(folded, sizeof folded);
    return rc;
}

/* Writes the reason of rc, with the key when there is one. Gives rc back. */
static int fail(int rc, const char *user, const char *key, char *why, size_t why_max)
{
    if (why != NULL && why_max > 0u)
    {
        (void)snprintf(why, why_max, "%s%s%s (user %s)", mon_password_text(rc),
                       (key != NULL) ? ": " : "", (key != NULL) ? key : "",
                       (user != NULL) ? user : ""); /* a cut reason is still a reason */
    }
    return rc;
}

/* USERS.JSON and the entry of the user. On MON_PASSWORD_OK *root is the caller's to delete. */
static int open_entry(const char *user, cJSON **root, cJSON **entry)
{
    int missing = 0;
    int rc = MON_PASSWORD_OK;

    *entry = NULL;
    *root = mon_users_load(&missing);
    if (*root == NULL)
    {
        return missing ? MON_PASSWORD_NO_FILE : MON_PASSWORD_BAD_FILE;
    }
    if (!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(*root, "users")))
    {
        rc = MON_PASSWORD_BAD_FILE;
    }
    else
    {
        *entry = (user != NULL && user[0] != '\0') ? mon_users_find(*root, user) : NULL;
        rc = (*entry != NULL) ? MON_PASSWORD_OK : MON_PASSWORD_NO_USER;
    }
    if (rc != MON_PASSWORD_OK)
    {
        cJSON_Delete(*root);
        *root = NULL;
    }
    return rc;
}

/* The values of an entry. MON_PASSWORD_OK, or _BAD_VALUE with the key. */
static int entry_values(const cJSON *entry, MonPasswordValues *out, const char **key)
{
    const cJSON *word = cJSON_GetObjectItemCaseSensitive(entry, MON_PASSWORD_WORD_KEY);
    const cJSON *hash = cJSON_GetObjectItemCaseSensitive(entry, MON_PASSWORD_HASH_KEY);

    memset(out, 0, sizeof *out);
    if (word != NULL)
    {
        double d = cJSON_IsNumber(word) ? word->valuedouble : -1.0;
        if (!(d >= 0.0 && d <= 65535.0) || d != (double)(uint16_t)d)
        {
            *key = MON_PASSWORD_WORD_KEY;
            return MON_PASSWORD_BAD_VALUE;
        }
        out->has_word = true;
        out->word = (uint16_t)d;
    }
    if (hash != NULL)
    {
        if (!cJSON_IsString(hash) || !hash_is_good(hash->valuestring))
        {
            memset(out, 0, sizeof *out);
            *key = MON_PASSWORD_HASH_KEY;
            return MON_PASSWORD_BAD_VALUE;
        }
        out->has_hash = true;
        (void)snprintf(out->hash, sizeof out->hash, "%s", hash->valuestring); /* fits: checked */
    }
    return MON_PASSWORD_OK;
}

int mon_password_read(const char *user, MonPasswordValues *out, char *why, size_t why_max)
{
    cJSON *root;
    cJSON *entry;
    const char *key = NULL;
    int rc;

    memset(out, 0, sizeof *out);
    rc = open_entry(user, &root, &entry);
    if (rc == MON_PASSWORD_OK)
    {
        rc = entry_values(entry, out, &key);
        cJSON_Delete(root);
    }
    return (rc == MON_PASSWORD_OK) ? rc : fail(rc, user, key, why, why_max);
}

/* Sets key to item (the entry's from then on), or takes it out with item NULL. 1 when done. */
static int set_key(cJSON *entry, const char *key, cJSON *item)
{
    cJSON_DeleteItemFromObjectCaseSensitive(entry, key);
    return item == NULL || cJSON_AddItemToObject(entry, key, item);
}

/* Puts both values of v, or none, into the entry. 1 when done. */
static int put_values(cJSON *entry, const MonPasswordValues *v)
{
    cJSON *word = NULL;
    cJSON *hash = NULL;
    if (v->has_hash)
    {
        word = cJSON_CreateNumber((double)v->word);
        hash = cJSON_CreateString(v->hash);
        if (word == NULL || hash == NULL)
        {
            cJSON_Delete(word);
            cJSON_Delete(hash);
            return 0;
        }
    }
    if (!set_key(entry, MON_PASSWORD_WORD_KEY, word))
    {
        cJSON_Delete(word);
        cJSON_Delete(hash);
        return 0;
    }
    if (!set_key(entry, MON_PASSWORD_HASH_KEY, hash))
    {
        cJSON_Delete(hash);
        return 0;
    }
    return 1;
}

static bool same_values(const MonPasswordValues *a, const MonPasswordValues *b)
{
    return a->has_word == b->has_word && (!a->has_word || a->word == b->word) &&
           a->has_hash == b->has_hash && (!a->has_hash || strcmp(a->hash, b->hash) == 0);
}

int mon_password_store(const char *user, const MonPasswordValues *was,
                       const MonPasswordValues *now, char *why, size_t why_max)
{
    MonPasswordValues held;
    cJSON *root;
    cJSON *entry;
    const char *key = NULL;
    int rc;

    /* Both values or neither: one without the other is never written here. */
    if (now->has_hash != now->has_word || (now->has_hash && now->word == 0u) ||
        (now->has_hash && !hash_is_good(now->hash)))
    {
        return fail(MON_PASSWORD_BAD_VALUE, user, NULL, why, why_max);
    }
    rc = open_entry(user, &root, &entry);
    if (rc != MON_PASSWORD_OK)
    {
        return fail(rc, user, NULL, why, why_max);
    }
    rc = entry_values(entry, &held, &key);
    if (rc == MON_PASSWORD_OK && !same_values(&held, was))
    {
        rc = MON_PASSWORD_CHANGED;
    }
    if (rc == MON_PASSWORD_OK && (!put_values(entry, now) || !mon_users_save(root)))
    {
        rc = MON_PASSWORD_NOT_WRITTEN;
    }
    cJSON_Delete(root);
    return (rc == MON_PASSWORD_OK) ? rc : fail(rc, user, key, why, why_max);
}

int mon_password_clear(const char *user, const MonPasswordValues *was, char *why, size_t why_max)
{
    MonPasswordValues none;
    memset(&none, 0, sizeof none);
    return mon_password_store(user, was, &none, why, why_max);
}

/* The log-in count of the user entry: the user this session's log-in counted gives it back
 * (nd-lang docs/measurements/user-entry-enter-count-2026-12-07.md). */
static void entered_off(MonSession *s)
{
    if (s->entered_user[0] != '\0')
    {
        (void)mon_config_user_entered(s->entered_user, -1);
        s->entered_user[0] = '\0';
    }
}

static int set_user(MonSession *s, const char *user, bool enter, bool back)
{
    cJSON *root;
    cJSON *entry;
    size_t i;
    int rc;

    if (s == NULL)
    {
        s = &mon_system()->console;
    }
    if (user == NULL)
    {
        if (enter)
        {
            entered_off(s);
            if (s->logged_in && mon_session_rt(s) != NULL)
            {
                mon_slicer_log_out(mon_session_rt(s)); /* PASSIVE, the priority stays (mon_slicer.h) */
            }
        }
        s->user[0] = '\0';
        s->logged_in = false;
        return MON_PASSWORD_OK;
    }
    rc = open_entry(user, &root, &entry);
    if (rc != MON_PASSWORD_OK)
    {
        return rc;
    }
    cJSON_Delete(root);
    if (enter)
    {
        entered_off(s);
        (void)mon_config_user_entered(user, 1);
        (void)snprintf(s->entered_user, sizeof s->entered_user, "%s", user);
    }
    else if (s->entered_user[0] != '\0')
    {
        /* 241B NewUser moves the terminal's enter from the user before to the new one and writes its time; 242B
         * OldUser (mon_session_back_user) moves it back and leaves the time. LOGOUT then takes it off the user it
         * is on (lane B, nd-lang probes ENTA and ENTB on lane 2, 2026-12-23, the pack's byte 1 and bytes 24-27 read
         * from outside). A second 241B before a 242B was not measured: it moves the enter again here, NOT
         * VALIDATED. A session with no log-in counted (an RT program) moves nothing. */
        entered_off(s);
        (void)mon_config_user_entered(user, back ? 2 : 1);
        (void)snprintf(s->entered_user, sizeof s->entered_user, "%s", user);
    }
    /* Fits: mon_users_find finds no name of MON_USER_NAME_MAX characters or more. */
    for (i = 0; user[i] != '\0' && i < sizeof s->user - 1u; i++)
    {
        s->user[i] = user[i];
        if (user[i] >= 'a' && user[i] <= 'z')
        {
            s->user[i] = (char)(user[i] - 'a' + 'A');
        }
    }
    s->user[i] = '\0';
    s->logged_in = true;
    s->log_in_failures = 0;
    /* A log-in leaves the start-register block as it is: the first program after it starts with what
     * the terminal's last program left there (lane 2, SINTRAN III VSX/500 L: TAILT after a log-out and
     * a log-in started with X 002000 of the MON 0 before; with the DAP debugger, neither ESCQE 042300B
     * nor MENTR 017045B ran during the log-in; nd-lang docs/measurements/lane-c-round6-2026-12-14.md
     * section 1). After a boot the block holds what the pack held (the terminal's S3CP data page). */
    if (enter)
    {
        MonRtDescription *rt = mon_session_rt(s);
        if (rt != NULL)
        {
            mon_slicer_log_in(rt); /* into RTSLI's list, escape wanted, started (mon_slicer.h) */
        }
    }
    /* TIME-USED counts from the log-in: the CPU of each machine and the time logged on. A switch of
     * user (MON 241B NewUser, mon_session_switch_user) keeps both running: nd-lang probe MUE6 on lane 2
     * (XCOM's ^ENTER, MON 242B then 241B) gave CPU 3 and logged on 16 before the switch, 3 and 17 after
     * (docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.10). */
    if (enter || !s->clock_started)
    {
        memset(s->cpu_instructions, 0, sizeof s->cpu_instructions);
        memset(s->cpu_used, 0, sizeof s->cpu_used);
        clock_gettime(CLOCK_MONOTONIC, &s->clock_start);
        s->clock_started = true;
    }
    return MON_PASSWORD_OK;
}

int mon_session_set_user(MonSession *s, const char *user)
{
    return set_user(s, user, true, false);
}

int mon_session_switch_user(MonSession *s, const char *user)
{
    return set_user(s, user, false, false);
}

int mon_session_back_user(MonSession *s, const char *user)
{
    return set_user(s, user, false, true);
}
