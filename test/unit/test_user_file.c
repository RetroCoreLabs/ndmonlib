/*
 * The user file of the SINTRAN root, USERS.JSON (mon_config_get_user_index,
 * src/support/mon_config.c; format in include/ndmon/mon_config.h and docs/users-json.md).
 *
 * A good file gives both indexes of a user it names; a missing file, a file that is not
 * valid JSON, a user it does not name, and a user whose entry has a bad index all give 0,
 * and the caller then stops the monitor call by name.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mon_config.h"

static int g_failed = 0;

static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static char g_root[256];
static char g_path[512];

static void write_users(const char* text) {
    FILE* f = fopen(g_path, "w");
    if (!f) {
        check(0, "the user file can be made");
        return;
    }
    fputs(text, f);
    fclose(f);
}

/* 1 and the indexes, or 0 with both left at 77777B */
static int lookup(const char* user, unsigned* d, unsigned* u) {
    *d = 077777u;
    *u = 077777u;
    return mon_config_get_user_index(user, d, u);
}

int main(void) {
    unsigned d, u;

    snprintf(g_root, sizeof g_root, "/tmp/ndmon-user-file-XXXXXX");
    if (!mkdtemp(g_root)) {
        printf("FAIL: no temporary folder\n");
        return 1;
    }
    mon_config_set_sintran_root(g_root);
    snprintf(g_path, sizeof g_path, "%s/" MON_CONFIG_USER_FILE, g_root);

    /* No file */
    check(lookup("SYSTEM", &d, &u) == 0 && d == 077777u && u == 077777u,
          "missing file: no answer, nothing written");

    /* A good file: the lane-2 pack slots (SYSTEM 0, TEST 10B, GUEST 11B); other keys
     * at the top and in a user are not read */
    write_users("{\n"
                "  \"comment\": \"slots of the lane-2 pack\",\n"
                "  \"users\": [\n"
                "    { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
                "    { \"name\": \"TEST\",   \"directory_index\": 0, \"user_index\": 8,\n"
                "      \"later\": { \"anything\": [1, 2] } },\n"
                "    { \"name\": \"guest\",  \"directory_index\": 1, \"user_index\": 9 },\n"
                "    { \"name\": \"GUEST\",  \"directory_index\": 2, \"user_index\": 2 },\n"
                "    { \"name\": \"BADDIR\", \"directory_index\": 256, \"user_index\": 1 },\n"
                "    { \"name\": \"BADUSR\", \"directory_index\": 0, \"user_index\": \"11B\" },\n"
                "    { \"name\": \"HALF\",   \"directory_index\": 0, \"user_index\": 1.5 },\n"
                "    { \"name\": \"NOUSR\",  \"directory_index\": 0 }\n"
                "  ]\n"
                "}\n");
    check(lookup("SYSTEM", &d, &u) == 1 && d == 0u && u == 0u, "SYSTEM: 0 0");
    check(lookup("TEST", &d, &u) == 1 && d == 0u && u == 8u, "TEST: 0 8, other keys not read");
    check(lookup("GUEST", &d, &u) == 1 && d == 1u && u == 9u,
          "GUEST: name matched without regard to case, the first entry counts");
    check(lookup("NOBODY", &d, &u) == 0 && d == 077777u, "unknown user: no answer");
    check(lookup("BADDIR", &d, &u) == 0, "directory index 256: no answer");
    check(lookup("BADUSR", &d, &u) == 0, "user index as a string: no answer");
    check(lookup("HALF", &d, &u) == 0, "user index 1.5: no answer");
    check(lookup("NOUSR", &d, &u) == 0, "no user index: no answer");
    check(lookup("", &d, &u) == 0 && lookup(NULL, &d, &u) == 0, "no user name: no answer");

    /* Not valid JSON */
    write_users("{ \"users\": [ { \"name\": \"SYSTEM\", \"directory_index\": 0, ");
    check(lookup("SYSTEM", &d, &u) == 0 && d == 077777u, "bad JSON: no answer");

    /* Valid JSON of the wrong shape */
    write_users("[ { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 } ]");
    check(lookup("SYSTEM", &d, &u) == 0, "no \"users\" list: no answer");
    write_users("{ \"users\": { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 } }");
    check(lookup("SYSTEM", &d, &u) == 0, "\"users\" not a list: no answer");

    /* The old text list is not read */
    remove(g_path);
    snprintf(g_path, sizeof g_path, "%s/USER-INDEXES.TXT", g_root);
    write_users("SYSTEM 0 0\n");
    check(lookup("SYSTEM", &d, &u) == 0, "USER-INDEXES.TXT alone: no answer");
    remove(g_path);
    rmdir(g_root);

    printf("%s\n", g_failed ? "FAILED" : "ALL PASSED");
    return g_failed ? 1 : 0;
}
