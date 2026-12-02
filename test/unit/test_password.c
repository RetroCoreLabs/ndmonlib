/*
 * test_password.c - the passwords of USERS.JSON (mon_password.h): the copied hash code, the
 * SINTRAN word, reading, making, checking and storing the two values, the mode of the file,
 * and the user of a session.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The hash vectors are those of libxmsg extras/tests/test_auth.c (FIPS 180-2, RFC 4231, and
 * values computed with Python hashlib). The words are those of nd-lang docs/measurements/
 * log-in-out-2026-12-02.md section 2, read from a lane-2 pack, and of the COSMOS wire
 * (ORANGE). Every password here is made up for a test.
 */
#include "mon_password.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mon_auth_hash.h"
#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_path.h"

static int s_failed = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
    {
        s_failed++;
    }
}

static char s_root[64];
static char s_path[128];
static char s_tmp[160];

static void check_bytes(const uint8_t *p, size_t n, const char *hex, const char *what)
{
    char text[129];
    for (size_t i = 0; i < n && i < 64u; i++)
    {
        (void)snprintf(text + (2u * i), 3, "%02x", p[i]);
    }
    check(strcmp(text, hex) == 0, what);
}

static void hash_code(void)
{
    static const char k_448[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const char k_msg6[] = "Test Using Larger Than Block-Size Key - Hash Key First";
    static const char k_pw[] = "passwordPASSWORDpassword";
    static const char k_salt[] = "saltSALTsaltSALTsaltSALTsaltSALTsalt";
    uint8_t d[40];
    uint8_t key[131];
    uint8_t other[32];
    MonAuthSha256 s;

    mon_auth_sha256((const uint8_t *)"abc", 3, d);
    check_bytes(d, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "SHA-256 of abc");
    mon_auth_sha256(NULL, 0, d);
    check_bytes(d, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                "SHA-256 of nothing");
    mon_auth_sha256((const uint8_t *)k_448, strlen(k_448), d);
    check_bytes(d, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
                "SHA-256 of 448 bits");
    mon_auth_sha256_init(&s);
    for (size_t i = 0; i < strlen(k_448); i++)
    {
        mon_auth_sha256_update(&s, (const uint8_t *)k_448 + i, 1);
    }
    mon_auth_sha256_final(&s, d);
    check_bytes(d, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
                "SHA-256, a byte at a time");
    memset(key, 0x0B, 20);
    mon_auth_hmac_sha256(key, 20, (const uint8_t *)"Hi There", 8, d);
    check_bytes(d, 32, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
                "HMAC RFC 4231 case 1");
    mon_auth_hmac_sha256((const uint8_t *)"Jefe", 4,
                         (const uint8_t *)"what do ya want for nothing?", 28, d);
    check_bytes(d, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
                "HMAC RFC 4231 case 2");
    memset(key, 0xAA, sizeof key);
    mon_auth_hmac_sha256(key, sizeof key, (const uint8_t *)k_msg6, strlen(k_msg6), d);
    check_bytes(d, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54",
                "HMAC RFC 4231 case 6");
    check(mon_auth_pbkdf2_sha256((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 1, d,
                                 32) == 0,
          "PBKDF2 runs");
    check_bytes(d, 32, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b",
                "PBKDF2, count 1");
    (void)mon_auth_pbkdf2_sha256((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 4096,
                                 d, 32); /* the bytes are checked */
    check_bytes(d, 32, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a",
                "PBKDF2, count 4096");
    (void)mon_auth_pbkdf2_sha256((const uint8_t *)k_pw, strlen(k_pw), (const uint8_t *)k_salt,
                                 strlen(k_salt), 4096, d, 40); /* the bytes are checked */
    check_bytes(d, 40,
                "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1c635518c7dac47e9",
                "PBKDF2, two blocks");
    check(mon_auth_pbkdf2_sha256(NULL, 0, (const uint8_t *)"s", 1, 0, d, 32) == -1 &&
              mon_auth_pbkdf2_sha256(NULL, 0, (const uint8_t *)"s", 1, 1, d, 65) == -1,
          "PBKDF2 refuses count 0 and a length over 64");
    memset(key, 0x5A, 32);
    memcpy(other, key, 32);
    check(mon_auth_equal_ct(key, other, 32), "compare: equal");
    other[31] ^= 0x80u;
    check(!mon_auth_equal_ct(key, other, 32) && mon_auth_equal_ct(key, other, 31),
          "compare: the last byte");
    other[0] ^= 0x01u;
    check(!mon_auth_equal_ct(key, other, 1) && !mon_auth_equal_ct(NULL, other, 1),
          "compare: the first byte, NULL");
    mon_auth_wipe(key, sizeof key);
    check((key[0] | key[130]) == 0, "wipe");
}

static void word(void)
{
    typedef struct
    {
        const char *text;
        uint16_t word;
    } Vector;
    static const Vector k_vectors[] = {
        {"", 0u},
        {"A", 0000101u},
        {"AB", 0001112u},
        {"abc", 0011223u},
        {"ABC", 0011223u},
        {"AF", 0001116u},
        {"B:", 0001112u},           /* another text, the word of AB */
        {"1", 0000061u},
        {"A\311", 0001121u},        /* bit 7 does not count: AI */
        {"A\001B", 0010212u},
        {"\002\003", 0000023u},
        {"xyzzy", 0045657u},
        {"XYZZY", 0045657u},
        {"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABCD", 0012630u},
        {"ORANGE", 0x382Au},        /* on the COSMOS wire */
        {"secret", 0x6D2Au},
    };
    for (size_t i = 0; i < sizeof k_vectors / sizeof k_vectors[0]; i++)
    {
        char what[96];
        (void)snprintf(what, sizeof what, "word %zu is %06o", i, (unsigned)k_vectors[i].word);
        check(mon_password_word(k_vectors[i].text) == k_vectors[i].word, what);
    }
    check(mon_password_word("A{|}") == mon_password_word("A[\\]"), "173B to 175B are folded");
    check(mon_password_word("A`") != mon_password_word("A@") &&
              mon_password_word("A~") != mon_password_word("A^") &&
              mon_password_word("A\177") != mon_password_word("A_"),
          "140B, 176B and 177B are not folded");
    check(mon_password_word("A B") != mon_password_word("A") &&
              mon_password_word(" AB") != mon_password_word("AB"),
          "spaces count");
    check(mon_password_word(NULL) == 0u, "NULL is the empty text");
}

static void write_users(const char *entry)
{
    FILE *f = fopen(s_path, "w");
    if (f == NULL)
    {
        check(0, "USERS.JSON can be made");
        return;
    }
    fprintf(f, "{ \"comment\": \"kept\", \"users\": [ { \"name\": \"OTHER\", \"x\": 1 },\n%s ] }\n",
            entry);
    fclose(f);
}

static char *file_text(void)
{
    static char text[4096];
    FILE *f = fopen(s_path, "r");
    size_t n = (f != NULL) ? fread(text, 1, sizeof text - 1u, f) : 0u;
    text[n] = '\0';
    if (f != NULL)
    {
        fclose(f);
    }
    return text;
}

#define GOOD_HASH                                                                                  \
    "pbkdf2-sha256:10:000102030405060708090a0b0c0d0e0f:"                                           \
    "f8332ea7a39557af003df934f09c9a92e648b4fe4cd432aeea7b4d017c35ab3f"

static void reading(void)
{
    static const char *const k_bad[] = {
        "\"ndfs.password\": -1",          "\"ndfs.password\": 65536",
        "\"ndfs.password\": 1.5",         "\"ndfs.password\": \"1\"",
        "\"ndfs.password\": null",        "\"password\": 5",
        "\"password\": \"\"",             "\"password\": \"md5:10:00:00\"",
        "\"password\": \"pbkdf2-sha256:0:000102030405060708090a0b0c0d0e0f:"
        "f8332ea7a39557af003df934f09c9a92e648b4fe4cd432aeea7b4d017c35ab3f\"",
        "\"password\": \"pbkdf2-sha256:99999999999:000102030405060708090a0b0c0d0e0f:"
        "f8332ea7a39557af003df934f09c9a92e648b4fe4cd432aeea7b4d017c35ab3f\"",
        "\"password\": \"pbkdf2-sha256:10:0001:"
        "f8332ea7a39557af003df934f09c9a92e648b4fe4cd432aeea7b4d017c35ab3f\"",
        "\"password\": \"" GOOD_HASH "0\"", "\"password\": \"" GOOD_HASH ":user\"",
        "\"password\": \"pbkdf2-sha256:10:\"",
    };
    MonPasswordValues v;
    char why[160];
    char entry[512];

    check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_NO_FILE, "no USERS.JSON");
    write_users("{ broken");
    check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_BAD_FILE, "bad JSON");
    write_users("{ \"name\": \"LANE2\" }");
    check(mon_password_read("NOBODY", &v, why, sizeof why) == MON_PASSWORD_NO_USER &&
              mon_password_read("", &v, NULL, 0) == MON_PASSWORD_NO_USER &&
              mon_password_read(NULL, &v, NULL, 0) == MON_PASSWORD_NO_USER,
          "a user not there");
    check(mon_password_read("lane2", &v, why, sizeof why) == MON_PASSWORD_OK &&
              mon_password_is_none(&v) && !v.has_word && !v.has_hash,
          "no keys: none");
    write_users("{ \"name\": \"LANE2\", \"ndfs.password\": 0 }");
    check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_OK && v.has_word &&
              mon_password_is_none(&v),
          "word 0: none");
    write_users("{ \"name\": \"LANE2\", \"ndfs.password\": 65535, \"password\": \"" GOOD_HASH
                "\" }");
    check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_OK && v.word == 65535u &&
              strcmp(v.hash, GOOD_HASH) == 0 && !mon_password_is_none(&v),
          "both values");
    for (size_t i = 0; i < sizeof k_bad / sizeof k_bad[0]; i++)
    {
        const char *key = (strncmp(k_bad[i], "\"ndfs", 5) == 0) ? MON_PASSWORD_WORD_KEY
                                                                : MON_PASSWORD_HASH_KEY;
        (void)snprintf(entry, sizeof entry, "{ \"name\": \"LANE2\", %s }", k_bad[i]);
        write_users(entry);
        why[0] = '\0';
        check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_BAD_VALUE &&
                  mon_password_is_none(&v) && strstr(why, key) != NULL &&
                  strstr(why, "f8332") == NULL,
              k_bad[i]);
    }
}

static void checking(void)
{
    MonPasswordValues v;
    MonPasswordValues w;
    char longest[MON_PASSWORD_TEXT_MAX + 2u];

    memset(&v, 0, sizeof v);
    check(mon_password_check("", &v) == MON_PASSWORD_OK &&
              mon_password_check("A", &v) == MON_PASSWORD_WRONG,
          "no password: only the empty text");
    v.has_word = true;
    v.word = 0001112u;
    check(mon_password_check("ab", &v) == MON_PASSWORD_WORD_ONLY &&
              mon_password_check("B:", &v) == MON_PASSWORD_WORD_ONLY,
          "only a word: any text of the word");
    check(mon_password_check("AC", &v) == MON_PASSWORD_WRONG &&
              mon_password_check("", &v) == MON_PASSWORD_WRONG,
          "only a word: another text, the empty text");
    /* The hash of "SECRET" folded, salt 00 to 0F, count 10: Python hashlib, the known vector of
     * libxmsg is of "secret" unfolded, so the typed text must not match that one. */
    v.word = mon_password_word("secret");
    v.has_hash = true;
    (void)snprintf(v.hash, sizeof v.hash, "%s", GOOD_HASH);
    check(mon_password_check("secret", &v) == MON_PASSWORD_WRONG, "the hash is of folded text");
    (void)snprintf(v.hash, sizeof v.hash,
                   "pbkdf2-sha256:10:000102030405060708090a0b0c0d0e0f:417c9796acc1e8ca9c89d203756f3d42b1ed88a733af9632dc8cbd4ed9e8151b");
    check(mon_password_check("secret", &v) == MON_PASSWORD_OK &&
              mon_password_check("SECRET", &v) == MON_PASSWORD_OK,
          "right by the hash, case does not count");
    check(mon_password_check("SECRES", &v) == MON_PASSWORD_WRONG &&
              mon_password_check("", &v) == MON_PASSWORD_WRONG,
          "wrong by the hash");
    v.word++;
    check(mon_password_check("secret", &v) == MON_PASSWORD_WORD_DIFFERS,
          "the hash decides, the word is named");
    v.has_word = false;
    check(mon_password_check("secret", &v) == MON_PASSWORD_OK, "a hash and no word");
    v.hash[0] = 'x';
    check(mon_password_check("secret", &v) == MON_PASSWORD_BAD_VALUE, "a bad hash is no match");

    memset(longest, 'A', sizeof longest);
    longest[sizeof longest - 1u] = '\0';
    check(mon_password_make(longest, &v) == MON_PASSWORD_TOO_LONG && mon_password_is_none(&v) &&
              mon_password_check(longest, &w) == MON_PASSWORD_TOO_LONG,
          "a text too long");
    check(mon_password_make("", &v) == MON_PASSWORD_OK && mon_password_is_none(&v) && !v.has_word,
          "make: the empty text is no password");
    check(mon_password_make("\200", &v) == MON_PASSWORD_WORD_ZERO && mon_password_is_none(&v),
          "make: a text with the word 0 is refused");
    check(mon_password_make("Tiger42", &v) == MON_PASSWORD_OK && v.has_word && v.has_hash &&
              v.word == mon_password_word("TIGER42") && v.word != 0u,
          "make: both values");
    check(strncmp(v.hash, "pbkdf2-sha256:600000:", 21) == 0 && strlen(v.hash) == 21u + 32u + 65u,
          "make: the form of the hash");
    check(mon_password_make("TIGER42", &w) == MON_PASSWORD_OK && strcmp(v.hash, w.hash) != 0 &&
              v.word == w.word,
          "make: another salt each time");
    check(mon_password_check("tiger42", &v) == MON_PASSWORD_OK &&
              mon_password_check("tiger43", &v) == MON_PASSWORD_WRONG,
          "make, then check");
}

static unsigned mode_of(const char *path)
{
    struct stat st;
    return (stat(path, &st) == 0) ? (unsigned)(st.st_mode & 0777u) : 0u;
}

static void storing(void)
{
    MonPasswordValues none;
    MonPasswordValues a;
    MonPasswordValues b;
    MonPasswordValues v;
    char why[160];
    char before[4096];
    FILE *f;

    memset(&none, 0, sizeof none);
    check(mon_password_make("ORANGE", &a) == MON_PASSWORD_OK &&
              mon_password_make("TIGER42", &b) == MON_PASSWORD_OK,
          "two passwords made");
    write_users("{ \"name\": \"Lane2\", \"later\": { \"k\": [1, 2] }, \"ndfs.pages_used\": 7 }");
    (void)chmod(s_path, 0644);
    f = fopen(s_tmp, "w"); /* left over from a crash, readable by all */
    if (f != NULL)
    {
        fclose(f);
        (void)chmod(s_tmp, 0644);
    }
    check(mon_password_store("LANE2", &none, &a, why, sizeof why) == MON_PASSWORD_OK, "store");
    check(mode_of(s_path) == 0600u && access(s_tmp, F_OK) != 0,
          "USERS.JSON has mode 0600 and no .TMP is left");
    check(strstr(file_text(), "\"comment\"") && strstr(file_text(), "\"later\"") &&
              strstr(file_text(), "\"ndfs.pages_used\"") && strstr(file_text(), "\"x\"") &&
              strstr(file_text(), "Lane2"),
          "the other keys are kept");
    check(strstr(file_text(), "ORANGE") == NULL, "the text is not in the file");
    check(mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_OK && v.word == 0x382Au &&
              mon_password_check("orange", &v) == MON_PASSWORD_OK,
          "read back and checked");
    check(mon_password_read("OTHER", &v, why, sizeof why) == MON_PASSWORD_OK &&
              mon_password_is_none(&v),
          "the other user has none");

    (void)snprintf(before, sizeof before, "%s", file_text());
    check(mon_password_store("LANE2", &none, &b, why, sizeof why) == MON_PASSWORD_CHANGED &&
              strcmp(before, file_text()) == 0,
          "store: refused when the values are not what was read");
    check(mon_password_clear("LANE2", &b, why, sizeof why) == MON_PASSWORD_CHANGED &&
              strcmp(before, file_text()) == 0,
          "clear: the same");
    v = b;
    v.has_word = false;
    check(mon_password_store("LANE2", &a, &v, why, sizeof why) == MON_PASSWORD_BAD_VALUE &&
              strcmp(before, file_text()) == 0,
          "store: one value alone is refused");
    check(mon_password_store("NOBODY", &none, &a, why, sizeof why) == MON_PASSWORD_NO_USER &&
              strcmp(before, file_text()) == 0,
          "store: a user not there");
    check(mkdir(s_tmp, 0700) == 0 &&
              mon_password_store("LANE2", &a, &b, why, sizeof why) == MON_PASSWORD_OK,
          "store over an empty folder named .TMP");
    check(mkdir(s_tmp, 0700) == 0, "a folder named .TMP");
    (void)snprintf(before, sizeof before, "%s/x", s_tmp);
    check(mkdir(before, 0700) == 0 &&
              mon_password_store("LANE2", &b, &a, why, sizeof why) == MON_PASSWORD_NOT_WRITTEN &&
              mon_password_read("LANE2", &v, why, sizeof why) == MON_PASSWORD_OK &&
              v.word == b.word,
          "a write that fails leaves the file as it was");
    (void)rmdir(before);
    (void)rmdir(s_tmp);
    check(mon_password_clear("LANE2", &b, why, sizeof why) == MON_PASSWORD_OK &&
              strstr(file_text(), "password") == NULL && strstr(file_text(), "\"later\"") != NULL,
          "clear takes both keys out and keeps the rest");

    /* The other writers of USERS.JSON */
    write_users("{ \"name\": \"LANE2\", \"directory_index\": 0, \"user_index\": 9,"
                " \"ndfs.password\": 5 }");
    (void)chmod(s_path, 0644);
    check(mon_config_get_object_index("LANE2", "A:DATA", NULL, NULL, NULL) == 1 &&
              mode_of(s_path) == 0600u && strstr(file_text(), "ndfs.password") != NULL,
          "an object index written: mode 0600, the word kept");
}

static void session_user(void)
{
    static MonSession one;
    static MonSession two;

    write_users("{ \"name\": \"Lane2\" }");
    mon_session_init(&one);
    mon_session_init(&two);
    check(mon_session_set_user(&one, "lane2") == MON_PASSWORD_OK && strcmp(one.user, "LANE2") == 0,
          "the user of a session, in capitals");
    check(strcmp(two.user, "GUEST") == 0, "another session keeps its user");
    check(mon_session_set_user(&one, "NOBODY") == MON_PASSWORD_NO_USER &&
              mon_session_set_user(&one, "LAN") == MON_PASSWORD_NO_USER &&
              mon_session_set_user(&one, "") == MON_PASSWORD_NO_USER &&
              mon_session_set_user(&one, NULL) == MON_PASSWORD_NO_USER &&
              strcmp(one.user, "LANE2") == 0,
          "a user not there: the session is as it was");
    check(mon_session_set_user(NULL, "other") == MON_PASSWORD_OK &&
              strcmp(mon_system()->console.user, "OTHER") == 0,
          "NULL is the console session");
    (void)unlink(s_path);
    check(mon_session_set_user(&one, "LANE2") == MON_PASSWORD_NO_FILE &&
              strcmp(one.user, "LANE2") == 0,
          "no USERS.JSON");
    mon_session_set_terminal(&two, 2u);
    check(strcmp(one.scratch_file, two.scratch_file) != 0,
          "two sessions on terminals 1 and 2 have scratch files of their own");
}

/* No SINTRAN name, with any user, leads to USERS.JSON or its .TMP. */
static void no_name_reaches(void)
{
    static const char *const k_names[] = {
        "USERS",          "USERS:JSON",         "USERS.JSON",        "(.)USERS:JSON",
        "(.)USERS.JSON",  "(..)USERS:JSON",     "../USERS:JSON",     "../USERS.JSON",
        "./../USERS",     "/../USERS:JSON",     "(LANE2)../USERS:JSON", "(LANE2/..)USERS:JSON",
        "(/)USERS:JSON",  "()USERS:JSON",       "(:)USERS:JSON",     "(:.)USERS:JSON",
        "(PACK-ONE:.)USERS:JSON", "(PACK-ONE:)USERS:JSON", "(LANE2)X/../../USERS:JSON",
        "(../USERS",      "USERS:JSON;1",       "USERS:JSON.TMP",    "(.)USERS:JSON.TMP",
        "../USERS:JSON.TMP", "X:/../../USERS.JSON", "(.)users:json", "SCRATCH-/../../USERS:JSON",
    };
    static const char *const k_types[] = {"", "JSON", "/../../USERS.JSON", "JSON.TMP"};
    char host[1024];
    char real[4096];
    char want[4096];
    char folder[128];
    FILE *f;

    write_users("{ \"name\": \"LANE2\" }");
    f = fopen(s_tmp, "w");
    if (f != NULL)
    {
        fclose(f);
    }
    (void)snprintf(folder, sizeof folder, "%s/LANE2", s_root);
    (void)mkdir(folder, 0700);
    (void)snprintf(folder, sizeof folder, "%s/LANE2/X", s_root);
    (void)mkdir(folder, 0700);
    (void)snprintf(folder, sizeof folder, "%s/LANE2/SCRATCH-", s_root);
    (void)mkdir(folder, 0700);
    if (realpath(s_path, want) == NULL)
    {
        check(0, "the real path of USERS.JSON");
        return;
    }
    mon_config_set_current_user("LANE2");
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
    {
        for (size_t t = 0; t < sizeof k_types / sizeof k_types[0]; t++)
        {
            int reached = 0;
            char what[160];
            if (mon_translate_path(k_names[i], k_types[t], host, sizeof host) == 0 &&
                realpath(host, real) != NULL && strncmp(real, want, strlen(want)) == 0)
            {
                reached = 1;
            }
            if (mon_translate_path_lookup(k_names[i], k_types[t], host, sizeof host) == 0 &&
                realpath(host, real) != NULL && strncmp(real, want, strlen(want)) == 0)
            {
                reached = 1;
            }
            (void)snprintf(what, sizeof what, "%s + \"%s\" does not reach USERS.JSON", k_names[i],
                           k_types[t]);
            check(!reached, what);
        }
    }
    /* An open that cannot be placed opens nothing, also when the root is too long for a host
     * path: then the name itself was once taken as a host path. */
    check(mon_file_open("../USERS", "JSON", 1) == MON_OPEN_NAME_REFUSED &&
              mon_file_open("\"../USERS\"", "JSON", 0) == MON_OPEN_NAME_REFUSED &&
              mon_file_open("(.)USERS", "JSON", 1) == MON_OPEN_NAME_REFUSED,
          "50B's open refuses the name");
    {
        char deep[400];
        char name[200];
        memset(deep, 'D', sizeof deep);
        deep[sizeof deep - 1u] = '\0';
        deep[0] = '/';
        mon_config_set_sintran_root(deep);
        (void)snprintf(name, sizeof name, "%s/USERS", s_root);
        check(mon_file_open(name, "JSON", 1) == MON_OPEN_NAME_REFUSED,
              "a host path as the name opens nothing under a root that is too long");
        mon_config_set_sintran_root(s_root);
    }
    check(mon_translate_path("(LANE2)A.B", "DATA", host, sizeof host) == 0 &&
              strstr(host, "/LANE2/A.B.DATA") != NULL,
          "a dot in a name is still a name");
}

/* Takes away what the tests made (no_name_reaches makes the folders). */
static void clean_up(void)
{
    static const char *const k_folders[] = {"LANE2/X", "LANE2/SCRATCH-", "LANE2", "SCRATCH", "SYSTEM"};
    char path[128];
    (void)unlink(s_path);
    (void)unlink(s_tmp);
    for (size_t i = 0; i < sizeof k_folders / sizeof k_folders[0]; i++)
    {
        (void)snprintf(path, sizeof path, "%s/%s", s_root, k_folders[i]);
        (void)rmdir(path); /* some may not be there */
    }
    check(rmdir(s_root) == 0, "the temporary folder is taken away");
}

int main(void)
{
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndl-pw-XXXXXX");
    if (mkdtemp(s_root) == NULL)
    {
        printf("FAIL: no temporary folder\n");
        return 1;
    }
    mon_config_set_sintran_root(s_root);
    (void)snprintf(s_path, sizeof s_path, "%s/" MON_CONFIG_USER_FILE, s_root);
    (void)snprintf(s_tmp, sizeof s_tmp, "%s.TMP", s_path);
    hash_code();
    word();
    reading();
    checking();
    storing();
    session_user();
    no_name_reaches();
    clean_up();
    printf("%d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
