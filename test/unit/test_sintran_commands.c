/*
 * test_sintran_commands.c - every SINTRAN III command, from one data file: test/commands/commands.json
 * (written by tools/gen_command_tests.py; what each field is and where it comes from: test/commands/README.md).
 *
 * For each command of the data:
 *   - a command HELP,,, did not list (the help file's SINTRAN-SERVICE-PROGRAM and ND-500 monitor groups, and
 *     help-file names SINTRAN III does not have) is listed and skipped: it is no @-prompt command;
 *   - the field "enabled" must say what ndmonlib's @-prompt list says (a row with the prompt door);
 *   - enabled: the full name finds the command itself (the HELP,,, list), then each case of the entry is typed
 *     and its result and printed text compared with the sourced text;
 *   - disabled: listed and skipped.
 * At the end: "N of 252 enabled", and the passes, failures and skips.
 *
 * test_sintran_commands --rows prints the names of the @-prompt list, one a line (for the generator).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#define _XOPEN_SOURCE 700
#include "ndmon/mon.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_session.h"
#include "cJSON.h"

#include <ftw.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_failed = 0;
static int s_passed = 0;
static char s_root[64];
static char s_out[32768];
static size_t s_n = 0;

static void put(void *context, int ch)
{
    (void)context;
    if (s_n + 1u < sizeof s_out)
    {
        s_out[s_n++] = (char)ch;
        s_out[s_n] = '\0';
    }
}
static ConsoleIO s_io = {.write_char = put};

static const char *const own[] = {"LOGIN", "EXIT"};
#define OWN (sizeof own / sizeof own[0])
static MonCommandStep s_step;

static void check(int ok, const char *command, const char *what)
{
    printf("%s: %s: %s\n", ok ? "PASS" : "FAIL", command, what);
    if (ok)
    {
        s_passed++;
    }
    else
    {
        s_failed++;
    }
}

/* A line and its answers, each prompt and echoed answer put into s_out as the host prints them (the same way as
 * test_command_line.c). Returns the result of the last step. */
static int type(const char *line, const cJSON *answers)
{
    int i = 0;
    const int n = cJSON_IsArray(answers) ? cJSON_GetArraySize(answers) : 0;
    int r;
    s_n = 0;
    s_out[0] = '\0';
    r = mon_command_begin(line, own, OWN, &s_step);
    while (r == MON_COMMAND_ASK || r == MON_COMMAND_CHECK)
    {
        if (r == MON_COMMAND_CHECK)
        {
            mon_command_password_work(s_step.job);
            r = mon_command_answer(NULL, &s_step);
            continue;
        }
        for (const char *p = s_step.prompt; *p; p++)
        {
            put(NULL, *p);
        }
        if (i == n)
        {
            return r;
        }
        const char *answer = cJSON_GetArrayItem(answers, i++)->valuestring;
        for (const char *p = answer; *p && !s_step.secret; p++)
        {
            put(NULL, *p);
        }
        put(NULL, '\r');
        put(NULL, '\n');
        r = mon_command_answer(answer, &s_step);
    }
    return r;
}

/* A case that waits (HOLD): "wait_ms" the wait the line gives, "escape" true when an ESCAPE ends it. The wait is
 * not made here; its end is given at once. The result of the end, or -100 when the wait is not the case's. */
static int wait_case(const cJSON *c, int r)
{
    const cJSON *ms = cJSON_GetObjectItem(c, "wait_ms");
    if (!cJSON_IsNumber(ms))
    {
        return r;
    }
    if (r != MON_COMMAND_WAIT || s_step.wait_ms != (long long)ms->valuedouble)
    {
        return -100;
    }
    const bool escaped = cJSON_IsTrue(cJSON_GetObjectItem(c, "escape"));
    return mon_command_wait_end(escaped, &s_step);
}

static void visible(const char *in, char *out, size_t max)
{
    size_t k = 0;
    for (; *in && k + 5 < max; in++)
    {
        if (*in == '\r')
        {
            out[k++] = '\\';
            out[k++] = 'r';
        }
        else if (*in == '\n')
        {
            out[k++] = '\\';
            out[k++] = 'n';
        }
        else
        {
            out[k++] = *in;
        }
    }
    out[k] = '\0';
}

static void setup(void)
{
    static const char *const dirs[] = {"SYSTEM", "LANE2", "RT"};
    char path[256];
    FILE *f;
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_cmds_XXXXXX");
    if (mkdtemp(s_root) == NULL)
    {
        exit(2);
    }
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    f = fopen(path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    /* LANE2 and SYSTEM as in test_command_line.c (the users of the lane-2 measurements); RT, the user that passes
     * command class 1 (test_command_line.c command_class) */
    (void)fputs("{\"users\":[{\"name\":\"LANE2\",\"directory_index\":0,\"user_index\":9,"
                "\"ndfs.pages_reserved\":100,\"ndfs.pages_used\":0},"
                "{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0},"
                "{\"name\":\"RT\",\"directory_index\":0,\"user_index\":1}]}", f);
    (void)fclose(f);
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
    {
        (void)snprintf(path, sizeof path, "%s/%s", s_root, dirs[i]);
        (void)mkdir(path, 0700);
    }
    mon_config_set_sintran_root(s_root);
    mon_init();
    mon_file_table_init();
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    mon_file_table_set_console(&s_io);
}

static int rm_entry(const char *p, const struct stat *st, int t, struct FTW *w)
{
    (void)st;
    (void)t;
    (void)w;
    return remove(p);
}

static int has_row(const char *name)
{
    const char *row;
    unsigned doors = 0;
    for (size_t i = 0; (row = mon_command_row_at(i, &doors)) != NULL; i++)
    {
        if (strcmp(row, name) == 0)
        {
            return (doors & MON_DOOR_PROMPT) != 0u;
        }
    }
    return 0;
}

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *text;
    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0)
    {
        return NULL;
    }
    text = malloc((size_t)size + 1u);
    if (text == NULL || fread(text, 1, (size_t)size, f) != (size_t)size)
    {
        exit(2);
    }
    text[size] = '\0';
    (void)fclose(f);
    return text;
}

/* One case: {"line", "answers": [...], "user", "result": "done"|"asked", "output", "source"}. */
static void run_case(const char *command, const cJSON *c)
{
    const cJSON *line = cJSON_GetObjectItem(c, "line");
    const cJSON *user = cJSON_GetObjectItem(c, "user");
    const cJSON *result = cJSON_GetObjectItem(c, "result");
    const cJSON *output = cJSON_GetObjectItem(c, "output");
    char what[600];
    char got[2000];
    char want[2000];
    int r;
    int ok;
    if (!cJSON_IsString(line) || !cJSON_IsString(result))
    {
        check(0, command, "a case without line or result in the data");
        return;
    }
    if (mon_session_set_user(NULL, cJSON_IsString(user) ? user->valuestring : "LANE2") != MON_PASSWORD_OK)
    {
        check(0, command, "the case's user");
        return;
    }
    r = wait_case(c, type(line->valuestring, cJSON_GetObjectItem(c, "answers")));
    if (strcmp(result->valuestring, "asked") == 0)
    {
        ok = r == MON_COMMAND_ASK;
    }
    else
    {
        ok = r == MON_COMMAND_DONE;
    }
    /* a field with no source is left out of the data: then only the result is checked */
    if (cJSON_IsString(output))
    {
        ok = ok && strcmp(s_out, output->valuestring) == 0;
    }
    if (!ok)
    {
        visible(s_out, got, sizeof got);
        visible(cJSON_IsString(output) ? output->valuestring : "(not checked)", want, sizeof want);
        printf("  typed [%s] as %s: result %d, printed [%s], expected %s [%s] %s\n", line->valuestring,
               cJSON_IsString(user) ? user->valuestring : "LANE2", r, got, result->valuestring, want, s_step.why);
    }
    mon_command_cancel();
    (void)snprintf(what, sizeof what, "%s", line->valuestring);
    check(ok, command, what);
}

int main(int argc, char **argv)
{
    char path[512];
    char *text;
    cJSON *doc;
    const cJSON *e;
    int listed = 0;
    int enabled = 0;
    int skipped = 0;
    setup();
    if (argc > 1 && strcmp(argv[1], "--rows") == 0)
    {
        const char *row;
        unsigned doors = 0;
        for (size_t i = 0; (row = mon_command_row_at(i, &doors)) != NULL; i++)
        {
            if ((doors & MON_DOOR_PROMPT) != 0u)
            {
                printf("%s\n", row);
            }
        }
        (void)nftw(s_root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
        return 0;
    }
    (void)snprintf(path, sizeof path, "%s", NDMON_SOURCE_DIR "/test/commands/commands.json");
    text = read_all(path);
    doc = text != NULL ? cJSON_Parse(text) : NULL;
    if (doc == NULL)
    {
        printf("FAIL: %s cannot be read\n", path);
        return 1;
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(doc, "commands"))
    {
        const char *name = cJSON_GetObjectItem(e, "name")->valuestring;
        const cJSON *hl = cJSON_GetObjectItem(e, "help_list");
        const int in_list = cJSON_IsTrue(cJSON_GetObjectItem(hl, "listed"));
        const int on = cJSON_IsTrue(cJSON_GetObjectItem(e, "enabled"));
        const cJSON *c;
        const cJSON *man = cJSON_GetObjectItem(e, "manual");
        if (cJSON_IsObject(man))
        {
            /* the manual's page whole: its text kept, and no rule cut after its ':' (LIST-FILES rule
             * 3 once ended "the following parameters:" with the parameters left out) */
            const cJSON *t = cJSON_GetObjectItem(man, "text");
            check(cJSON_GetArraySize(t) > 0, name, "the manual's text is kept");
            cJSON_ArrayForEach(c, cJSON_GetObjectItem(man, "rules"))
            {
                const char *r = cJSON_IsString(c) ? c->valuestring : "";
                size_t n = strlen(r);
                while (n > 0 && (r[n - 1] == ' ' || r[n - 1] == '\n'))
                {
                    n--;
                }
                check(n > 0 && r[n - 1] != ':', name, "no manual rule ends with ':' and nothing after it");
            }
        }
        if (!in_list)
        {
            printf("SKIP: %s: not in HELP,,, (help file group %s)\n", name,
                   cJSON_GetObjectItem(e, "group")->valuestring);
            skipped++;
            continue;
        }
        listed++;
        check(on == has_row(name), name, "the field enabled is ndmonlib's list");
        if (!on)
        {
            printf("SKIP: %s: disabled (ndmonlib does not carry it out)\n", name);
            skipped++;
            continue;
        }
        enabled++;
        {
            const char *full = NULL;
            check(mon_command_find(0, name, strlen(name), &full) == 0 && full != NULL && strcmp(full, name) == 0,
                  name, "the full name finds the command");
        }
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(e, "cases"))
        {
            run_case(name, c);
        }
    }
    printf("%d of %d enabled\n", enabled, listed);
    printf("%d passed, %d failed, %d skipped\n", s_passed, s_failed, skipped);
    cJSON_Delete(doc);
    free(text);
    (void)nftw(s_root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    return s_failed == 0 ? 0 : 1;
}
