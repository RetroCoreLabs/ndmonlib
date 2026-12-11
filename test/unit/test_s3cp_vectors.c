/*
 * test_s3cp_vectors.c - the typed lines of NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/TEST-VECTORS.md, given to the
 * @ prompt (mon_command_begin, mon_command_answer, mon_command_program) as a host gives them. Each check names its
 * vector: M = measured on lane 2 (SINTRAN III VSX/500 L on nd100x, user LANE2, terminal 1), D = derived from the code
 * at the address the vector names. Only the public calls are used, so this file builds on the code before the port
 * (src/support/mon_s3cp.c) as well.
 *
 * Not here: the line editor (V2, V3, V7, V8, V40-V44: EDIT is the host's, not ndmonlib's), FILE-STATISTICS (V36: no
 * row), a MODE file (V50), V47 "-FILES" and V48 "(USER)PROG" (code not read). The reader-level vectors V52-V59 are
 * in test_s3cp.c against the reader itself.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#define _XOPEN_SOURCE 700
#include "ndmon/mon.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_xat.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_failed = 0;
static char s_root[64];
static char s_out[8192];
static size_t s_n = 0;
static MonCommandStep s_step;

#define NL "\r\n"

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
    {
        s_failed++;
    }
}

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

/* A line and up to two answers as a host types them: a prompt as it stands, an answer echoed with CR LF; a name
 * that is no command goes to mon_command_program, as sintranx's shell does. The result of the last step;
 * MON_COMMAND_START_PROGRAM when a program would start. */
static int type(const char *line, const char *a, const char *b)
{
    const char *const answers[2] = {a, b};
    int i = 0;
    int r;
    s_n = 0;
    s_out[0] = '\0';
    r = mon_command_begin(line, NULL, 0, &s_step);
    while (r == MON_COMMAND_ASK)
    {
        for (const char *p = s_step.prompt; *p; p++)
        {
            put(NULL, *p);
        }
        if (i == 2 || answers[i] == NULL)
        {
            mon_command_cancel();
            return r;
        }
        for (const char *p = answers[i]; *p; p++)
        {
            put(NULL, *p);
        }
        put(NULL, '\r');
        put(NULL, '\n');
        r = mon_command_answer(answers[i++], &s_step);
    }
    if (r == MON_COMMAND_NO_SUCH)
    {
        char path[1024], why[200];
        const char *args = NULL;
        r = mon_command_program(line, path, sizeof path, &args, why, sizeof why);
    }
    return r;
}

static void vector(const char *v, const char *line, const char *a, int want, const char *text)
{
    const int r = type(line, a, NULL);
    const int ok = r == want && strcmp(s_out, text) == 0;
    if (!ok)
    {
        printf("  got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, v);
}

/* The pages of a file of LANE2, from its side file (mon_file_create_pages); 0 when there is none (an indexed
 * file). 1 when the file is there. */
static int pages_of(const char *host, long *pages)
{
    char path[256], why[200];
    (void)snprintf(path, sizeof path, "%s/LANE2/%s", s_root, host);
    if (access(path, F_OK) != 0)
    {
        return 0;
    }
    *pages = 0;
    return mon_xat_get_number(path, MON_XAT_PAGES_IN_FILE_KEY, pages, why, sizeof why) >= 0;
}

static int rm_entry(const char *p, const struct stat *st, int t, struct FTW *w)
{
    (void)st;
    (void)t;
    (void)w;
    return remove(p);
}

static void setup(void)
{
    char path[256];
    FILE *f;
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_s3cpv_XXXXXX");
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
    (void)fputs("{\"users\":[{\"name\":\"LANE2\",\"directory_index\":0,\"user_index\":9,"
                "\"ndfs.pages_reserved\":100,\"ndfs.pages_used\":0},"
                "{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0}]}",
                f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/LANE2", s_root);
    (void)mkdir(path, 0700);
    (void)snprintf(path, sizeof path, "%s/SYSTEM", s_root);
    (void)mkdir(path, 0700);
    mon_config_set_sintran_root(s_root);
    mon_init();
    mon_file_table_init();
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    mon_file_table_set_console(&s_io);
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
}

/* The command word, LOOKUP.md */
static void command_word(void)
{
    vector("V1 M CC FIRST LINE: nothing", "CC FIRST LINE", NULL, MON_COMMAND_DONE, NL);
    vector("V4 M cc lower case: CC", "cc lower case", NULL, MON_COMMAND_DONE, NL);
    vector("V60 D CC with any text: nothing read", "CC ,,, 99X (A)", NULL, MON_COMMAND_DONE, NL);
    vector("V5 M @CC: the empty-name record, nothing", "@CC", NULL, MON_COMMAND_EMPTY, NL);
    vector("V6 M @: nothing", "@", NULL, MON_COMMAND_EMPTY, NL);
    vector("V20 M two spaces LIST-FILES: nothing, no FILE NAME:", "  LIST-FILES", NULL, MON_COMMAND_EMPTY, NL);
    vector("V21 M two spaces NOSUCHPROGX: nothing", "  NOSUCHPROGX", NULL, MON_COMMAND_EMPTY, NL);
    vector("V22 M ,LIST-FILES: nothing", ",LIST-FILES", NULL, MON_COMMAND_EMPTY, NL);
    vector("V23 M .XYZ: nothing", ".XYZ", NULL, MON_COMMAND_EMPTY, NL);
    vector("V11 M LIST-FIL asks FILE NAME:", "LIST-FIL", NULL, MON_COMMAND_ASK, "FILE NAME: ");
    vector("V45 D LI*T-FILES is LIST-FILES", "LI*T-FILES", NULL, MON_COMMAND_ASK, "FILE NAME: ");
    vector("V12 M L: AMBIGUOUS COMMAND", "L", NULL, MON_COMMAND_DONE, NL "AMBIGUOUS COMMAND" NL NL);
    vector("V13 M CC(X): ( ends the word, CC runs", "CC(X)", NULL, MON_COMMAND_DONE, NL);
    vector("V9 M NOSUCHPROGX: the name and NO SUCH FILE NAME", "NOSUCHPROGX", NULL, MON_COMMAND_DONE,
           "\"NOSUCHPROGX\"" NL "NO SUCH FILE NAME" NL NL);
    vector("V18 M XLIST-FILES: the name and NO SUCH FILE NAME", "XLIST-FILES", NULL, MON_COMMAND_DONE,
           "\"XLIST-FILES\"" NL "NO SUCH FILE NAME" NL NL);
    vector("V46 D LIST-FILES-X: more parts than the name, then RECOVER", "LIST-FILES-X", NULL, MON_COMMAND_DONE,
           "\"LIST-FILES-X\"" NL "NO SUCH FILE NAME" NL NL);
    vector("RECOVER D: the word is upper case in the quotes", "nosuchprogx", NULL, MON_COMMAND_DONE,
           "\"NOSUCHPROGX\"" NL "NO SUCH FILE NAME" NL NL);
}

/* The parameters, CLPAR.md */
static void parameters(void)
{
    char line[128];
    long pages = -1;
    (void)snprintf(line, sizeof line, "LIST-FILES %s", "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    vector("V10 M LIST-FILES and 85 A: TOO LONG PARAMETER", line, NULL, MON_COMMAND_DONE,
           NL "TOO LONG PARAMETER" NL);
    vector("V14 M LIST-FILES ,,,: the user's files (none), the rest not read", "LIST-FILES ,,,", NULL,
           MON_COMMAND_DONE, "");
    vector("V15 M LIST-FIL answered LI-FI ,,: name LI-FI, output empty", "LIST-FIL", "LI-FI ,,", MON_COMMAND_DONE,
           "FILE NAME: LI-FI ,," NL);
    vector("V30 M CREATE-FILE PRB1,5", "CREATE-FILE PRB1,5", NULL, MON_COMMAND_DONE, "");
    check(pages_of("PRB1.DATA", &pages) && pages == 5, "V30 M PRB1 holds 5 pages");
    vector("V31 M CREATE-FILE PRB2 ,5", "CREATE-FILE PRB2 ,5", NULL, MON_COMMAND_DONE, "");
    pages = -1;
    check(pages_of("PRB2.DATA", &pages) && pages == 0, "V31 M PRB2 is a 0-page file: the comma after the space "
                                                       "starts an empty parameter");
    vector("V32 M CREATE-FILE PRB3,5B", "CREATE-FILE PRB3,5B", NULL, MON_COMMAND_DONE, "");
    pages = -1;
    check(pages_of("PRB3.DATA", &pages) && pages == 5, "V32 M PRB3 holds 5 pages (B suffix)");
    vector("V33 M CREATE-FILE PRB4,9B: NOT OCTAL NUMBER", "CREATE-FILE PRB4,9B", NULL, MON_COMMAND_DONE,
           NL "NOT OCTAL NUMBER" NL);
    vector("V34 M CREATE-FILE PRB5,12X: NOT DECIMAL NUMBER", "CREATE-FILE PRB5,12X", NULL, MON_COMMAND_DONE,
           NL "NOT DECIMAL NUMBER" NL);
    vector("V35 M CREATE-FILE PRB6,-3: CONTIGUOUS SPACE NOT AVAILABLE", "CREATE-FILE PRB6,-3", NULL,
           MON_COMMAND_DONE, NL "CONTIGUOUS SPACE NOT AVAILABLE" NL);
    vector("V51 D CREATE-FILE PRB7 answered 5 7: 5 pages, 7 never read", "CREATE-FILE PRB7", "5 7",
           MON_COMMAND_DONE, "NUMBER OF PAGES: 5 7" NL);
    pages = -1;
    check(pages_of("PRB7.DATA", &pages) && pages == 5, "V51 D PRB7 holds 5 pages");
    vector("V56 D CREATE-FILE PRB8 answered RETURN: 0 pages", "CREATE-FILE PRB8", "", MON_COMMAND_DONE,
           "NUMBER OF PAGES: " NL);
}

int main(void)
{
    setup();
    command_word();
    parameters();
    mon_file_table_set_console(NULL);
    (void)nftw(s_root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    printf("s3cp_vectors: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
