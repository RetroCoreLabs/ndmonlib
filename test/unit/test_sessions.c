/*
 * test_sessions.c - the session list, the terminals' background programs and scratch files, the log-in,
 * and the commands WHO-IS-ON, LOGOUT, ENTER, CHANGE-PASSWORD and CLEAR-PASSWORD (mon_session.h,
 * mon_login.h, mon_command.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The texts are those of SINTRAN III VSX/500 L on lane 2 (nd-lang docs/measurements/
 * log-in-out-2026-12-02.md and sessions-2026-12-02.md). Every password here is made up for a test.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mon_clock.h"
#include "mon_command.h"
#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_login.h"
#include "mon_session.h"

static int s_failed = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
    {
        s_failed++;
    }
}

static char s_out[4096];
static size_t s_n = 0;

static void out_put(void *context, int ch)
{
    (void)context;
    if (s_n + 1u < sizeof s_out)
    {
        s_out[s_n++] = (char)ch;
        s_out[s_n] = '\0';
    }
}

static int told(const char *text)
{
    const int same = strcmp(s_out, text) == 0;
    if (!same)
    {
        printf("got [%s]\n", s_out);
    }
    s_n = 0;
    s_out[0] = '\0';
    return same;
}

static ConsoleIO s_io = {.write_char = out_put};
static char s_root[64];
static char s_path[128];
static MonSession s_a, s_b, s_c, s_d;

#define DATE " 12.00.00      1 JANUARY   1990\r\n"
#define HEADER "\r\n" DATE " SINTRAN III - VSX/500 L\r\n\r\nENTER "

static void users_file(void)
{
    FILE *f = fopen(s_path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\"},{\"name\":\"LANE2\"},{\"name\":\"LANE3\"},"
                "{\"name\":\"OTHER\"}]}", f);
    (void)fclose(f);
}

static void list(void)
{
    mon_session_init(&s_a);
    mon_session_init(&s_b);
    mon_session_init(&s_c);
    mon_session_init(&s_d);
    s_a.console = s_b.console = s_c.console = s_d.console = &s_io;
    mon_system()->console.console = &s_io;
    check(strcmp(mon_system()->console.scratch_file, "(SCRATCH)SCRATCH01") == 0, "the console has SCRATCH01");
    check(mon_session_add(&s_a, 50) == 50 && strcmp(s_a.scratch_file, "(SCRATCH)SCRATCH02") == 0,
          "the first other terminal: SCRATCH02, whatever its number");
    check(mon_session_add(&s_b, 39) == 39 && s_b.background_no == 3, "the next: background program 3");
    check(mon_session_rt(&s_a) != NULL && mon_session_rt(&s_a)->address == 023365u &&
          mon_session_rt(&s_b)->address == 023413u, "30B addresses of BAK02, BAK03");
    check(mon_session_add(&s_c, 39) == 0 && !s_c.listed, "a number taken is refused");
    check(mon_session_add(&s_a, 60) == 0 && s_a.terminal_no == 50, "a session on the list is refused");
    mon_session_remove(&s_a);
    check(mon_session_add(&s_c, 0) == 2 && s_c.background_no == 4,
          "0: the lowest number free; the background number of terminal 50 is not given again");
    check(mon_session_add(&s_a, 50) == 50 && s_a.background_no == 2, "terminal 50 has its own again");
    mon_session_remove(&s_c);
    check(mon_session_add(&s_d, 0) == 2 && s_d.background_no == 4, "a number is free again after remove");
    mon_session_remove(&s_d);
    mon_session_remove(&s_d);
    check(!s_d.listed, "remove twice");
}

static void typed(MonLogIn *l, const char *text)
{
    for (; *text != '\0'; text++)
    {
        (void)mon_login_byte(l, (uint8_t)*text);
    }
}

static void log_in(void)
{
    MonLogIn l;
    mon_login_begin(&l, &s_a);
    check(told(HEADER), "ESCAPE: the header, ENTER");
    typed(&l, "LAM\001NE2\r");
    check(told("LAM^NE2\r\nPASSWORD: "), "name echo, ctrl-A, PASSWORD");
    check(strcmp(l.user, "LANE2") == 0, "the name");
    typed(&l, "x\001y");
    check(told(""), "no echo, no editing in the password");
    check(mon_login_byte(&l, '\r') == MON_LOGIN_CHECK && strcmp(l.password, "x\001y") == 0, "CR: check");
    check(mon_login_delay_ms(&l) == 0, "the first wrong one waits nothing more");
    check(mon_login_done(&l, false) == MON_LOGIN_MORE && told("\r\n\r\nENTER "), "wrong: ENTER again");
    check(l.password[0] == '\0' && l.password[1] == '\0', "the password is wiped");
    typed(&l, "q\021LANE2\r\r");
    check(told("q_\r\nLANE2\r\nPASSWORD: ") && mon_login_delay_ms(&l) == 1000, "ctrl-Q; the second waits 1 s more");
    (void)mon_login_done(&l, false);
    s_n = 0;
    typed(&l, "\033");
    check(told("\007"), "ESCAPE at ENTER: BEL");
    typed(&l, "LANE2\r\033");
    check(told("LANE2\r\nPASSWORD: \r\nENTER "), "ESCAPE at PASSWORD");
    typed(&l, "nosuch\r\r");
    s_n = 0;
    check(mon_login_done(&l, true) == MON_LOGIN_MORE && told("\r\n\r\nENTER ") && !s_a.logged_in,
          "a user that is not there");
    typed(&l, "lane2\r\r");
    s_n = 0;
    check(mon_login_done(&l, true) == MON_LOGIN_IN && told("\r\nOK\r\n"), "OK");
    check(s_a.logged_in && strcmp(s_a.user, "LANE2") == 0 && s_a.log_in_failures == 0, "the session's user");

    mon_login_begin(&l, &s_b);
    s_n = 0;
    s_out[0] = '\0';
    for (int i = 0; i < 7; i++)
    {
        check(mon_login_tick(&l) == MON_LOGIN_MORE && told("\007\007"), "a tick: two BELs");
    }
    check(mon_login_tick(&l) == MON_LOGIN_ABORTED &&
          told("\r\n *** ABORTED BY SYSTEM ***\r\n" DATE "--EXIT--\r\n"), "the eighth: aborted");
}

static void commands(void)
{
    char why[256] = "";
    MonLogIn l;
    check(mon_session_set_user(&s_b, "LANE2") == MON_PASSWORD_OK, "the same user on a second terminal");
    (void)mon_session_set_user(NULL, "SYSTEM");
    (void)mon_session_set_user(&s_d, "OTHER"); /* not on the list: no terminal */
    (void)mon_session_serve(&s_b);
    check(mon_command_who_is_on("", why, sizeof why) == MON_COMMAND_DONE &&
          told("\r\n          1  SYSTEM\r\n===>     39  LANE2\r\n         50  LANE2\r\n"), "WHO-IS-ON");
    check(mon_command_who_is_on(" X", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && told(""),
          "WHO-IS-ON with a parameter: by name");
    check(mon_command_enter(" LANE3", why, sizeof why) == MON_COMMAND_DONE && told("\r\n"), "ENTER at @");
    (void)mon_session_serve(&s_a);
    check(mon_command_logout(" NOW", why, sizeof why) == MON_COMMAND_DONE && told(DATE "--EXIT--\r\n"),
          "LOGOUT");
    check(!s_a.logged_in && s_a.user[0] == '\0' && s_a.listed && strcmp(s_b.user, "LANE2") == 0,
          "nobody is logged in there; the other terminal of the user is as it was");
    (void)mon_session_serve(&s_b);
    (void)mon_command_who_is_on(NULL, why, sizeof why);
    check(told("\r\n          1  SYSTEM\r\n===>     39  LANE2\r\n"), "WHO-IS-ON: not there after LOGOUT");
    mon_login_begin(&l, &s_a);
    check(mon_session_set_user(&s_a, NULL) == MON_PASSWORD_OK && s_a.user[0] == '\0', "nobody, twice");
    check(told(HEADER), "a log-in on the same session after LOGOUT");
    typed(&l, "LANE3\r\r");
    check(mon_login_done(&l, true) == MON_LOGIN_IN && strcmp(s_a.user, "LANE3") == 0, "as another user");
    s_n = 0;
    s_out[0] = '\0';
}

/* A session without a terminal is not on the list: the file rights are the same. */
/* Opens by session, code (12B and 13B: ND-500); gives the error as SINTRAN III numbers it, 0 opened. */
static int open_as(MonSession *s, int code, bool nd500, int *no)
{
    (void)mon_session_serve(s);
    const int n = nd500 ? mon_file_open_nd500("(LANE2)F", "DATA", (uint8_t)code, 0)
                        : mon_file_open("(LANE2)F", "DATA", (uint8_t)code);
    if (no) *no = n;
    if (n >= 0) return 0;
    if (n == -54) return 0105;
    if (n == -78) return 0116;
    return (n <= MON_OPEN_NO_RIGHT_BASE) ? MON_OPEN_NO_RIGHT_BASE - n : n;
}

static void shut(MonSession *s)
{
    MonSession *before = mon_session_serve(s);
    for (int n = 0100; n <= 0177; n++)
    {
        const OpenFileEntry *f = mon_file_table_get(n);
        if (f && f->in_use) (void)mon_file_close(n);
    }
    (void)mon_session_serve(before);
}

/* Two sessions and one file: log-in-out-2026-12-02.md section 4, sessions-2026-12-02.md section 6. */
static void opens(MonSession *a, MonSession *b, MonSession *d, const char *what)
{
    static const int other[4][10] = {   /* holder write, read, 6, 13B (as 1); then the code */
        { 0155, 0156, 0155, 0156, 0155, 0155, 0156, 0156, 0155, 0155 },
        { 0155, 0, 0155, 0, 0155, 0155, 0, 0, 0155, 0155 },
        { 0155, 0156, 0155, 0156, 0155, 0155, 0, 0, 0155, 0155 },
        { 0155, 0, 0155, 0, 0155, 0155, 0, 0, 0155, 0155 } };
    static const int row_of[10] = { 0, 1, 0, 1, 0, 0, 2, 1, 0, 0 };
    char text[100];
    int bad = 0;
    for (int h = 0; h < 10; h++)
    {
        for (int c = 0; c < 10; c++)
        {
            if (open_as(a, h, false, NULL) != 0) bad++;
            const int got = open_as(b, c, false, NULL);
            if (got != other[row_of[h]][c])
            {
                printf("    holder %d, other %d: %03o\n", h, c, (unsigned)got);
                bad++;
            }
            shut(b);
            shut(a);
        }
    }
    snprintf(text, sizeof text, "%s: holder and opener, all codes", what);
    check(bad == 0, text);
    /* ND-500: 13B holds as 1 and reads, 12B writes, 11B holds nothing */
    check(open_as(a, 11, true, NULL) == 0 && open_as(b, 1, true, NULL) == 0 &&
          open_as(d, 10, true, NULL) == 0155 && open_as(d, 11, true, NULL) == 0, "13B and 12B beside 13B");
    shut(a); shut(b); shut(d);
    check(open_as(a, 9, true, NULL) == 0 && open_as(b, 0, false, NULL) == 0, "an ND-500 11B holds nothing");
    shut(a); shut(b);
    check(open_as(a, 9, false, NULL) == 0 && open_as(b, 1, false, NULL) == 0156, "an ND-100 11B holds");
    shut(a); shut(b);
    /* own opens */
    bad = 0;
    for (int h = 0; h < 10; h++)
    {
        const bool reads = row_of[h] == 1;
        for (int c = 0; c < 10; c++)
        {
            const bool rc = c == 1 || c == 3;
            const int want = (c == 6 || c == 7 || (rc && reads)) ? 0 : rc ? 0116 : 0105;
            if (open_as(a, h, false, NULL) != 0 || open_as(a, c, false, NULL) != want) bad++;
            shut(a);
        }
    }
    check(bad == 0, "the own file again, all codes");
    /* who opened last decides between you and another */
    int n = -1;
    check(open_as(a, 1, false, NULL) == 0 && open_as(d, 1, false, &n) == 0 &&
          (mon_file_close(n) == 0) && open_as(d, 2, false, NULL) == 0105 &&
          open_as(b, 2, false, NULL) == 0155 && open_as(a, 2, false, NULL) == 0155, "the last opener");
    check(open_as(d, 6, false, NULL) == 0 && open_as(d, 3, false, NULL) == 0116 &&
          open_as(b, 1, false, NULL) == 0156 && open_as(b, 6, false, NULL) == 0, "6 makes the file common");
    shut(a); shut(b); shut(d);
    check(open_as(b, 0, false, NULL) == 0, "free after the last close");
    shut(b);
}

typedef struct { char name[40]; char args[40]; MonSession *served; int calls; } Started;

static int note_start(void *host, const char *name, const char *args)
{
    Started *st = host;
    (void)snprintf(st->name, sizeof st->name, "%s", name);
    (void)snprintf(st->args, sizeof st->args, "%s", args);
    st->served = mon_session();
    st->calls++;
    return 0;
}

static int note_exec(void *host, void *cpu, void *machine, const char *path, const char *args)
{
    (void)cpu;
    (void)machine;
    const char *slash = strrchr(path, '/');
    return note_start(host, slash ? slash + 1 : path, args);
}

/* Two sessions each start a program from a program: each host gets its own; records by session. */
static void starts(void)
{
    static Started of_a, of_b;
    const MonSessionHooks ha = { &of_a, note_exec, NULL, note_start }, hb = { &of_b, note_exec, NULL, note_start };
    mon_session_set_hooks(&s_a, &ha);
    mon_session_set_hooks(&s_b, &hb);
    MonContext c;
    (void)mon_session_serve(&s_a);
    mon_program_load(MON_CPU_ND100, "PA", 1);
    (void)mon_session_serve(&s_b);
    mon_program_load(MON_CPU_ND500, "PB", 0);
    (void)mon_session_serve(&s_a);
    memset(&c, 0, sizeof c);
    c.session = &s_a;
    check(mon_command_line_nd100(&c, "AFTERA X", 0, "70B") == MON_SUCCESS && c.program_ended &&
          strcmp(of_a.name, "AFTERA") == 0 && strcmp(of_a.args, " X") == 0 && of_a.served == &s_a &&
          of_b.calls == 0, "an ND-100 program of a starts AFTERA with a's host");
    (void)mon_session_serve(&s_b);
    memset(&c, 0, sizeof c);
    c.session = &s_b;
    check(mon_command_line_nd100(&c, "AFTERB", 0, "70B") == MON_SUCCESS && c.program_ended &&
          strcmp(of_b.name, "AFTERB") == 0 && of_b.served == &s_b && of_a.calls == 1,
          "and one of b AFTERB with b's host");
    check(strcmp(mon_program()->name, "PB") == 0, "b's program record");
    (void)mon_session_serve(&s_a);
    check(strcmp(mon_program()->name, "PA") == 0, "a's program record");
    /* a caller kept under another program */
    check(mon_program_push() == 0 && mon_program()->name[0] == '\0', "push: an empty record");
    mon_program_load(MON_CPU_ND100, "PA2", 1);
    (void)mon_session_serve(&s_b);
    check(mon_program_pop() == -1 && strcmp(mon_program()->name, "PB") == 0, "b has none kept");
    (void)mon_session_serve(&s_a);
    check(mon_program_pop() == 0 && strcmp(mon_program()->name, "PA") == 0, "pop: a's caller is back");
    unsigned k = 0;
    while (mon_program_push() == 0) k++;
    check(k == MON_PROGRAM_DEPTH, "no more than MON_PROGRAM_DEPTH");
    while (mon_program_pop() == 0) k--;
    check(k == 0 && strcmp(mon_program()->name, "PA") == 0, "all back");
    mon_session_set_hooks(&s_a, NULL);
    mon_session_set_hooks(&s_b, NULL);
}

#ifndef _WIN32
/* A FIFO is refused at once, whatever the code; nobody reads or writes it. */
static void fifos(void)
{
    char path[200], why[300];
    uint8_t *p = NULL;
    size_t n = 0;
    (void)snprintf(path, sizeof path, "%s/LANE2/PIPE.DATA", s_root);
    check(mkfifo(path, 0600) == 0, "a FIFO");
    (void)mon_session_serve(&s_a);
    (void)alarm(10);   /* a wait in an open ends the test */
    int bad = 0;
    for (int c = 0; c < 10; c++)
    {
        if (mon_file_open("(LANE2)PIPE", "DATA", (uint8_t)c) != MON_OPEN_NOT_PLAIN) bad++;
    }
    check(bad == 0, "no code opens it");
    check(mon_file_open("(LANE2)PIP", "DATA", 1) == MON_OPEN_NOT_PLAIN, "nor a shortened name");
    check(mon_file_open("\"(LANE2)PIPE\"", "DATA", 0) == MON_OPEN_NOT_PLAIN, "nor a name in quotes");
    check(mon_file_host_load(path, 1000, &p, &n) != 0 && mon_file_host_append(path, 0, (const uint8_t *)"x", 1, why, sizeof why) != 0,
          "the host reads and appends nothing");
    (void)unlink(path);
    /* a FIFO as the side file: the open stops, it is not taken as no side file */
    (void)snprintf(path, sizeof path, "%s/LANE2/F.DATA.xat", s_root);
    (void)unlink(path);
    check(mkfifo(path, 0600) == 0 && mon_file_open("(LANE2)F", "DATA", 1) == MON_OPEN_SIDE_FILE_BAD, "a FIFO as .xat");
    (void)unlink(path);
    (void)alarm(0);
}
#endif

static void files(void)
{
    char path[200];
    (void)snprintf(path, sizeof path, "%s/LANE2", s_root);
    (void)mkdir(path, 0700);
    (void)snprintf(path, sizeof path, "%s/OTHER", s_root);
    (void)mkdir(path, 0700);
    (void)snprintf(path, sizeof path, "%s/LANE2/F.DATA", s_root);
    FILE *f = fopen(path, "w");
    if (f != NULL)
    {
        (void)fputs("x", f);
        (void)fclose(f);
    }
    int n = -1;
    for (int listed = 0; listed < 2; listed++)
    {
        MonSession *s = listed ? &s_a : &s_d;
        (void)mon_session_set_user(s, "OTHER");
        (void)mon_session_serve(s);
        check(s->listed == (listed != 0) && mon_file_open("(LANE2)F", "DATA", ACCESS_SEQ_WRITE) < 0,
              "OTHER may not write LANE2's file, with and without a terminal");
        n = mon_file_open("(LANE2)F", "DATA", ACCESS_SEQ_READ);
        check(n >= 0 && mon_file_close(n) == 0, "and may read it");
        (void)mon_session_set_user(s, "LANE2");
        n = mon_file_open("F", "DATA", ACCESS_SEQ_WRITE);
        check(n >= 0 && mon_file_close(n) == 0, "LANE2 may write it");
    }
    (void)mon_session_set_user(&s_b, "LANE2");
    opens(&s_a, &s_b, &s_d, "b has a terminal");
    opens(&s_a, &s_d, &s_b, "d has none");
    mon_session_end(&s_d);
    uint8_t e[64];
    char why[200];
    (void)mon_session_serve(&s_a);
    n = mon_open_terminal_scratch_file();
    check(n == 64 && mon_file_object_entry(n, e, why, sizeof why) == 0 && e[56] == 0377 && e[57] == 0377 &&
          e[58] == 0377 && e[59] == 0377, "41B of an empty scratch file: last byte 37777777777B");
}

static int change(const char *params, const char *old_text, const char *new_text)
{
    char why[256];
    MonPasswordJob job;
    int rc = mon_command_change_password(params, old_text, new_text, &job, why, sizeof why);
    if (rc == MON_COMMAND_ASK)
    {
        (void)fputs(why, stdout);
        (void)strncat(s_out, why, sizeof s_out - strlen(s_out) - 1u);
        return rc;
    }
    if (rc != MON_COMMAND_CHECK)
    {
        return rc;
    }
    mon_command_password_work(&job);
    return mon_command_password_done(&job, why, sizeof why);
}

static int right(const char *user, const char *text)
{
    MonPasswordValues v;
    return mon_password_read(user, &v, NULL, 0) == MON_PASSWORD_OK && mon_password_check(text, &v) == MON_PASSWORD_OK;
}

static void passwords(void)
{
    char why[256];
    (void)mon_session_serve(&s_b); /* LANE2 */
    check(change("", NULL, NULL) == MON_COMMAND_ASK && told("OLD PASSWORD: "), "asks for the old one");
    check(change("", "", NULL) == MON_COMMAND_ASK && told("NEW PASSWORD: "), "asks for the new one");
    check(change("", "", " TIGER42 Z") == MON_COMMAND_DONE && told("") && right("LANE2", "tiger42"),
          "done: leading spaces passed, ends at a space");
    check(change(" TIGER42", NULL, NULL) == MON_COMMAND_ASK && told("NEW PASSWORD: "), "the old one given");
    check(change(" NOPE,XX", NULL, NULL) == MON_COMMAND_DONE && told("\r\nWRONG PASSWORD\r\n") &&
          right("LANE2", "TIGER42"), "wrong: the text, nothing stored");
    check(change(" TIGER42,A`B{", NULL, NULL) == MON_COMMAND_DONE && told(""), "two parameters");
    check(right("LANE2", "A@B[") && right("LANE2", "a@b{") && !right("LANE2", "A`B{"),
          "140B is folded by CHANGE-PASSWORD and not by the log-in");
    check(change(" A@B[ X", NULL, NULL) == MON_COMMAND_NOT_SUPPORTED, "a space between: by name");
    check(change("", "A@B[", "") == MON_COMMAND_DONE && right("LANE2", ""), "an empty new one: none");
    check(change(" ,ORANGE", NULL, NULL) == MON_COMMAND_DONE && right("LANE2", "ORANGE"), "empty old one, comma");

    check(mon_command_clear_password(" OTHER", why, sizeof why) == MON_COMMAND_DONE &&
          told("\r\nYOU ARE NOT AUTHORIZED TO DO THIS\r\n"), "CLEAR-PASSWORD by LANE2");
    check(mon_command_clear_password("", why, sizeof why) == MON_COMMAND_DONE &&
          told("\r\nYOU ARE NOT AUTHORIZED TO DO THIS\r\n"), "the same with no parameter");
    (void)mon_session_serve(NULL); /* SYSTEM */
    check(mon_command_clear_password("", why, sizeof why) == MON_COMMAND_ASK &&
          strcmp(why, "USER NAME: ") == 0, "SYSTEM is asked");
    check(mon_command_clear_password(" LANE", why, sizeof why) == MON_COMMAND_DONE &&
          told("\r\nAMBIGUOUS USER NAME\r\n"), "two users fit");
    check(mon_command_clear_password(" NOSUCH", why, sizeof why) == MON_COMMAND_DONE &&
          told("\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n"), "no such user");
    check(mon_command_clear_password(" OTH", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED, "a short name: by name");
    check(mon_command_clear_password(" PACK-ONE:lane2", why, sizeof why) == MON_COMMAND_DONE && told("") &&
          right("LANE2", ""), "cleared");
}

int main(void)
{
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_sessions_XXXXXX");
    if (mkdtemp(s_root) == NULL)
    {
        return 2;
    }
    (void)snprintf(s_path, sizeof s_path, "%s/USERS.JSON", s_root);
    mon_config_set_sintran_root(s_root);
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    users_file();
    list();
    log_in();
    commands();
    starts();
    files();
#ifndef _WIN32
    fifos();
#endif
    passwords();
    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", s_root);
    if (system(cmd) != 0)
    {
        s_failed++;
    }
    printf("sessions: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
