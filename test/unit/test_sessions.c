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

#include "mon.h"
#include "mon_calling.h"
#include "mon_clock.h"
#include "mon_command.h"
#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_login.h"
#include "mon_session.h"
#include "mon_nd500_state.h"
#include "mon_batch.h"
#include "mon_device_records.h"
#include "mon_terminal_input.h"
#include "mon_terminal_state.h"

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
    check(mon_session_add(&s_c, 0) == 36 && s_c.background_no == 4,
          "0: the first terminal free, 44B (the pack has no 11B, 42B, 43B); the background number of terminal 50 is not given again");
    check(mon_session_add(&s_a, 50) == 50 && s_a.background_no == 2, "terminal 50 has its own again");
    mon_session_remove(&s_c);
    check(mon_session_add(&s_d, 0) == 36 && s_d.background_no == 4, "a number is free again after remove");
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

/* The date line and the version line alone, for a host that prints them at boot (sintranx D15):
 * the same bytes mon_login_begin prints between its first CR LF and the blank line before ENTER. */
static void boot_header(void)
{
    mon_login_print_header(&s_a);
    check(told(DATE " SINTRAN III - VSX/500 L\r\n"), "mon_login_print_header: the date line, the version line");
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

    /* SET-UNAVAILABLE DOWN FOR MAINT.$AT 11:30$: ESCAPE on terminal 39 answers the text, no header
     * (nd-lang docs/measurements/log-in-out-2026-12-02.md); terminal 1 logs in as before */
    mon_system()->unavailable = true;
    (void)snprintf(mon_system()->unavailable_text, sizeof mon_system()->unavailable_text, "DOWN FOR MAINT.$AT 11:30$");
    mon_login_begin(&l, &s_b);
    check(told("SYSTEM UNAVAILABLE\r\nDOWN FOR MAINT.\r\nAT 11:30\r\n") && !s_b.logging_in, "unavailable: the text");
    typed(&l, "LANE2\r\033");
    check(told("SYSTEM UNAVAILABLE\r\nDOWN FOR MAINT.\r\nAT 11:30\r\n"), "unavailable: ESCAPE again, no echo");
    check(mon_login_tick(&l) == MON_LOGIN_ABORTED && told(""), "unavailable: the tick frees the terminal");
    mon_login_begin(&l, &mon_system()->console);
    check(told(HEADER), "unavailable: terminal 1 gets the log-in");
    mon_system()->console.logging_in = false;
    mon_system()->unavailable = false;
    mon_system()->unavailable_text[0] = '\0';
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
    /* LOGOUT through 70B from an ND-100 program (nd-lang probe MPBS, UE-LOGIN-C03's line, lane 2, SYSTEM, the
     * first program of the log-in, docs/measurements/lane-b-round7-2026-12-14.md section 5): the time line and
     * --EXIT--, the call did not come back and the terminal was logged out; the other terminal as it was */
    {
        MonContext c;
        memset(&c, 0, sizeof c);
        c.session = &s_a;
        (void)mon_session_serve(&s_a);
        mon_program_load(MON_CPU_ND100, "MPBS", 1);
        s_n = 0;
        s_out[0] = '\0';
        check(mon_command_line_nd100(&c, "LOGOUT", 1, "70B") == MON_SUCCESS && c.program_ended &&
              told(DATE "--EXIT--\r\n"), "MPBS: LOGOUT through 70B prints the time and --EXIT--, the program ends");
        check(!s_a.logged_in && s_a.user[0] == '\0' && strcmp(s_b.user, "LANE2") == 0,
              "MPBS: that terminal is logged out, the other is as it was");
        mon_login_begin(&l, &s_a);
        (void)told(HEADER);
        typed(&l, "LANE3\r\r");
        check(mon_login_done(&l, true) == MON_LOGIN_IN, "MPBS: a log-in again after it");
    }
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

/* ---- 44B, 241B, 242B, 330B from an ND-100 program: sessions-2026-12-02.md section 4, probe MONUS ---- */
static uint16_t s_mem[65536];
static uint16_t get_word(void *cpu, uint16_t at) { (void)cpu; return s_mem[at]; }
static void put_word(void *cpu, uint16_t at, uint16_t v) { (void)cpu; s_mem[at] = v; }

static MonContext s_ctx;
static MonNd100 s_cpu;
static int s_keep_mem; /* 1: call() leaves s_mem as the test set it */

/* The name with its apostrophe at 100B, the project password (empty) at 200B, 22 or 32 words at 300B. */
static void call(MonSession *s, uint32_t no, const char *name, uint16_t a, uint16_t t)
{
    size_t i;
    memset(&s_ctx, 0, sizeof s_ctx);
    memset(&s_cpu, 0, sizeof s_cpu);
    if (s_keep_mem)
    {
        s_cpu.read_word = get_word;
        s_cpu.write_word = put_word;
        s_cpu.skip = -1;
        s_cpu.a = a;
        s_cpu.t = t;
        s_ctx.mon_number = no;
        s_ctx.session = s;
        (void)mon_session_serve(s);
        (void)mon_nd100_dispatch(&s_ctx, &s_cpu);
        return;
    }
    memset(s_mem, 0, sizeof s_mem);
    for (i = 0; i <= strlen(name); i++)
    {
        const uint16_t ch = name[i] != '\0' ? (uint16_t)(uint8_t)name[i] : 047u;
        s_mem[0100u + i / 2u] |= (i & 1u) != 0u ? ch : (uint16_t)(ch << 8u);
    }
    s_mem[0200] = 047u << 8u;
    for (i = 0; i < 32u; i++)
    {
        s_mem[0300u + i] = 0125252u;
    }
    s_cpu.read_word = get_word;
    s_cpu.write_word = put_word;
    s_cpu.skip = -1;
    s_cpu.x = 0100u;
    s_cpu.a = a;
    s_cpu.t = t;
    s_ctx.mon_number = no;
    s_ctx.session = s;
    (void)mon_session_serve(s);
    (void)mon_nd100_dispatch(&s_ctx, &s_cpu);
}

static int answered(int skip, uint16_t a)
{
    const int ok = !s_ctx.halt_requested && s_cpu.skip == skip && s_cpu.a == a;
    if (!ok)
    {
        printf("got skip %d A %o halt %s\n", s_cpu.skip, s_cpu.a, s_ctx.halt_requested ? s_ctx.halt_reason : "-");
    }
    return ok;
}

/* The words of the buffer, all but `but` (-1: all), are as they were. */
static int untouched(int but)
{
    int i;
    for (i = 0; i < 32; i++)
    {
        if (i != but && s_mem[0300 + i] != 0125252u)
        {
            return 0;
        }
    }
    return 1;
}

/* 241B with a project password: the name at 100B, the project password (text, an apostrophe added)
 * at 200B, or t 100B for the same text as the name (as 17 installation programs call it). */
static void call_241_project(MonSession *s, const char *name, uint16_t a, const char *project, uint16_t t)
{
    size_t i;
    memset(s_mem, 0, sizeof s_mem);
    for (i = 0; i <= strlen(name); i++)
    {
        const uint16_t ch = name[i] != '\0' ? (uint16_t)(uint8_t)name[i] : 047u;
        s_mem[0100u + i / 2u] |= (i & 1u) != 0u ? ch : (uint16_t)(ch << 8u);
    }
    for (i = 0; i <= strlen(project); i++)
    {
        const uint16_t ch = project[i] != '\0' ? (uint16_t)(uint8_t)project[i] : 047u;
        s_mem[0200u + i / 2u] |= (i & 1u) != 0u ? ch : (uint16_t)(ch << 8u);
    }
    memset(&s_ctx, 0, sizeof s_ctx);
    memset(&s_cpu, 0, sizeof s_cpu);
    s_cpu.read_word = get_word;
    s_cpu.write_word = put_word;
    s_cpu.skip = -1;
    s_cpu.x = 0100u;
    s_cpu.a = a;
    s_cpu.t = t;
    s_ctx.mon_number = 0241;
    s_ctx.session = s;
    (void)mon_session_serve(s);
    (void)mon_nd100_dispatch(&s_ctx, &s_cpu);
}

static void user_calls(void)
{
    MonSession s, at_enter, idle;
    MonSession *before = mon_session();
    MonLogIn l;
    FILE *f = fopen(s_path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\"},{\"name\":\"RT\"},{\"name\":\"LANE2\"},"
                "{\"name\":\"LANE3\",\"password\":\"w\"}]}", f);
    (void)fclose(f);
    mon_session_init(&s);
    mon_session_init(&at_enter);
    mon_session_init(&idle);
    s.console = at_enter.console = idle.console = &s_io;
    check(mon_session_set_user(&s, "LANE2") == MON_PASSWORD_OK && mon_session_add(&s, 60) == 60 &&
          mon_session_add(&at_enter, 61) == 61 && mon_session_add(&idle, 62) == 62, "the sessions");

    call(&s, 044, "SYSTEM", 0300, 0);
    check(answered(0, 025) && untouched(-1), "44B by LANE2 of SYSTEM: 025B");
    call(&s, 044, "", 0300, 0);
    check(answered(0, 045) && untouched(-1), "44B, an empty name: 045B");
    call(&s, 044, "LANE", 0300, 0);
    check(answered(0, 045) && untouched(-1), "44B, two users fit: 045B");
    call(&s, 044, "NOSUCH", 0300, 0);
    check(answered(0, 047) && untouched(-1), "44B, no such user: 047B");
    call(&s, 044, "LANE2", 0300, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "44B") != NULL &&
              strstr(s_ctx.halt_reason, "directory_index") != NULL && untouched(-1),
          "44B, a user with no indexes in USERS.JSON stops by name, the key named");

    /* An RT program (lane 2, NOTIS lane row RT44, MON lane low boot 767, ~/mlow-keep/b767-emulator.err): RT RT44 by
     * SYSTEM, its 44B of "SYSTEM'" and of "RT'" both took the skip return with the entry, "NOSUCH'" P+1 with 047B.
     * An RT program has user RT's rights (mon_session_rights_user), whatever user its session holds (GUEST in
     * sintranx). Here SYSTEM's entry stops by name (no indexes in this USERS.JSON): that is past the 025B check. */
    {
        MonRtProgram rt;
        MonRtProgram *rt_before = s.rt_program;
        memset(&rt, 0, sizeof rt);
        s.rt_program = &rt;
        check(strcmp(mon_session_rights_user(&s), "RT") == 0, "an RT session has user RT's rights");
        call(&s, 044, "SYSTEM", 0300, 0);
        check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "directory_index") != NULL,
              "44B from an RT program (session user LANE2) of SYSTEM: no 025B, the entry is looked up");
        call(&s, 044, "RT", 0300, 0);
        check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "directory_index") != NULL,
              "44B from an RT program of RT: the entry is looked up");
        call(&s, 044, "NOSUCH", 0300, 0);
        check(answered(0, 047) && untouched(-1), "44B from an RT program, no such user: 047B");
        s.rt_program = rt_before;
        check(strcmp(mon_session_rights_user(&s), "LANE2") == 0, "a terminal session has its own user's rights");
    }

    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(0, 025), "241B by LANE2: 025B");
    check(mon_session_set_user(&s, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "242B with no 241B: skip, A as loaded");
    call(&s, 0242, "", 047, 0);
    check(answered(1, 047), "242B leaves A as loaded on the skip (lane 2, boot 33: A 047 in, 047 out; the 2026-12-02 \"A 0\" had A 0 in)");
    call(&s, 0241, "NOSUCH", 0, 0200);
    check(answered(0, 047), "241B, no such user: 047B");
    /* nd-lang probe M2NU on lane 2 (2026-12-22), as SYSTEM: RON' gave RONNY and SYS' SYSTEM (skip, A 0 and 2),
     * PACK-ONE:RONNY' RONNY, R' (the start of RONNY and RT) 045B, (PACK-ONE:RONNY)' 021B. */
    call(&s, 0241, "SYS", 0, 0200);
    check(answered(1, 2) && strcmp(s.user, "SYSTEM") == 0,
          "241B SYS, the start of SYSTEM: skip, 2 (M2NU B)");
    call(&s, 0241, "LANE2X", 0, 0200);
    check(answered(0, 047), "241B, a name longer than a user's: 047B");
    call(&s, 0241, "PACK-ONE:LANE2", 0, 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0,
          "241B PACK-ONE:LANE2: skip, 0, LANE2 (M2NU C)");
    call(&s, 0242, "", 5, 0);
    call(&s, 0241, "LANE", 0, 0200);
    check(answered(0, 045) && strcmp(s.user, "SYSTEM") == 0,
          "241B, the start of two users: 045B (M2NU D)");
    /* "(" and the other bytes FLPAR kind U turns away: 021B at P+1, the user unchanged. Measured: (PACK-ONE:RONNY)'
     * gave 021B (M2NU). Carved: SUSCN (L07 006-S3FS) copies the name with 031075B (106412B) and calls FLPAR 046231B
     * with A 043334B (kind "SU") at 106416B-106420B, the same call MUIDI (213B) makes at 105102B-105104B; FLPAR's
     * kind U loop (046466B-046471B) sends every byte outside letters, digits, "-", "'" and ":" to 021B. 241B has
     * no REMCH step, so "." is one of those bytes here. */
    static const char *const kind_u_021[] = {"(PACK-ONE:LANE2)", "(PACK-ONE:RONNY)", "LA@NE2", "LA;NE2", "LA*NE2",
                                             "LA)NE2", "LA\"NE2", "LA.NE2"};
    for (size_t k = 0; k < sizeof kind_u_021 / sizeof kind_u_021[0]; k++) {
        char what[96];
        call(&s, 0241, kind_u_021[k], 0, 0200);
        snprintf(what, sizeof what, "241B %s: 021B at P+1, the user unchanged (FLPAR kind U; M2NU)", kind_u_021[k]);
        check(answered(0, 021) && !s_ctx.halt_requested && strcmp(s.user, "SYSTEM") == 0, what);
    }
    call(&s, 0241, "LANE2", 1, 0200);
    check(answered(0, 060) && strcmp(s.user, "SYSTEM") == 0, "241B, wrong word: 060B");
    call(&s, 0241, "RT", 0, 0200);
    check(answered(1, 1) && strcmp(s.user, "RT") == 0, "241B to RT: 1");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "242B: SYSTEM again");
    call(&s, 0241, "SYSTEM", 0, 0200);
    check(answered(1, 2), "241B to SYSTEM: 2");
    call(&s, 0241, "lane2", 0, 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0, "241B to lane2: 0, the user is LANE2");
    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(0, 025), "241B after a NewUser to LANE2: 025B");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "242B after two 241B: the user logged in");

    /* A project password, no background accounting: nd-lang
     * docs/measurements/moncall-241b-project-password-2026-12-09.md, probe MONNP */
    call_241_project(&s, "SYSTEM", 0, "", 0100);
    check(answered(1, 2) && strcmp(s.user, "SYSTEM") == 0, "241B SYSTEM, T the name's own text: 2");
    call(&s, 0242, "", 5, 0);
    call_241_project(&s, "SYSTEM", 0, "XYZ", 0200);
    check(answered(1, 2), "241B SYSTEM, project password XYZ: 2");
    call(&s, 0242, "", 5, 0);
    call_241_project(&s, "LANE2", 0, "XYZ", 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0, "241B LANE2, project password XYZ: 0, the user is LANE2");
    call(&s, 0242, "", 5, 0);
    call_241_project(&s, "LANE2", 1, "XYZ", 0200);
    check(answered(0, 060) && strcmp(s.user, "SYSTEM") == 0, "241B LANE2, wrong word, project password XYZ: 060B");
    call_241_project(&s, "NOSUCH", 0, "XYZ", 0200);
    check(answered(0, 047), "241B NOSUCH, project password XYZ: 047B");
    call_241_project(&s, "RT", 0, "XYZ", 0200);
    check(answered(1, 1) && strcmp(s.user, "RT") == 0, "241B RT, project password XYZ: 1");
    call(&s, 0242, "", 5, 0);
    call_241_project(&s, "LANE2", 0, "ABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJ", 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0, "241B LANE2, a project password of 40 letters: 0");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "242B after the project-password calls");
    call_241_project(&s, "RT", 0, "XYZ", 0200);
    call_241_project(&s, "LANE2", 0, "XYZ", 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0, "241B by RT after a NewUser to RT: 0, the user is LANE2");
    call(&s, 0242, "", 5, 0);
    call_241_project(&s, "RT", 0, "XYZ", 0200);
    call_241_project(&s, "system", 0, "XYZ", 0200);
    check(answered(1, 2) && strcmp(s.user, "SYSTEM") == 0,
          "241B to SYSTEM by RT after a NewUser to RT: skip, 2 (M2NU E then F)");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "242B: SYSTEM again");
    /* A second 241B after a 242B (new-planc lane2-commands/M2NV.cmds, probe M2NU, lane-2 boot 15, 2026-12-25), as
     * SYSTEM, RONNY there being LANE2 here: RT skip 1, RONNY skip 0, 242B skip 0, RONNY skip 0, RT 025B, 242B skip 0.
     * The answers only: which user each 242B went back to was not read (the probe's 214B was given the buffer as the
     * user index and answered 250B), so the user after a 242B is not checked here. */
    call(&s, 0241, "RT", 0, 0200);
    check(answered(1, 1), "M2NV E: 241B to RT: skip, 1");
    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(1, 0), "M2NV H: 241B to LANE2 by RT after a NewUser to RT: skip, 0");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5), "M2NV O: 242B: skip, A as loaded");
    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(1, 0), "M2NV H: 241B to LANE2 after the 242B: skip, 0");
    call(&s, 0241, "RT", 0, 0200);
    check(answered(0, 025), "M2NV E: 241B to RT by LANE2: 025B");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5), "M2NV O: 242B: skip, A as loaded");
    check(mon_session_set_user(&s, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM for the cases below");
    s.old_user[0] = '\0';
    /* Two 241B and one 242B as SYSTEM (nd-lang probe M2NW, MON lane low's boot 23, 2026-12-25, WSL
     * ~/mlow-keep/b23-*): 241B RT skip, 241B RONNY skip, then 242B went back to SYSTEM, not to RT (LIST-FILES
     * printed SYSTEM's QQNW1 again only after it). LANE2 stands in for RONNY, a user the test root has. */
    call(&s, 0241, "RT", 0, 0200);
    check(answered(1, 1) && strcmp(s.user, "RT") == 0, "M2NW 2: 241B RT as SYSTEM");
    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0, "M2NW 4: a second 241B");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "SYSTEM") == 0, "M2NW 6: 242B goes back to SYSTEM, the user logged in");
    check(mon_session_set_user(&s, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
    s.old_user[0] = '\0';
    /* A NewUser, then the program stopped by ESCAPE with no OldUser (MON lane low boot 761, row new-planc
     * tools/image/lane2-commands/MLB-NUAB2.cmds, WSL ~/mlow-keep/b761-transcript.txt, BUGS M260): PMONUS key H, 241B
     * to RT, took the skip with A 1; ESCAPE gave USER BREAK AT 4B; WHO-IS-ON then showed terminal 1 as RT. */
    call(&s, 0241, "RT", 0, 0200);
    check(answered(1, 1) && strcmp(s.user, "RT") == 0, "NUAB2 H: 241B RT as SYSTEM");
    {
        MonSession* was = mon_system()->serving;
        mon_system()->serving = &s;
        memset(&s_ctx, 0, sizeof s_ctx);
        s_ctx.session = &s;
        mon_end_program_user_break(&s_ctx);
        mon_system()->serving = was;
    }
    check(s_ctx.halt_requested && s_ctx.user_break && strcmp(s.user, "RT") == 0,
          "NUAB2: a program stopped by ESCAPE after a 241B leaves the session user RT (boot 761)");
    check(mon_session_set_user(&s, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM after NUAB2");
    s.old_user[0] = '\0';
    /* logged in as RT (nd-lang lane2-commands/M2NUR.cmds, probe M2NU on lane 2): LANE2 and RT taken, SYSTEM 025B */
    check(mon_session_set_user(&s, "RT") == MON_PASSWORD_OK, "logged in as RT");
    s.old_user[0] = '\0';
    call(&s, 0241, "SYSTEM", 0, 0200);
    check(answered(0, 025) && strcmp(s.user, "RT") == 0,
          "241B to SYSTEM by a program logged in as RT: 025B (M2NUR F)");
    call(&s, 0241, "RT", 0, 0200);
    check(answered(1, 1) && strcmp(s.user, "RT") == 0,
          "241B to RT, logged in as RT: skip, 1 (M2NUR E)");
    call(&s, 0241, "LANE2", 0, 0200);
    check(answered(1, 0) && strcmp(s.user, "LANE2") == 0,
          "241B to LANE2, logged in as RT: skip, 0 (M2NUR H)");
    call(&s, 0242, "", 5, 0);
    check(answered(1, 5) && strcmp(s.user, "RT") == 0, "242B: RT again");
    check(mon_session_set_user(&s, "LANE2") == MON_PASSWORD_OK, "back to LANE2");

    call(&s, 0330, "", 0300, 62);
    check(answered(1, 0) && s_mem[0311] == 0177777u && untouched(9), "330B, nobody logged in: word 9 only");
    mon_login_begin(&l, &at_enter);
    call(&s, 0330, "", 0300, 61);
    check(answered(0, 062) && untouched(-1), "330B of a terminal at ENTER: 062B");
    call(&s, 0330, "", 0300, 60);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "330B") != NULL, "330B of a terminal with a user stops by name");
    call(&s, 0330, "", 0300, 3);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "330B") != NULL, "330B of no terminal stops by name");
    mon_session_remove(&s);
    mon_session_remove(&at_enter);
    mon_session_remove(&idle);
    (void)mon_session_serve(before);
    s_n = 0;
}

/* One byte A typed */
static int s_a_left = 1;
static int one_a(void *c)
{
    (void)c;
    return s_a_left-- > 0 ? 'A' : -1;
}
static bool one_there(void *c)
{
    (void)c;
    return s_a_left > 0;
}
static size_t one_waiting(void *c, uint8_t *out, size_t max)
{
    (void)c;
    if (s_a_left > 0 && max > 0)
    {
        out[0] = 'A';
    }
    return s_a_left > 0 ? 1u : 0u;
}

static size_t none_waiting(void *c, uint8_t *out, size_t max)
{
    (void)c;
    (void)out;
    (void)max;
    return 0;
}

/* The terminals of the system: the lane-2 pack's list, a host's own, and what the calls say of the
 * numbers (nd-lang probe MONTN, run at terminal 47B). */
static void terminals(void)
{
    static const uint16_t order[] = {36, 37, 38, 39, 48, 49, 50, 51, 52, 53, 54, 55, 7, 15, 42, 43, 44, 45, 46, 47,
                                     56, 57, 58, 59, 60, 61, 62, 63, 544, 545, 546, 547, 548, 549, 550, 551, 552,
                                     553, 554};
    static MonSession t[40], tad;
    MonSession *before = mon_session();
    char why[100] = "";
    unsigned n = 0;
    while (mon_system()->sessions != &mon_system()->console)
    {
        mon_session_remove(mon_system()->sessions);
    }
    for (unsigned i = 0; i < 40; i++)
    {
        mon_session_init(&t[i]);
        t[i].console = &s_io;
    }
    mon_session_init(&tad);
    while (n < 39 && mon_session_add(&t[n], 0) == order[n])
    {
        n++;
    }
    check(n == 39, "0 gives the pack's terminals in terminal order");
    check(mon_session_add_why(&t[39], 0, why, sizeof why) == 0 && strstr(why, "free") != NULL,
          "none free is refused; a TAD is not given");
    check(mon_session_add(&tad, 01400) == 01400, "a TAD is given by its number");
    mon_session_remove(&tad);
    check(mon_session_add_why(&tad, 2, why, sizeof why) == 0 && strstr(why, "no terminal 2") != NULL,
          "2, the error device, is refused");
    check(is_terminal(1) && is_terminal(01411) && is_terminal(077) && !is_terminal(2) && !is_terminal(011) &&
          !is_terminal(01412) && !is_terminal(02000), "is_terminal follows the list");

    for (unsigned i = 0; i < 39; i++)
    {
        if (i != 3)
        {
            mon_session_remove(&t[i]);
        }
    }
    MonSession *s = &t[3];
    check(s->terminal_no == 047 && mon_session_set_user(s, "SYSTEM") == MON_PASSWORD_OK, "terminal 47B");
    ConsoleIO io = s_io;
    io.peek_waiting = none_waiting;   /* with no peek_waiting 66B and 313B stop by name (BUGS.md M7) */
    s->console = &io;
    call(s, 066, "", 0, 047);
    check(answered(1, 0), "66B of the own number");
    call(s, 017, "", 52, 047);
    check(answered(1, 52) && mon_terminal_type_free(s->terminal_no) == 52, "17B of the own number, ND-100");
    call(s, 016, "", 0, 047);
    check(answered(1, 52), "16B of the own number: the own terminal");
    call(s, 016, "", 0, 044);
    check(answered(1, 0), "16B of another terminal nobody uses: 0");
    call(s, 016, "", 0, 011);
    check(answered(0, 033), "16B of a number with no device: 033B");
    call(s, 066, "", 0, 061);
    check(answered(1, 0), "66B of another terminal: 0");
    call(s, 066, "", 0, 011);
    check(answered(0, 0240), "66B of 11B: 240B");
    s_n = 0;
    call(s, 2, "", '*', 047);
    check(s_n == 1 && told("*"), "2B of the own number writes to the own terminal");
    call(s, 2, "", '*', 044);
    check(answered(0, 5) && s_n == 0, "2B of another terminal: 5");
    call(s, 2, "", '*', 01040);
    check(answered(0, 5) && s_n == 0, "2B of a terminal above 77B: 5");
    call(s, 2, "", '*', 011);
    check(answered(0, 0123), "2B of 11B: 123B");
    call(s, 1, "", 0, 046);
    check(answered(0, 5), "1B of another terminal: 5");
    call(s, 1, "", 0, 011);
    check(answered(0, 0124), "1B of 11B: 124B");
    call(s, 022, "", 0, 061);
    check(answered(0, 5), "22B of another terminal: 5");
    call(s, 022, "", 0, 011);
    check(answered(0, 0240), "22B of 11B: 240B");
    call(s, 0310, "", 0, 046);
    check(answered(0, 5), "310B of another terminal: 5");
    call(s, 0310, "", 0, 047);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "no console to read from") != NULL,
          "310B of the own number: the console of the own terminal (which cannot read)");
    io.read_char = one_a;
    io.char_available = one_there;
    io.peek_waiting = one_waiting;
    call(s, 0310, "", 0, 047);
    check(answered(1, 040400) && s_cpu.t == 0100001u, "310B of the own number reads the own terminal");
    /* 13B on the ND-100 at terminal 39 (nd-lang probe MONTW, terminal-numbers-2026-12-02.md section 7):
     * the own number skips (A 40B after it; the probe did not set A before the call, so whether 13B
     * writes A is not known: A is left here, as for T 1); another terminal 5B; 2, 11B, 777B, 0, 100B 2B.
     * PED-ENG-J at a terminal other than 1 asks 13B of the number 143B gave it (sintranx BUGS S49). */
    call(s, 013, "", 040, 047);
    check(answered(1, 040), "13B of the own number: the skip return (MONTW)");
    call(s, 013, "", 0, 044);
    check(answered(0, 5), "13B of another terminal: 5 (MONTW)");
    call(s, 013, "", 0, 2);
    check(answered(0, 2), "13B of 2: 2 (MONTW)");
    call(s, 013, "", 0, 011);
    check(answered(0, 2), "13B of 11B: 2 (MONTW)");
    call(s, 013, "", 0, 0777);
    check(answered(0, 2), "13B of 777B: 2 (MONTW, MONPH)");
    call(s, 013, "", 0, 0);
    check(answered(0, 2), "13B of 0: 2 (MONTW, MONPH)");
    call(s, 013, "", 0, 0100);
    check(answered(0, 2), "13B of 100B: 2 (MONTW, MONPH)");
    s->console = &s_io;
    call(s, 0330, "", 0300, 48);
    check(answered(1, 0) && s_mem[0311] == 0177777u, "330B of a terminal with no session: nobody logged in");
    /* 1 is the console's terminal, not the own one (nd-lang probe GTNR): a terminal somebody is logged in at is
     * his, whatever is released. */
    (void)mon_session_serve(s);
    check(mon_reserve_device(1, 0, false) == -1 && mon_reserve_device(047, 0, false) == 0 &&
          mon_release_device(047, 0) == -2, "at 47B: 1 is the console's, 47B the own");
    (void)mon_session_serve(&mon_system()->console);
    check(mon_reserve_device(1, 0, false) == 0 && mon_reserve_device(047, 0, false) == -1,
          "at the console: 1 is the own, 47B is taken");
    (void)mon_session_serve(s);

    FILE *f = fopen(s_path, "w");
    if (f != NULL)
    {
        (void)fputs("{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":9}]}", f);
        (void)fclose(f);
    }
    /* 41B and 263B (probe MONTM at 1 and at 47B) */
    static const struct { uint16_t dev, e41, t263, d263; } m[] = {
        {0, 0132, 0, 0}, {2, 0133, 0, 0}, {011, 0132, 0, 0}, {044, 0133, 1, 5}, {047, 0133, 1, 5},
        {061, 0133, 1, 5}, {0777, 0132, 0, 0}, {01040, 0133, 1, 01005}, {01400, 0133, 2, 5}};
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++)
    {
        call(s, 041, "", 0300, m[i].dev);
        check(answered(0, m[i].e41), "41B of a terminal number, ND-100");
        call(s, 0263, "", 0, m[i].dev);
        check(m[i].t263 == 0 ? answered(0, 033) : answered(1, 0) && s_cpu.t == m[i].t263 && s_cpu.d == m[i].d263,
              "263B of a terminal number, ND-100");
    }
    call(s, 0143, "", 0, 0);
    check(s_cpu.a == 0 && s_cpu.t == 047 && s_cpu.d == 047 && s_cpu.x == 011, "143B: the terminal's number");

    static const uint16_t mine[] = {1, 011, 01400}, twice[] = {1, 1}, file[] = {0100};
    check(mon_system_set_terminals(twice, 2, why, sizeof why) == -1 && strstr(why, "twice") != NULL &&
          mon_system_set_terminals(file, 1, why, sizeof why) == -1 &&
          mon_system_set_terminals(mine, 0, why, sizeof why) == -1, "a bad list is refused");
    check(mon_system_set_terminals(mine, 3, why, sizeof why) == 0 && mon_session_add(&t[0], 0) == 011 &&
          mon_session_add(&t[1], 0) == 0 && !is_terminal(044), "a host's own list");
    mon_session_remove(&t[0]);
    mon_session_remove(s);
    check(mon_system_set_terminals(NULL, 0, why, sizeof why) == 0 && is_terminal(044), "the default again");
    (void)mon_session_serve(before);
    s_n = 0;
}

/* A host without a console: its first terminal is number 1, with BAK01 and SCRATCH01. */
static void no_console(void)
{
    static MonSession one;
    mon_session_init(&one);
    check(mon_session_add(&one, 1) == 0, "with a console number 1 is taken");
    /* mon_init opens the console's scratch file (SCRATCH01, 100B); a host at whose console nobody sits
     * takes the console off the list, and SCRATCH01 is then the first terminal's (sintranx BUGS S43). */
    MonSession *before = mon_session_serve(&mon_system()->console);
    check(mon_ensure_scratch_file() == 64, "the console has SCRATCH01 as 100B");
    (void)mon_session_serve(before);
    mon_session_remove(NULL);
    check(mon_session_add(&one, 0) == 1 && one.background_no == 1 &&
          strcmp(one.scratch_file, "(SCRATCH)SCRATCH01") == 0 && mon_session_rt(&one)->address == 023337u,
          "with no console the first terminal is 1: BAK01, SCRATCH01");
    before = mon_session_serve(&one);
    check(mon_ensure_scratch_file() == 64, "and its program has SCRATCH01 as 100B (not refused as open)");
    (void)mon_session_serve(before);
    mon_session_end(&one);
    mon_session_remove(&one);
    mon_session_init(&mon_system()->console);
    check(mon_session_add(&one, 1) == 0, "the console is back on the list");
}

/* Every background program of the L07 list (SYMBOL-2-LIST lines 175 to 273) has an address. */
static void background_programs(void)
{
    MonSystem *sys = mon_system();
    static MonSession t;
    mon_session_init(&t);
    t.background_no = 5;
    check(mon_session_rt(&t) != NULL && mon_session_rt(&t)->address == 023467u &&
          strcmp(mon_session_rt(&t)->name, "BAK05") == 0, "BAK05 023467B");
    t.background_no = 61;
    check(mon_session_rt(&t) != NULL && mon_session_rt(&t)->address == 026007u, "BAK61 026007B");
    t.background_no = 99;
    check(mon_session_rt(&t) != NULL && mon_session_rt(&t)->address == 027513u, "BAK99 027513B");
    check(sys->background_rt_count == MON_BACKGROUND_MAX, "as many as there are numbers");
}

/* Device 1 in an RT program (a session with rt_program set: no terminal of its own). nd-lang
 * docs/measurements/rt-loading-lane2-2026-12-05.md section 4, probes DEV1A and DEV1B, lane 2 run 3,
 * the console logged in as SYSTEM: OUTBT (2B) to device 1 wrote the byte on the console, skip
 * return, A kept (101B); INBT (1B) from device 1 took the error return with A 5; RESRV (122B) of
 * device 1, output part and input part, wait flag 1, gave -1 both times; both then released it
 * (123B) and ended at their MON 0. Probe DEV1L (test-content-lane2-2026-12-17.md section 12): 2B to device
 * 1 with nobody logged in on the console is the same. Not measured: 1B and 122B with nobody logged in on
 * the console; device 0 from an RT program. */
static void rt_programs(void)
{
    static MonSession r;
    static MonRtProgram prog;
    MonSession *before = mon_session();
    MonSession *con = &mon_system()->console;
    const bool con_logged_in = con->logged_in;
    mon_session_init(&r);
    memset(&prog, 0, sizeof prog);
    (void)snprintf(prog.name, sizeof prog.name, "DEV1A");
    r.rt_program = &prog;
    r.console = &s_io;
    check(con->terminal_no == 1u, "the console is terminal 1");
    con->logged_in = true;

    /* 143B in an RT program: A 3 and D T X as loaded (nd-lang probe MEXA, docs/measurements/
     * execution-info-kinds-lane2-2026-12-19.md); the owner's index is not part of that answer, so a current user
     * USERS.JSON does not name does not stop it (UEXPS, the UE profile server, on sintranx m10) */
    {
        FILE *uf = fopen(s_path, "w");
        if (uf != NULL)
        {
            (void)fputs("{\"users\":[]}", uf);
            (void)fclose(uf);
        }
        call(&r, 0143, "", 0, 3);
        check(!s_ctx.halt_requested && s_cpu.a == 3u && s_cpu.t == 3u && s_cpu.x == 0100u,
              "143B in an RT program, user not in USERS.JSON: A 3, T X as loaded (MEXA)");
        users_file();
    }

    s_n = 0;
    call(&r, 2, "", 0101, 1);
    check(answered(1, 0101) && s_n == 1 && told("A"), "2B to device 1 from an RT program: the byte, skip, A kept (DEV1A)");
    call(&r, 1, "", 0, 1);
    check(answered(0, 5), "1B from device 1 in an RT program: 5 Device not reserved (DEV1A)");

    /* 122B: A the address of the list of the parameters' addresses (DEV1B's PARO and PARI) */
    s_keep_mem = 1;
    memset(s_mem, 0, sizeof s_mem);
    s_mem[0500] = 1u; /* KD1 */
    s_mem[0501] = 0u; /* KM0 */
    s_mem[0400] = 0500; s_mem[0401] = 0500; s_mem[0402] = 0500;   /* PARO: 1, 1, 1 */
    s_mem[0410] = 0500; s_mem[0411] = 0501; s_mem[0412] = 0500;   /* PARI: 1, 0, 1 */
    s_mem[0420] = 0500; s_mem[0421] = 0500;                       /* PARU: 1, 1 */
    s_mem[0430] = 0500; s_mem[0431] = 0501;                       /* PARV: 1, 0 */
    call(&r, 0122, "", 0400, 0);
    check(answered(0, 0177777u), "122B of device 1 output part from an RT program, console logged in: -1 (DEV1B)");
    call(&r, 0122, "", 0410, 0);
    check(answered(0, 0177777u), "122B of device 1 input part: -1 (DEV1B)");
    call(&r, 0123, "", 0420, 0);
    check(!s_ctx.halt_requested, "123B of device 1 output part: the program goes on (DEV1B)");
    call(&r, 0123, "", 0430, 0);
    check(!s_ctx.halt_requested, "123B of device 1 input part: the program goes on (DEV1B)");
    con->logged_in = false;
    call(&r, 0122, "", 0400, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "RT program") != NULL,
          "122B of device 1 from an RT program with nobody on the console stops by name (not measured)");
    s_keep_mem = 0;
    /* nobody logged in on the console (nd-lang probe DEV1L, docs/measurements/test-content-lane2-2026-12-17.md
     * section 12): X and Y written on the console, skip return, A kept, as with SYSTEM logged in */
    s_n = 0;
    call(&r, 2, "", 0130, 1);
    check(!s_ctx.halt_requested && answered(1, 0130) && s_n == 1 && told("X"),
          "2B to device 1 from an RT program with nobody on the console: the byte, skip, A kept (DEV1L)");
    con->logged_in = true;
    call(&r, 1, "", 0, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "RT program") != NULL,
          "1B of device 0 from an RT program stops by name (not measured)");

    /* Device 2, the error device (nd-lang probe DEV2E, docs/measurements/rt-device2-lane2-2026-12-19.md): with the
     * error device 1 (GET-ERROR-DEVICE gave 1 before any SET-ERROR-DEVICE, and again after SET-ERROR-DEVICE 1), E
     * and F written on the console, skip return, A kept. Another error device from an RT program: not measured. */
    s_n = 0;
    call(&r, 2, "", 0105, 2);
    check(!s_ctx.halt_requested && answered(1, 0105) && s_n == 1 && told("E"),
          "2B to device 2 from an RT program, error device not set: the console, skip, A kept (DEV2E)");
    mon_error_device_set(1u);
    s_n = 0;
    call(&r, 2, "", 0106, 2);
    check(!s_ctx.halt_requested && answered(1, 0106) && s_n == 1 && told("F"),
          "2B to device 2 from an RT program after SET-ERROR-DEVICE 1: the console (DEV2E)");
    mon_error_device_set(037u);
    call(&r, 2, "", 0107, 2);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "37") != NULL,
          "2B to device 2 from an RT program with error device 37: stops by name, the device named (not measured)");
    mon_system()->error_device_set = false;

    con->logged_in = con_logged_in;
    (void)mon_session_serve(before);
    s_n = 0;
}

/* Device 2, the error device, from an ordinary program on terminal 1 (nd-lang probe DEV2U, docs/measurements/
 * user-device2-lane2-2026-12-20.md): SYSTEM at the @ prompt, no SET-ERROR-DEVICE: E and F written on the
 * terminal, skip return, A kept, as device 1 is. */
static void user_device2(void)
{
    static MonSession u;
    MonSession *before = mon_session();
    mon_session_init(&u);
    u.console = &s_io;
    u.terminal_no = 1u;
    u.logged_in = true;
    mon_system()->error_device_set = false;
    s_n = 0;
    call(&u, 2, "", 0105, 2);
    check(!s_ctx.halt_requested && answered(1, 0105) && told("E"),
          "2B to device 2 from an ordinary program: the terminal, skip, A kept (DEV2U)");
    call(&u, 2, "", 0106, 2);
    check(!s_ctx.halt_requested && answered(1, 0106) && told("F"),
          "2B to device 2 from an ordinary program, second byte: the terminal (DEV2U)");
    (void)mon_session_serve(before);
    s_n = 0;
}

/* ---- 44B GetUserEntry, the entry itself: nd-lang docs/measurements/user-entry-enter-count-2026-12-07.md,
 * probe MONUS on lane 2. Byte 1 is the number of terminals logged in as the user now, kept in the entry:
 * SYSTEM 1 on the pack with nobody logged in as SYSTEM, 2 with SYSTEM on the console; LANE2 0 logged out,
 * 1 logged in, 0 again after LOGOUT. The log-in writes the time into bytes 24-27. */

/* The 32 words at 300B are `want`, but words 12 and 13 (last entered) are `entered`. */
static int entry_is(const uint16_t want[32], uint32_t entered)
{
    int i;
    int ok = 1;
    for (i = 0; i < 32; i++)
    {
        uint16_t w = want[i];
        if (i == 12)
        {
            w = (uint16_t)(entered >> 16);
        }
        if (i == 13)
        {
            w = (uint16_t)entered;
        }
        if (s_mem[0300 + i] != w)
        {
            printf("word %d: %06o, want %06o\n", i, s_mem[0300 + i], w);
            ok = 0;
        }
    }
    return ok;
}

/* Sets the whole number `key` of `user` in USERS.JSON to `v` (the same width or shorter); 1 when done. */
static int set_user_key(const char *user, const char *key, long v)
{
    static char text[8192];
    char find[64];
    char num[24];
    FILE *f = fopen(s_path, "r");
    size_t n;
    char *at;
    char *end;
    if (f == NULL)
    {
        return 0;
    }
    n = fread(text, 1, sizeof text - 1u, f);
    (void)fclose(f);
    text[n] = '\0';
    (void)snprintf(find, sizeof find, "\"%s\"", user);
    at = strstr(text, find);
    (void)snprintf(find, sizeof find, "\"%s\":", key);
    at = at != NULL ? strstr(at, find) : NULL;
    if (at == NULL)
    {
        return 0;
    }
    at += strlen(find);
    while (*at == ' ' || *at == '\t')
    {
        at++;
    }
    end = at;
    while (*end >= '0' && *end <= '9')
    {
        end++;
    }
    (void)snprintf(num, sizeof num, "%ld", v);
    if (strlen(num) > (size_t)(end - at))
    {
        return 0;
    }
    memset(at, ' ', (size_t)(end - at));
    memcpy(at, num, strlen(num));
    f = fopen(s_path, "w");
    if (f == NULL)
    {
        return 0;
    }
    (void)fputs(text, f);
    (void)fclose(f);
    return 1;
}

/* The whole number `key` of `user` in USERS.JSON, -1 when not there. */
static long user_key(const char *user, const char *key)
{
    char text[4096];
    char find[64];
    FILE *f = fopen(s_path, "r");
    size_t n;
    const char *at;
    if (f == NULL)
    {
        return -1;
    }
    n = fread(text, 1, sizeof text - 1u, f);
    (void)fclose(f);
    text[n] = '\0';
    (void)snprintf(find, sizeof find, "\"%s\"", user);
    at = strstr(text, find);
    if (at == NULL)
    {
        return -1;
    }
    const char *end = strchr(at, '}');
    (void)snprintf(find, sizeof find, "\"%s\":", key);
    at = strstr(at, find);
    if (at == NULL || (end != NULL && at > end))
    {
        return -1;
    }
    return strtol(at + strlen(find), NULL, 10);
}

/* SINTRAN III's start clears the enter count of every user entry before anyone logs in: the loop at 062114B-062116B
 * (level 1, LDA ,X 25 / AND 60 / STA ,X 25) stored 100400B, byte 0 201B kept and byte 1 0, into each entry (the
 * silent lane, lane 2 with the DAP debugger, 2026-12-24, WSL ~/silent-lane/pc6.hits; on the pack SYSTEM and RT went
 * from 1 to 0 at boot, ~/silent-lane/ent/a1.readings). A count that is not there is left for 44B to name. */
static void enter_counts_at_start(void)
{
    FILE *f = fopen(s_path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs(
        "{\"users\":["
        "{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0,\"ndfs.enter_count\":2,"
        "\"ndfs.last_entered\":2602604685},"
        "{\"name\":\"RT\",\"directory_index\":0,\"user_index\":5,\"ndfs.enter_count\":1},"
        "{\"name\":\"LANE2\",\"directory_index\":0,\"user_index\":9,\"ndfs.enter_count\":0},"
        "{\"name\":\"NOCOUNT\",\"directory_index\":0,\"user_index\":11}"
        "]}",
        f);
    (void)fclose(f);
    check(mon_config_users_clear_enter_counts() == 1,
          "the start clears the enter counts: USERS.JSON written");
    check(user_key("SYSTEM", "ndfs.enter_count") == 0 && user_key("RT", "ndfs.enter_count") == 0 &&
              user_key("LANE2", "ndfs.enter_count") == 0,
          "every user's enter count 0 (062114B loop)");
    check(user_key("SYSTEM", "ndfs.last_entered") == 2602604685L,
          "the last-entered time is left as it was");
    check(user_key("NOCOUNT", "ndfs.enter_count") == -1, "a user with no count is left with none");
}

static void user_entry(void)
{
    /* SYSTEM as the lane-2 pack held it (case A): 1 in byte 1, friend RT (5) R W A C */
    static const uint16_t system_entry[32] = {0100402, 051531, 051524, 042515, 023400, 0, 0, 0, 0, 0,
                                              0140714, 0151105, 0115440, 0114215, 0, 060256, 0, 041315,
                                              0, 0, 002367, 0, 0, 0, 0107405, 0, 0, 0, 0, 0, 0, 0};
    /* LANE2 logged in (case B) */
    static const uint16_t lane2_in[32] = {0100401, 046101, 047105, 031047, 0, 0, 0, 0, 0, 0, 0, 0,
                                          0115440, 0114227, 0, 013560, 0, 0, 011, 0, 002377, 011, 011, 0,
                                          0, 0, 0, 0, 0, 0, 0, 0};
    uint16_t lane2_out[32];
    MonSession a, b;
    MonSession *before = mon_session();
    const uint32_t now = mon_nd_date_of(mon_clock_now());
    FILE *f = fopen(s_path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs(
        "{\"users\":["
        "{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0,\"ndfs.enter_count\":1,"
        "\"ndfs.user_date_created\":3251425861,\"ndfs.last_entered\":2602604685,"
        "\"ndfs.pages_reserved\":24750,\"ndfs.pages_used\":17101,\"ndfs.default_file_access\":1271,"
        "\"ndfs.friends\":\"RT=RWAC\"},"
        "{\"name\":\"RT\",\"directory_index\":0,\"user_index\":5,\"ndfs.enter_count\":1},"
        "{\"name\":\"LANE2\",\"directory_index\":0,\"user_index\":9,\"ndfs.enter_count\":0,"
        "\"ndfs.user_date_created\":0,\"ndfs.last_entered\":2602604699,"
        "\"ndfs.pages_reserved\":6000,\"ndfs.pages_used\":0,\"ndfs.default_file_access\":1279},"
        "{\"name\":\"USER-ENVIRONMENT\",\"directory_index\":0,\"user_index\":10,\"ndfs.enter_"
        "count\":0,"
        "\"ndfs.user_date_created\":2602604740,\"ndfs.last_entered\":0,"
        "\"ndfs.pages_reserved\":0,\"ndfs.pages_used\":0,\"ndfs.default_file_access\":1023},"
        "{\"name\":\"NODATE\",\"directory_index\":0,\"user_index\":11,\"ndfs.enter_count\":0,"
        "\"ndfs.pages_reserved\":0,\"ndfs.pages_used\":0,\"ndfs.default_file_access\":1279}"
        "]}",
        f);
    (void)fclose(f);
    mon_session_init(&a);
    mon_session_init(&b);
    a.console = b.console = &s_io;
    check(mon_session_add(&a, 60) == 60 && mon_session_add(&b, 61) == 61, "44B: two terminals");

    check(mon_session_set_user(&a, "LANE2") == MON_PASSWORD_OK, "44B: LANE2 logs in");
    check(user_key("LANE2", "ndfs.enter_count") == 1 && user_key("LANE2", "ndfs.last_entered") == (long)now,
          "the log-in counts 1 in ndfs.enter_count and writes the time into ndfs.last_entered");
    call(&a, 044, "LANE2", 0300, 0);
    check(answered(1, 0300) && entry_is(lane2_in, now), "44B LANE2 by LANE2, logged in: byte 1 is 1 (case B)");

    check(mon_session_set_user(&b, "SYSTEM") == MON_PASSWORD_OK, "44B: SYSTEM logs in");
    call(&b, 044, "SYSTEM", 0300, 0);
    check(answered(1, 0300) && entry_is(system_entry, now), "44B SYSTEM by SYSTEM: byte 1 is 2 (case A)");
    /* A ':' with nothing before it (nd-lang probe M44C on lane 2, boot 8a 2026-12-25, as SYSTEM; the NOTIS ID
     * install's :SYSTEM', BUGS M222): :SYSTEM gave SYSTEM's entry, skip; ':' alone 045B; :NOSUCH and :LANE2 (no such
     * user on that pack) 047B. The carve's FLPAR passes ':' in a user name. "::SYSTEM" gave 021B and XX:SYSTEM 026B
     * (the same probe, cases 1 and 2). */
    call(&b, 044, ":SYSTEM", 0300, 0);
    check(answered(1, 0300) && entry_is(system_entry, now), "44B :SYSTEM: SYSTEM's entry (M44C 0)");
    call(&b, 044, ":", 0300, 0);
    check(answered(0, 045), "44B ':' alone: 045B (M44C 6)");
    call(&b, 044, ":NOSUCH", 0300, 0);
    check(answered(0, 047), "44B :NOSUCH: 047B (M44C 5)");
    call(&b, 044, "::SYSTEM", 0300, 0);
    check(answered(0, 021), "44B ::SYSTEM: 021B (M44C)");
    call(&b, 044, "XX:SYSTEM", 0300, 0);
    check(answered(0, 026), "44B XX:SYSTEM, no directory XX entered: 026B (M44C)");

    /* A 16-character user name (nd-lang probe UE44 on lane 2, docs/measurements/user-entry-16-characters-lane2-
     * 2026-12-21.md section 2): the name fills words 1 to 8, all 16 bytes, with no apostrophe; word 9 is 0. Upper or
     * lower case finds it. 17 and 18 characters: P+1 with A 44B, the buffer untouched. Words 10 and 11 (115440
     * 114304) are read here as the date created and words 18, 21 and 22 as the user index (the measurement page names
     * them one higher, but in its list of words, counted from word 0, the first 000012 is word 18): NOT VALIDATED beyond the
     * three users lane 2 read. */
    {
        static const uint16_t ue_entry[32] = {
            0100400, 052523, 042522,  026505,  047126, 044522, 047516, 046505,
            047124,  0,      0115440, 0114304, 0,      0,      0,      0,
            0,       0,      012,     0,       001777, 012,    012,    0,
            0,       0,      0,       0,       0,      0,      0,      0};
        call(&b, 044, "USER-ENVIRONMENT", 0300, 0);
        check(answered(1, 0300) && entry_is(ue_entry, 0),
              "44B USER-ENVIRONMENT (16): the 16 bytes, no apostrophe (UE44 0)");
        call(&b, 044, "user-environment", 0300, 0);
        check(answered(1, 0300) && entry_is(ue_entry, 0),
              "44B user-environment in lower case: the same (UE44 6)");
        call(&b, 044, "USER-ENVIRONMENTX", 0300, 0);
        check(answered(0, 044) && untouched(-1),
              "44B with 17 characters: 44B, buffer untouched (UE44 1)");
        call(&b, 044, "USER-ENVIRONMENTXY", 0300, 0);
        check(answered(0, 044) && untouched(-1),
              "44B with 18 characters: 44B, buffer untouched (UE44 5)");
        /* 19 characters: not measured, and the carve does not show FLPAR's limit (NDInsight
         * mon-analysis/44B-GetUserEntry/CARVE-2026-12-21-MRUSE.md section 3): stops by name */
        /* With the directory before it, the 16 characters are counted after the colon (not measured with a
         * 16-character name: the directory form is in the manual's example, PACK-ONE:P-HANSEN) */
        /* A shortened name that fits one user only (NOTIS lane boot 389, lane 2, WSL ~/mlow-keep/b389-emulator.err
         * line 15977: DS-XCOM's 44B of "ND-OPERATION'" on a pack with user ND-OPERATIONS came back with the skip,
         * A 000330B as loaded). The entry written was not read there (the trace has no memory); that it is the
         * whole user's, as 213B gives the whole user for a shortened name (nd-lang probe MONFH), is NOT
         * VALIDATED for 44B. BUGS M244. */
        call(&b, 044, "USER-ENV", 0300, 0);
        check(answered(1, 0300) && entry_is(ue_entry, 0),
              "44B USER-ENV, the start of one user only: the skip, that user's entry (b389)");
        call(&b, 044, "PACK-ONE:USER-ENVIRONMENT", 0300, 0);
        check(answered(1, 0300) && entry_is(ue_entry, 0),
              "44B PACK-ONE:USER-ENVIRONMENT: the same entry");
        call(&b, 044, "USER-ENVIRONMENTXYZ", 0300, 0);
        check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "19") != NULL && untouched(-1),
              "44B with 19 characters: stops by name, the length named");
    }

    check(mon_session_set_user(&a, NULL) == MON_PASSWORD_OK && user_key("LANE2", "ndfs.enter_count") == 0,
          "LOGOUT takes the 1 off again");
    memcpy(lane2_out, lane2_in, sizeof lane2_out);
    lane2_out[0] = 0100400u;
    call(&b, 044, "lane2", 0300, 0);
    check(answered(1, 0300) && entry_is(lane2_out, now), "44B LANE2 by SYSTEM, LANE2 logged out: byte 1 is 0 (case E)");

    /* 241B moves the terminal's enter from the user before to the new one, 242B moves it back, and LOGOUT takes it
     * off the user it is on at that moment (lane B, nd-lang probes ENTA and ENTB on lane 2 as SYSTEM, 2026-12-23, the
     * pack's byte 1 read from outside: qenta2 SYSTEM 2 to 1 and ADA-COMMON 0 to 1 after 241B, back to 2 and 0 after
     * 242B; qent4 with SYSTEM on a second terminal: 3, then 2 and 1 after 241B, and terminal 1's LOGOUT with no 242B
     * took ADA-COMMON to 0 and left SYSTEM). A second 241B before a 242B was not measured. */
    call(&b, 0241, "LANE2", 0, 0200);
    check(answered(1, 0) && user_key("LANE2", "ndfs.enter_count") == 1 &&
              user_key("SYSTEM", "ndfs.enter_count") == 1,
          "241B NewUser moves the enter: SYSTEM 2 to 1, LANE2 0 to 1 (ENTA)");
    check(user_key("LANE2", "ndfs.last_entered") == (long)now,
          "241B writes LANE2's last-entered time (ENTA)");
    check(set_user_key("SYSTEM", "ndfs.last_entered", 2602604685L),
          "SYSTEM's time set to an old one");
    call(&b, 0242, "", 5, 0);
    check(answered(1, 5) && user_key("LANE2", "ndfs.enter_count") == 0 &&
              user_key("SYSTEM", "ndfs.enter_count") == 2,
          "242B OldUser moves it back: SYSTEM 2, LANE2 0 (ENTA)");
    check(user_key("SYSTEM", "ndfs.last_entered") == 2602604685L,
          "242B leaves SYSTEM's last-entered time as it was (ENTA)");
    call(&b, 0241, "LANE2", 0, 0200);
    check(mon_session_set_user(&b, NULL) == MON_PASSWORD_OK &&
              user_key("LANE2", "ndfs.enter_count") == 0 &&
              user_key("SYSTEM", "ndfs.enter_count") == 1,
          "LOGOUT after a 241B with no 242B takes the new user's enter off, SYSTEM keeps 1 (ENTB)");
    check(mon_session_set_user(&b, "SYSTEM") == MON_PASSWORD_OK &&
              user_key("SYSTEM", "ndfs.enter_count") == 2,
          "SYSTEM logs in again");

    call(&b, 044, "NODATE", 0300, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "ndfs.user_date_created") != NULL && untouched(-1),
          "44B of a user with no date created stops by name, the key named");

    check(mon_session_set_user(&b, NULL) == MON_PASSWORD_OK && user_key("SYSTEM", "ndfs.enter_count") == 1,
          "SYSTEM logs out: 1 again");
    mon_session_remove(&a);
    mon_session_remove(&b);
    (void)mon_session_serve(before);
    s_n = 0;
}

/* ---- The end of a program puts the terminal's echo (3B) and break (4B) strategies back
 * (nd-lang docs/measurements/terminal-settings-program-end-2026-12-07.md, probes ECHA ECHB BRKB BRKC). */
static void program_end_terminal(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &s_io;
    call(&s, 3, "", 0177777u, 1);
    check(answered(1, 0177777u) || (!s_ctx.halt_requested && s_cpu.skip == 0), "3B -1 on device 1");
    (void)mon_session_serve(&s);
    check(!mon_should_echo_char(1, 'Q'), "3B -1: Q is not echoed in the program (ECHC)");
    call(&s, 4, "", 1, 1);
    (void)mon_session_serve(&s);
    check(!mon_is_break_char(1, 'Q'), "4B 1: Q does not break in the program (BRKC)");
    mon_terminal_program_end();
    check(mon_should_echo_char(1, 'Q'), "after the end: Q is echoed again (ECHB after ECHA)");
    check(mon_is_break_char(1, 'Q'), "after the end: Q breaks again (ECHB after BRKB)");
    (void)mon_session_serve(before);
    s_n = 0;
}

/* ---- The end of an ND-100 program as SINTRAN III does it, for a host that runs the program
 * (mon_nd100_error24, mon_nd100_program_end): the texts and the notes nd100x's run library made itself
 * until 2026-12-19 (nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md step A) ---- */
static void nd100_program_end_calls(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &s_io;
    (void)mon_session_serve(&s);
    char text[120];
    /* lane 2, 2026-12-09: 100-ERRCOR-2339B, IOX at 004555B: "  ERROR 24 AT   4556; PRIVILEGED INSTRUCTION" */
    check(mon_nd100_error24(MON_ND100_ERROR24_PRIVILEGED, 04556u, text, sizeof text) == 0 &&
              strcmp(text, "\n  ERROR 24 AT   4556; PRIVILEGED INSTRUCTION\n") == 0,
          "ERROR 24 privileged: the line with the address after the instruction");
    check(s.last_error.code == 031064u && s.last_error.rerpr == 04556u,
          "ERROR 24 privileged: 321B function 7 gets \"24\" and the address (MONVA to MONVD)");
    /* lane 2, 2026-12-02: 140177B and others: "  ERROR 24 AT ...; ILLEGAL INSTRUCTION" */
    check(mon_nd100_error24(MON_ND100_ERROR24_ILLEGAL, 0100u, text, sizeof text) == 0 &&
              strcmp(text, "\n  ERROR 24 AT    100; ILLEGAL INSTRUCTION\n") == 0 && s.last_error.rerpr == 0100u,
          "ERROR 24 illegal: the line and the note");
    check(mon_nd100_error24((MonNd100Error24)9, 0100u, text, sizeof text) == -1, "ERROR 24 of no known kind: -1");

    /* The error device's block after ERROR 24 PRIVILEGED INSTRUCTION, for the host to print after its @ (lane 2
     * boot 11, MON lane low, INSTALL-FH-C01 for user SYSTEM on terminal 1, error device 1: "ERROR 24 AT  24373;
     * PRIVILEGED INSTRUCTION", @, then "ERROR   * 15B:44B * 1988-12-16 09:34:50 * BAK01.24373B", "SINTRAN III
     * Runtime System", "Privileged instruction"; no fourth line) */
    {
        MonSession bg;
        mon_session_init(&bg);
        bg.console = &s_io;
        bg.background_no = 1u;
        (void)mon_session_serve(&bg);
        char report[320];
        check(mon_nd100_error24(MON_ND100_ERROR24_PRIVILEGED, 024373u, text, sizeof text) == 0 &&
                  mon_error_report_take(report, sizeof report) > 0u && strncmp(report, "\r\nERROR   * 15B:44B * ", 22) == 0 &&
                  strstr(report, " * BAK01.24373B\r\n          SINTRAN III Runtime System\r\n          Privileged instruction\r\n") != NULL &&
                  strcmp(strstr(report, "Privileged instruction\r\n"), "Privileged instruction\r\n") == 0,
              "ERROR 24 privileged: the error device's block BAK01.<address>B, Privileged instruction (boot 11)");
        (void)mon_session_serve(&s);
    }

    /* every end puts the echo strategy back; an ESCAPE end also keeps the registers for the next program */
    (void)mon_session_serve(before);
    call(&s, 3, "", 0177777u, 1);
    (void)mon_session_serve(&s);
    check(!mon_should_echo_char(1, 'Q'), "3B -1: Q is not echoed in the program");
    const uint16_t regs[8] = {0100u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
    mon_nd100_program_end(regs);
    check(mon_should_echo_char(1, 'Q'), "after an ESCAPE end: Q is echoed again");
    uint16_t start[6] = {0};
    check(mon_nd100_start_registers(start) == 1 && start[0] == 1u && start[5] == 7u,
          "after an ESCAPE end: the next program starts with X T A D L B of the stopped one (REGSW)");
    (void)mon_session_serve(before);
    call(&s, 3, "", 0177777u, 1);
    (void)mon_session_serve(&s);
    mon_nd100_program_end(NULL);
    check(mon_should_echo_char(1, 'Q'), "after a normal end: Q is echoed again");
    (void)mon_session_serve(before);
    s_n = 0;
}

/* ---- ESCAPE while 1B waits: a user break, not a stop (terminal-settings-program-end-2026-12-07.md
 * case 4: USER BREAK AT and the address of the MON 1) ---- */
static const char *s_keys;
static int keys_read(void *c)
{
    (void)c;
    return *s_keys != '\0' ? (unsigned char)*s_keys++ : -1;
}
static int keys_peek(void *c)
{
    (void)c;
    return *s_keys != '\0' ? (unsigned char)*s_keys : -1;
}
static bool keys_there(void *c)
{
    (void)c;
    return *s_keys != '\0';
}
static size_t keys_waiting(void *c, uint8_t *out, size_t max)
{
    size_t n = 0;
    (void)c;
    while (s_keys[n] != '\0' && n < max)
    {
        out[n] = (uint8_t)s_keys[n];
        n++;
    }
    return strlen(s_keys);
}

static void escape_break(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = keys_read, .peek_char = keys_peek,
                             .char_available = keys_there, .peek_waiting = keys_waiting};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    /* The program's files are closed at the user break, the scratch file not: lane 2, nd-lang probes MPEH (OPEN
     * T 3 as 101B, then ESCAPE in 1B: USER BREAK AT 20B) and UE-MEMAIN-C03 (OPEN T 3 of DDBTABLES-E:VTM, ESCAPE
     * in 1B): LIST-OPEN-FILES at @ then listed only the scratch file (nd-lang
     * docs/measurements/215b-lane2-2026-12-17.md). */
    (void)mon_session_serve(&s);
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "a LANE2 terminal");
    const int fno = mon_file_open("(LANE2)F", "DATA", 3);
    check(fno > 0, "(LANE2)F:DATA opened with access 3");
    s_keys = "\033";
    call(&s, 1, "", 0, 1);
    check(s_ctx.halt_requested && s_ctx.user_break && !s_ctx.program_ended,
          "1B and ESCAPE: the program ends with a user break");
    (void)mon_session_serve(&s);
    {
        const OpenFileEntry *e = fno > 0 ? mon_file_table_get(fno) : NULL;
        check(fno > 0 && (e == NULL || !e->in_use), "1B and ESCAPE: the program's file is closed (MPEH)");
    }
    const int fno2 = mon_file_open("(LANE2)F", "DATA", 3);
    s_keys = "Q";
    call(&s, 1, "", 0, 1);
    check(!s_ctx.halt_requested && !s_ctx.user_break, "1B and Q: no user break");
    (void)mon_session_serve(&s);
    {
        const OpenFileEntry *e = fno2 > 0 ? mon_file_table_get(fno2) : NULL;
        check(e != NULL && e->in_use, "1B and Q: the file stays open");
        if (fno2 > 0) (void)mon_file_close(fno2);
    }
    (void)mon_session_serve(before);
    s_n = 0;
}

/* ConsoleIO.write_echo: the driver's echo of a typed byte and its BEL for a dropped byte go there,
 * and the program's own output stays on write_char (nd-lang BUGS P35 needs the echo apart). Echo
 * strategy 5 (table ECH5) echoes Q and drops DEL (177B) with BEL in its place; with no break table
 * nothing clears the drop (mon_terminal_char_step, mon_terminal_state.c). */
static char s_echo[64];
static size_t s_echo_n = 0;
static void echo_put(void *context, int ch)
{
    (void)context;
    if (s_echo_n + 1u < sizeof s_echo)
    {
        s_echo[s_echo_n++] = (char)ch;
        s_echo[s_echo_n] = '\0';
    }
}

static void echo_clear(void)
{
    s_echo_n = 0;
    s_echo[0] = '\0';
}

static void echo_apart(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = keys_read, .peek_char = keys_peek,
                             .char_available = keys_there, .peek_waiting = keys_waiting,
                             .write_echo = echo_put};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    s_n = 0;
    s_out[0] = '\0';
    echo_clear();
    (void)mon_session_serve(&s);
    (void)mon_set_echo_strategy(1u, 5, NULL);
    (void)mon_set_break_strategy(1u, -1, NULL, 0u); /* no break table: DEL is not kept as a break */
    s_keys = "\177Q";
    call(&s, 1, "", 0, 1);
    check(!s_ctx.halt_requested && (s_cpu.a & 0177u) == 'Q', "1B reads Q after the dropped DEL");
    check(strcmp(s_echo, "\007Q") == 0, "write_echo gets BEL for DEL and the echo of Q");
    check(s_n == 0u, "write_char gets no echo");
    echo_clear();
    call(&s, 2, "", 'Z', 1);
    check(s_echo_n == 0u && told("Z"), "2B output goes to write_char, not write_echo");

    /* a line typed for a program reading device 0 (mon_feed_typed_line): its echo too */
    MonTypedLine l;
    memset(&l, 0, sizeof l);
    s_keys = "AB\r";
    (void)mon_session_serve(&s);
    check(mon_feed_typed_line(&l, 1) == MON_FEED_LINE, "a typed line is fed");
    check(strcmp(s_echo, "AB\r\n") == 0 && s_n == 0u, "the typed line's echo goes to write_echo");

    /* no write_echo: the echo goes to write_char as before */
    keys.write_echo = NULL;
    echo_clear();
    s_n = 0;
    s_out[0] = '\0';
    s_keys = "\177Q";
    call(&s, 1, "", 0, 1);
    check(s_echo_n == 0u && told("\007Q"), "without write_echo BEL and echo go to write_char");
    keys.write_echo = echo_put;
    (void)mon_session_serve(before);
    s_n = 0;
}

/* A typed console for the driver tests below: the keys in s_keys, typed (is_typed), with the echo
 * apart (write_echo). */
static bool keys_typed(void *c)
{
    (void)c;
    return true;
}
static ConsoleIO s_typed_keys = {.write_char = out_put, .read_char = keys_read, .peek_char = keys_peek,
                                 .char_available = keys_there, .peek_waiting = keys_waiting,
                                 .is_typed = keys_typed, .write_echo = echo_put};

/* A session on the typed console with the driver's echo on (DFLAG 5ECHO, as after a read that
 * found nothing waiting), break strategy bs and echo strategy es on the own terminal. */
static void typed_session(MonSession *s, int32_t bs, int32_t es)
{
    mon_session_init(s);
    s->console = &s_typed_keys;
    (void)mon_session_serve(s);
    (void)mon_set_break_strategy(1u, bs, NULL, 0u);
    (void)mon_set_echo_strategy(1u, es, NULL);
    mon_driver_echo_set(s, true);
    s_n = 0;
    s_out[0] = '\0';
    echo_clear();
}

/* An ESCAPE typed while 5IESC is set (escape off, as inside 323B) is an ordinary byte 33B, and the read after
 * escape is on again takes it as that byte, not as a break: the choice is made when the byte is typed (nd-lang
 * docs/measurements/escape-during-323b-loop-lane2-2026-12-12.md, probe PESS traced: SE000033). An ESCAPE typed
 * with escape on stays a break. */
static void escape_typed_while_off(void)
{
    MonSession s;
    MonSession *before = mon_session();
    uint8_t b = 0;
    bool brk = false;
    typed_session(&s, 0, 0);
    mon_set_escape_enabled(1u, false);
    s_keys = "\033";
    mon_set_escape_enabled(1u, true);
    check(mon_tin_take(false, &b, &brk) == MON_TIN_BYTE && b == 033u,
          "ESCAPE typed with escape off, read after escape is on: the byte 33B, no break");
    mon_terminal_state_reset();
    typed_session(&s, 0, 0);
    s_keys = "\033";
    check(mon_tin_take(false, &b, &brk) == MON_TIN_ESCAPE, "ESCAPE typed with escape on: a break");
    mon_terminal_state_reset();
    /* typed while escape is on, still in the console when escape goes off (BUGS M128): a break, as
     * on lane 2 where the driver broke the program when the byte came in */
    typed_session(&s, 0, 0);
    s_keys = "";
    mon_set_escape_enabled(1u, false);
    check(mon_console_poll_user_break() == 1,
          "ESCAPE typed with escape on, polled after escape is off: a break");
    check(mon_tin_take(false, &b, &brk) != MON_TIN_BYTE, "ESCAPE typed with escape on: never read as 33B");
    mon_set_escape_enabled(1u, true);   /* the session record outlives the reset */
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

/* The count break of TBREAK (XC-P2-1.NPL lines 73-86, 026151B..026232B): with a break table, a
 * character that does not break by the table breaks when NCBRK reaches BRKMAX; NCBRK is then 0.
 * The driver turns its echo off at that break as at any other (13-MRES-SINI.NPL lines 89-95), so
 * the next typed byte waits untested in the console. 503B sets BRKMAX from its byte count
 * (MP-P2-N500.NPL lines 1887-1891). */
static void count_break(void)
{
    MonTermFlags f;
    MonTermChar r;
    memset(&f, 0, sizeof f);
    f.brkmax = 1u;
    r = mon_terminal_char_step(&f, 5, NULL, 0, NULL, false, 'a');
    check(r.brk && !r.drop && r.echo && f.ncbrk == 0u,
          "count break: BRKMAX 1, a (no break in BRK5) breaks on the count, NCBRK back to 0");
    memset(&f, 0, sizeof f);
    f.brkmax = 2u;
    r = mon_terminal_char_step(&f, 5, NULL, 0, NULL, false, 'a');
    check(!r.brk && f.ncbrk == 1u, "count break: BRKMAX 2, the first a counts 1, no break");
    r = mon_terminal_char_step(&f, 5, NULL, 0, NULL, false, 'b');
    check(r.brk && f.ncbrk == 0u, "count break: BRKMAX 2, the second byte breaks");
    memset(&f, 0, sizeof f);
    f.brkmax = 1u;
    r = mon_terminal_char_step(&f, -1, NULL, 0, NULL, false, 'a');
    check(!r.brk && f.ncbrk == 0u, "count break: no break table, nothing counted (line 73)");

    MonSession s;
    MonSession *before = mon_session();
    typed_session(&s, 5, 0);
    mon_terminal_set_brkmax(1u, 1u);
    s_keys = "ab";
    mon_tin_arrive();
    /* b comes in after the break: stored without the echo and break tests (MP-P2-TERM-DRIV
     * 055036B..055063B), which the read that takes it does */
    check(mon_tin_count() == 2u && !mon_driver_echo(&s) && strcmp(s_echo, "a") == 0 &&
              s.tin_untested[s.tin_head] == 0u && s.tin_untested[s.tin_head + 1u] == 1u,
          "count break: a typed with BRKMAX 1 breaks, the driver's echo goes off, b is stored untested");
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

/* DFLAG 5ALEC (13-MRES-SINI.NPL lines 89-95): at a break the driver sets it when the buffer is
 * full after the byte is put (FYLLE = HENTE, "whole buffer is echoed by driver"), and TTGET then
 * gives no echo to the bytes that came after (lines 260-263); a read that finds the buffer empty
 * clears it (line 247). The buffer holds MON_TERM_INPUT_TERMINAL bytes (72, measured on lane 2); a
 * byte that comes in when it is full is thrown away, so Q is typed after the buffer is emptied. */
static char s_full[MON_TERM_INPUT_TERMINAL + 4u];
static void all_echoed(void)
{
    MonSession s;
    MonSession *before = mon_session();
    uint8_t b = 0;
    bool brk = false;
    typed_session(&s, 5, 0);
    memset(s_full, 'x', MON_TERM_INPUT_TERMINAL - 1u);
    s_full[MON_TERM_INPUT_TERMINAL - 1u] = '\r';
    s_full[MON_TERM_INPUT_TERMINAL] = '\0';
    s_keys = s_full;
    mon_tin_arrive();
    check(mon_tin_count() == MON_TERM_INPUT_TERMINAL && !mon_driver_echo(&s) && s.tin_all_echoed,
          "5ALEC: the buffer is full at the break of CR, the driver's echo is off");
    mon_tin_discard();
    echo_clear();
    s_keys = "Q";
    check(mon_tin_take(false, &b, &brk) == MON_TIN_BYTE && b == 'Q' && s_echo_n == 0u,
          "5ALEC: Q typed after the full buffer is read with no echo");
    s_keys = "R";
    check(mon_tin_take(false, &b, &brk) == MON_TIN_BYTE && b == 'R' && s_echo_n == 0u,
          "5ALEC: R the same, while the flag stays");
    check(mon_tin_take(false, &b, &brk) == MON_TIN_NONE, "5ALEC: nothing waiting");
    s_keys = "S";
    mon_tin_arrive();
    check(strcmp(s_echo, "S") == 0, "5ALEC: cleared by the read that found nothing; S echoed by the driver");

    /* a break with room left: no 5ALEC, the bytes after it are echoed by the reader (line 94) */
    typed_session(&s, 5, 0);
    s_keys = "x\r";
    mon_tin_arrive();
    mon_tin_discard();
    echo_clear();
    s_keys = "Q";
    check(mon_tin_take(false, &b, &brk) == MON_TIN_BYTE && b == 'Q' && strcmp(s_echo, "Q") == 0,
          "5ALEC not set: Q typed after the break is echoed when it is read");
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

/* The key timing of nd-lang BUGS P35 (SCRKEY with the real VTM in sintranx): VTINBT reads the
 * first byte of a key with break 5 and echo 5 and each later byte with break 0 and echo -1, one
 * byte per 503B. Driven here through the same steps 503B takes (mon_terminal_tables_from_read,
 * BRKMAX from the count, mon_tin_take), with keys arriving between the reads. */
static int key_read(int32_t bs, int32_t es)
{
    uint8_t b = 0;
    bool brk = false;
    mon_terminal_tables_from_read(1u, bs, NULL, es, NULL);
    mon_terminal_set_brkmax(1u, 1u);
    const int got = mon_tin_take(false, &b, &brk);
    return got == MON_TIN_BYTE ? (int)b : -1;
}

static void vtm_key_timing(void)
{
    MonSession s;
    MonSession *before = mon_session();

    /* A: a arrives while a read with break 0, echo -1 waits on an empty buffer */
    typed_session(&s, 5, 5);
    mon_driver_echo_set(&s, false);
    s_keys = "\033[42_";
    (void)key_read(5, 5);
    for (int i = 0; i < 4; i++) (void)key_read(0, -1);
    s_keys = "";
    check(key_read(0, -1) < 0 && mon_driver_echo(&s), "key timing A: a read with echo -1 finds nothing");
    echo_clear();
    s_keys = "a";
    mon_tin_arrive();
    check(key_read(5, 5) == 'a', "key timing A: the next read takes a");
    printf("key timing A: echo of a [%s]\n", s_echo);
    check(s_echo_n == 0u, "key timing A: a is not echoed");

    /* B: a typed after the key's last byte was read, while no read waits */
    typed_session(&s, 5, 5);
    mon_driver_echo_set(&s, false);
    s_keys = "\033[42_";
    (void)key_read(5, 5);
    for (int i = 0; i < 4; i++) (void)key_read(0, -1);
    echo_clear();
    s_keys = "a";
    mon_tin_arrive();
    check(key_read(5, 5) == 'a', "key timing B: the next read takes a");
    printf("key timing B: echo of a [%s]\n", s_echo);
    check(strcmp(s_echo, "a") == 0, "key timing B: a is echoed (ECH5)");

    /* C: a typed while the first-byte read (break 5, echo 5) waits on an empty buffer */
    typed_session(&s, 5, 5);
    mon_driver_echo_set(&s, false);
    s_keys = "";
    check(key_read(5, 5) < 0 && mon_driver_echo(&s), "key timing C: the first-byte read finds nothing");
    echo_clear();
    s_keys = "a";
    mon_tin_arrive();
    check(key_read(5, 5) == 'a', "key timing C: the read takes a");
    printf("key timing C: echo of a [%s]\n", s_echo);
    check(strcmp(s_echo, "a") == 0, "key timing C: a is echoed (ECH5)");
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

/* 303B ELOFF and 302B ELON from an ND-100 background program on its terminal: the skip return with A 0
 * each time, twice in a row too (nd-lang docs/measurements/escape-local-off-2026-12-07.md, probe ELOFA,
 * lane 2). 303B sets FLAGB 5ESCLOFF, 302B clears it (NPL RP-P2-MONCALLS.NPL ELON/ELOFF). */
static void escape_local_function(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    mon_session_set_terminal(&s, 1);
    call(&s, 0303, "", 012345, 0);
    check(answered(1, 0) && mon_get_escape_local_off(1), "303B: skip, A 0, escape/local delayed");
    call(&s, 0303, "", 012345, 0);
    check(answered(1, 0) && mon_get_escape_local_off(1), "303B again: skip, A 0");
    call(&s, 0302, "", 012345, 0);
    check(answered(1, 0) && !mon_get_escape_local_off(1), "302B: skip, A 0, escape/local normal");
    call(&s, 0302, "", 012345, 0);
    check(answered(1, 0) && !mon_get_escape_local_off(1), "302B again: skip, A 0");

    MonSession n;
    mon_session_init(&n);
    n.terminal_no = 0u; /* a session with no terminal (mon_session_init gives terminal 1) */
    call(&n, 0303, "", 012345, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "303B") != NULL &&
              strstr(s_ctx.halt_reason, "no terminal") != NULL,
          "303B with no terminal (NPL: 33B) is not measured: stops by name");
    call(&n, 0302, "", 012345, 0);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "302B") != NULL &&
              strstr(s_ctx.halt_reason, "no terminal") != NULL,
          "302B with no terminal (NPL: 33B) is not measured: stops by name");
    (void)mon_session_serve(before);
}

/* An ESCAPE typed while 303B has escape and local off is kept, and 302B carries it out: the program
 * ends there, with no USER BREAK line (nd-lang probe M2EL, lane 2: ESCAPE typed in a busy loop after
 * 303B, the program went on and printed B, then 302B did not come back and the @ prompt came with no
 * text; NPL RP-P2-MONCALLS.NPL ELON: 5WESC set and no user escape handler, XBRTWT). */
static void escape_kept_while_escape_local_off(void)
{
    MonSession s;
    MonSession *before = mon_session();
    uint8_t b = 0;
    bool brk = false;
    typed_session(&s, 0, 0);
    call(&s, 0303, "", 012345, 0);
    s_keys = "\033";
    check(mon_console_poll_user_break() == 0,
          "ESCAPE typed after 303B: no break while the program computes");
    check(mon_tin_take(false, &b, &brk) != MON_TIN_BYTE,
          "ESCAPE typed after 303B: kept, never read as 33B");
    check(mon_console_poll_user_break() == 0,
          "ESCAPE typed after 303B: kept once, the poll after it finds nothing");
    call(&s, 0302, "", 012345, 0);
    check(s_ctx.program_ended && s_ctx.halt_requested && !s_ctx.user_break,
          "302B after a kept ESCAPE: the program ends there, no USER BREAK line");
    check(!mon_get_escape_local_off(1), "302B after a kept ESCAPE: escape/local normal again");
    call(&s, 0302, "", 012345, 0);
    check(answered(1, 0) && !s_ctx.program_ended,
          "302B after that: skip, A 0, the ESCAPE is not kept twice");
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

/* 230B GetEscLocalChars from an ND-100 background program on terminal 1: back at P+1 (the manual's
 * form has no error return) with A 000033B, local character 0 in the left byte and ESCAPE 33B in the
 * right one, for T 1, 0 and 200B alike; T as it was (nd-lang
 * docs/measurements/escape-local-chars-2026-12-07.md, probe ELOCA, lane 2). */
static void escape_local_chars(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 033) && s_cpu.t == 1, "230B T 1: P+1, A 33B (local 0, ESCAPE 33B)");
    call(&s, 0230, "", 012345, 0);
    check(answered(0, 033) && s_cpu.t == 0, "230B T 0: the same");
    call(&s, 0230, "", 012345, 0200);
    check(answered(0, 033) && s_cpu.t == 0200, "230B T 200B: the same");
    /* terminal 39, a telnet terminal of the lane-2 machine (nd-lang
     * docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md, ELOCA there): the same answers */
    s.terminal_no = 39u;
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 033) && s_cpu.t == 1, "230B on terminal 39, T 1: P+1, A 33B (ELOCA there)");
    call(&s, 0230, "", 012345, 0200);
    check(answered(0, 033) && s_cpu.t == 0200, "230B on terminal 39, T 200B: the same");
    s.terminal_no = 0u;
    call(&s, 0230, "", 012345, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "230B") != NULL &&
              strstr(s_ctx.halt_reason, "no terminal") != NULL,
          "230B from a program with no terminal is not measured: stops by name");
    (void)mon_session_serve(before);
}

/* 332B TerminalLineInfo from an ND-100 background program on terminal 1, T 1: functions 1, 2, 0, 2
 * the skip return with A 0; function 3 back at P+1 with 201B; T as it was (nd-lang
 * docs/measurements/terminal-line-info-2026-12-07.md, probe TLINA, lane 2). */
static void terminal_line_info(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0332, "", 1, 1);
    check(answered(1, 0) && s_cpu.t == 1 && mon_get_continue_after_errors(1), "332B 1: skip, A 0, continue on");
    call(&s, 0332, "", 2, 1);
    check(answered(1, 0), "332B 2: skip, A 0");
    call(&s, 0332, "", 0, 1);
    check(answered(1, 0) && !mon_get_continue_after_errors(1), "332B 0: skip, A 0, continue off");
    call(&s, 0332, "", 2, 1);
    check(answered(1, 0), "332B 2 again: skip, A 0");
    call(&s, 0332, "", 3, 1);
    check(answered(0, 0201) && s_cpu.t == 1, "332B 3: P+1, A 201B");
    call(&s, 0332, "", 4, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "332B") != NULL, "332B 4: not measured, stops by name");
    call(&s, 0332, "", 1, 2);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "332B") != NULL, "332B device 2: stops by name");
    /* On telnet terminal 39, T 1: the same answers (nd-lang
     * docs/measurements/terminal-line-info-telnet-2026-12-11.md, probe TLINA, lane 2). */
    s.terminal_no = 39u;
    call(&s, 0332, "", 1, 1);
    check(answered(1, 0) && s_cpu.t == 1 && mon_get_continue_after_errors(1), "332B 1 on terminal 39: skip, A 0");
    call(&s, 0332, "", 2, 1);
    check(answered(1, 0), "332B 2 on terminal 39: skip, A 0");
    call(&s, 0332, "", 0, 1);
    check(answered(1, 0) && !mon_get_continue_after_errors(1), "332B 0 on terminal 39: skip, A 0");
    call(&s, 0332, "", 3, 1);
    check(answered(0, 0201) && s_cpu.t == 1, "332B 3 on terminal 39: P+1, A 201B");
    s.terminal_no = 0u;
    call(&s, 0332, "", 1, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "332B") != NULL,
          "332B from a program with no terminal: stops by name");
    (void)mon_session_serve(before);
}

/* 300B SetEscapeHandling and 301B StopEscapeHandling from an ND-100 background program on terminal 1:
 * both the skip return with A 0 (nd-lang docs/measurements/user-escape-nd100-2026-12-07.md, probe EUSLA,
 * lane 2). 300B takes the handler's address in A. */
static void user_escape_calls(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0300, "", 044, 1);
    check(answered(1, 0) && mon_get_user_escape_enabled(1) && mon_get_user_escape_address(1) == 044u,
          "300B: skip, A 0, handler 44B on");
    call(&s, 0301, "", 012345, 1);
    check(answered(1, 0) && !mon_get_user_escape_enabled(1), "301B: skip, A 0, handler off");
    /* the same as LANE2, not SYSTEM (nd-lang probe EUSLA, lane-2 run EUW2, 2026-12-22): skip, A 0 */
    check(mon_session_set_user(&s, "LANE2") == MON_PASSWORD_OK, "LANE2 on the program's terminal");
    call(&s, 0300, "", 044, 1);
    check(answered(1, 0) && mon_get_user_escape_enabled(1) &&
              mon_get_user_escape_address(1) == 044u,
          "300B as LANE2: skip, A 0, handler 44B on (EUW2)");
    call(&s, 0301, "", 012345, 1);
    (void)mon_session_serve(before);
}

/* ESCAPE into the handler 300B set (BUGS.md M84; nd-lang docs/measurements/user-escape-nd100-2026-12-07.md):
 * EUSLA, ESCAPE in 1B, and EUSLB, ESCAPE in 267B TimeOut, both went on at the handler with A 4, T 4214B,
 * X the handler, L 177777B, D the program's D; neither call came back. With no handler, 1B still ends
 * the program with a user break (escape_break above). */
static int escape_at_handler(uint16_t at)
{
    return s_ctx.escape_to_handler && s_ctx.escape_p == at && s_ctx.escape_a == 4u &&
           s_ctx.escape_t == 04214u && s_ctx.escape_x == at && s_ctx.escape_l == 0177777u &&
           !s_ctx.halt_requested && !s_ctx.user_break;   /* the run library gives no answer and no skip */
}

static void escape_to_handler(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = keys_read, .peek_char = keys_peek,
                             .char_available = keys_there, .peek_waiting = keys_waiting};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    call(&s, 0300, "", 031, 1);
    s_keys = "\033";
    call(&s, 1, "", 0, 1);
    check(escape_at_handler(031), "1B and ESCAPE with a handler: on at the handler, A 4 T 4214B X 31B L 177777B");
    /* the same as LANE2 (nd-lang probe EUSLA, lane-2 run EUW2, 2026-12-22): A 4, T 4214B, X 44B, L 177777B, D the
     * program's own; the handler of this test is at 31B */
    {
        MonSession l;
        mon_session_init(&l);
        l.console = &keys;
        check(mon_session_set_user(&l, "LANE2") == MON_PASSWORD_OK, "LANE2 for the ESCAPE");
        call(&l, 0300, "", 031, 1);
        s_keys = "\033";
        call(&l, 1, "", 0, 1);
        check(
            escape_at_handler(031),
            "1B and ESCAPE with a handler as LANE2: on at the handler, the same registers (EUW2)");
        call(&l, 0301, "", 0, 1);
        (void)mon_session_serve(&s);
        call(&s, 0300, "", 031, 1);
    }
    /* 267B: A the address of a list (NoTimeUnits, UnitType) = (5670B, 1), as EUSLB */
    s_mem[0400] = 0410u;
    s_mem[0401] = 0411u;
    s_mem[0410] = 05670u;
    s_mem[0411] = 1u;
    s_keys = "\033";
    s_keep_mem = 1;
    call(&s, 0267, "", 0400, 5);
    s_keep_mem = 0;
    check(escape_at_handler(031) && *s_keys == '\0', "267B and ESCAPE with a handler: on at the handler, ESCAPE taken");
    /* 310B In8AndFlag (EUSLD) and the program computing (EUSLE): the same registers */
    s_keys = "\033";
    call(&s, 0310, "", 0, 1);
    check(escape_at_handler(031) && *s_keys == '\0', "310B and ESCAPE with a handler: on at the handler (EUSLD)");
    s_keys = "\033";
    memset(&s_ctx, 0, sizeof s_ctx);
    (void)mon_session_serve(&s);
    check(mon_console_computing_to_handler(&s_ctx) == 1 && escape_at_handler(031) && *s_keys == '\0',
          "computing and ESCAPE with a handler: on at the handler (EUSLE)");
    call(&s, 0301, "", 0, 1);
    s_keys = "\033";
    call(&s, 1, "", 0, 1);
    check(s_ctx.halt_requested && s_ctx.user_break && !s_ctx.escape_to_handler,
          "1B and ESCAPE after 301B: a user break again");
    {
        /* ESCAPE while the program computes after 60B 15B set the ESC restart address: on lane 2 the program went
         * on at the address of 15B's first parameter with the registers of its last 60B call (A as answered, D T X
         * as given), not those it had in its loop (nd-lang probe MR15E, 2026-12-23, WSL ~/laneB-keep/qmr15e4: "R
         * 000000 000006 000003 000004" after A D T X 1234 2345 3456 4567 in the loop; BUGS M190). */
        MonNd500Cpu* cpu = mon_nd500_cpu(0);
        const MonNd500Cpu was = *cpu;
        cpu->break_addr = 030u;
        cpu->break_terminal =
            mon_session()->terminal_no; /* MR15E: the 15B and the ESCAPE on one terminal */
        cpu->have_regs60 = true;
        cpu->regs60_a = 0; cpu->regs60_d = 6; cpu->regs60_t = 3; cpu->regs60_x = 4; cpu->regs60_l = 2;
        cpu->regs60_b = 02602u;
        s_keys = "\033";
        memset(&s_ctx, 0, sizeof s_ctx);
        s_ctx.escape_b_host = 1;
        (void)mon_session_serve(&s);
        const int r190 = mon_console_computing_to_handler(&s_ctx);
        check(r190 == 1 && s_ctx.escape_to_handler && s_ctx.escape_p == 030u &&
                  s_ctx.escape_a == 0 && s_ctx.escape_set_d && s_ctx.escape_d == 6 && s_ctx.escape_t == 3 &&
                  s_ctx.escape_x == 4 && s_ctx.escape_set_b && s_ctx.escape_b == 02602u && !s_ctx.halt_requested &&
                  *s_keys == '\0',
              "computing and ESCAPE after 60B 15B: on at the restart address with the last 60B registers (MR15E)");
        *cpu = was;
    }
    (void)mon_session_serve(before);
    s_keys = "";
    s_n = 0;
}

/* 277B DisableLocal and 276B EnableLocal from an ND-100 background program on terminal 1: the skip
 * return with A 0 each time, twice in a row too (nd-lang docs/measurements/local-function-2026-12-07.md,
 * probe LOCFA, lane 2). 276B takes the local handler's address in A. */
static void local_function_calls(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0277, "", 012345, 1);
    check(answered(1, 0) && !mon_get_local_handler_enabled(1), "277B: skip, A 0, local function off");
    call(&s, 0276, "", 0123, 1);
    check(answered(1, 0) && mon_get_local_handler_enabled(1) && mon_get_local_handler_address(1) == 0123u,
          "276B: skip, A 0, local handler 123B");
    call(&s, 0276, "", 0123, 1);
    check(answered(1, 0), "276B again: skip, A 0");
    call(&s, 0277, "", 012345, 1);
    check(answered(1, 0) && !mon_get_local_handler_enabled(1), "277B after 276B: skip, A 0, off");
    s.terminal_no = 0u;
    call(&s, 0277, "", 012345, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "277B") != NULL, "277B with no terminal: stops by name");
    (void)mon_session_serve(before);
}

/* The LOCAL character into the handler 276B set: nd-lang probe LOCFB on lane 2 (docs/measurements/
 * local-function-2026-12-07.md there): terminal 1's local character 0 typed while the program waited in
 * 267B TimeOut went on at the handler with A 4, T 4214B, X the handler, L 177777B, D the program's D - the
 * same as ESCAPE into a 300B handler (EUSLB); the 267B did not come back. A NUL read by 1B while the
 * handler is on is not measured and stops by name. */
static int s_nul;   /* NUL bytes waiting (a C text cannot hold them) */
static int nul_read(void *c)
{
    (void)c;
    if (s_nul == 0) return -1;
    s_nul--;
    return 0;
}
static int nul_peek(void *c)
{
    (void)c;
    return s_nul > 0 ? 0 : -1;
}
static bool nul_there(void *c)
{
    (void)c;
    return s_nul > 0;
}
static size_t nul_waiting(void *c, uint8_t *out, size_t max)
{
    (void)c;
    size_t n = 0;
    while (n < (size_t)s_nul && n < max) out[n++] = 0u;
    return (size_t)s_nul;
}

static bool nul_typed(void *c)
{
    (void)c;
    return true;
}

/* The LOCAL character typed while 303B ELOFF has escape and local off, with a 276B handler on: nd-lang probe
 * M2LO on lane 2 (boot 532, WSL ~/mlow-keep/b532-transcript.txt). Typed in a busy loop after 303B, the loop ran
 * to its end and the program printed its next letter; at the 302B it went on at the handler, the 302B's own
 * answer never came, and the handler got A 0 and D T X L as at the 302B call (L 33B, the MON's address). A
 * LOCAL typed in a wait while off was not measured and stops by name. BUGS.md M83. */
static void local_kept_while_escape_local_off(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = nul_read, .peek_char = nul_peek,
                             .char_available = nul_there, .peek_waiting = nul_waiting};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    call(&s, 0276, "", 031, 1);
    call(&s, 0303, "", 0101, 1);
    s_nul = 1;
    memset(&s_ctx, 0, sizeof s_ctx);
    (void)mon_session_serve(&s);
    check(mon_console_computing_to_handler(&s_ctx) == 0 && !s_ctx.escape_to_handler && s_nul == 0,
          "LOCAL typed after 303B while computing: taken and kept, the program goes on (M2LO)");
    memset(&s_ctx, 0, sizeof s_ctx);
    (void)mon_session_serve(&s);
    check(mon_console_computing_to_handler(&s_ctx) == 0 && !s_ctx.escape_to_handler,
          "LOCAL kept: the next poll finds nothing");
    call(&s, 0302, "", 0102, 1);
    check(s_ctx.escape_to_handler && s_ctx.escape_p == 031u && s_ctx.escape_a == 0u && s_ctx.escape_t == 1u &&
              s_ctx.escape_x == 0100u && s_ctx.escape_l == 0u && !s_ctx.halt_requested,
          "302B after a kept LOCAL: on at the handler, A 0, T X L as at the call (M2LO)");
    check(!mon_get_escape_local_off(1), "302B after a kept LOCAL: escape/local normal again");
    call(&s, 0302, "", 0102, 1);
    check(answered(1, 0) && !s_ctx.escape_to_handler, "302B after that: skip, A 0, the LOCAL is not kept twice");
    /* in a wait while off: not measured */
    call(&s, 0303, "", 0101, 1);
    s_nul = 1;
    call(&s, 0310, "", 0, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "303B") != NULL,
          "LOCAL typed in a 310B wait after 303B: not measured, stops by name");
    s_nul = 0;
    call(&s, 0302, "", 0, 1);
    call(&s, 0277, "", 0, 1);
    mon_terminal_state_reset();
    (void)mon_session_serve(before);
    s_n = 0;
}

static void local_to_handler(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = nul_read, .peek_char = nul_peek,
                             .char_available = nul_there, .peek_waiting = nul_waiting};
    static ConsoleIO typed = {.write_char = out_put, .read_char = nul_read, .peek_char = nul_peek,
                              .char_available = nul_there, .peek_waiting = nul_waiting, .is_typed = nul_typed};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    call(&s, 0276, "", 031, 1);
    s_mem[0400] = 0410u;
    s_mem[0401] = 0411u;
    s_mem[0410] = 05670u;
    s_mem[0411] = 1u;
    s_nul = 1;
    s_keep_mem = 1;
    call(&s, 0267, "", 0400, 5);
    s_keep_mem = 0;
    check(escape_at_handler(031) && s_nul == 0,
          "267B and the LOCAL character with a 276B handler: on at the handler, A 4 T 4214B X 31B L 177777B (LOCFB)");
    s_nul = 1;
    call(&s, 1, "", 0, 1);
    check(escape_at_handler(031) && s_nul == 0,
          "1B and the LOCAL character with a 276B handler: on at the handler (LOCFC)");
    /* 310B In8AndFlag, T 1: the same (LOCFD); on a typed console too, whose driver takes the bytes in
     * as they come (mon_tin_arrive): the LOCAL character is left for the handler, not put in the buffer */
    s_nul = 1;
    call(&s, 0310, "", 0, 1);
    check(escape_at_handler(031) && s_nul == 0,
          "310B and the LOCAL character with a 276B handler: on at the handler (LOCFD)");
    s.console = &typed;
    s_nul = 1;
    call(&s, 0310, "", 0, 1);
    check(escape_at_handler(031) && s_nul == 0 && s.tin_count == 0u,
          "310B on a typed console and the LOCAL character: on at the handler, nothing in the buffer (LOCFD)");
    /* The program computes, in no call (LOCFF): the run library asks between slices */
    s_nul = 1;
    memset(&s_ctx, 0, sizeof s_ctx);
    (void)mon_session_serve(&s);
    check(mon_console_computing_to_handler(&s_ctx) == 1 && escape_at_handler(031) && s_nul == 0,
          "computing and the LOCAL character with a 276B handler: on at the handler (LOCFF)");
    memset(&s_ctx, 0, sizeof s_ctx);
    check(mon_console_computing_to_handler(&s_ctx) == 0 && !s_ctx.escape_to_handler,
          "computing, nothing typed: nothing");
    s.console = &keys;
    s_nul = 0;
    call(&s, 0277, "", 0, 1);
    s_nul = 1;
    memset(&s_ctx, 0, sizeof s_ctx);
    (void)mon_session_serve(&s);
    check(mon_console_computing_to_handler(&s_ctx) == 0 && s_nul == 1,
          "computing and a NUL with no 276B handler: left for the program");
    s_nul = 0;
    /* terminal 39 (nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md): 276B the skip
     * return with A 0 (LOCFA there), and the NUL typed in a 267B wait goes to the handler (LOCFB there) */
    s.terminal_no = 39u;
    call(&s, 0276, "", 031, 1);
    check(answered(1, 0) && mon_get_local_handler_enabled(1) && mon_get_local_handler_address(1) == 031u &&
              mon_local_goes_to_handler(0u),
          "276B on terminal 39: skip, A 0, the NUL goes to the handler (LOCFA, LOCFB there)");
    call(&s, 0277, "", 0, 1);
    (void)mon_session_serve(before);
}

/* 227B SetEscLocalChars from an ND-100 background program on terminal 1, COS-CONN-TO-E02's form at its end
 * (T 1, A 000033B): nd-lang probe ELOCB on lane 2 (docs/measurements/escape-local-chars-2026-12-07.md there):
 * back at P+1 with A and T as loaded; 230B then gives what was set - 433B after A 433B (local character 1),
 * 33B again after A 33B. An escape character other than 33B is not measured and stops by name. */
static void set_escape_local_chars(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0227, "", 0433, 1);
    check(answered(0, 0433) && s_cpu.t == 1u, "227B A 433B: P+1, A T as loaded (ELOCB)");
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 0433), "230B after it: 433B, local character 1 (ELOCB)");
    call(&s, 0227, "", 033, 1);
    check(answered(0, 033), "227B A 33B: P+1, A as loaded (ELOCB)");
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 033), "230B after it: 33B (ELOCB)");
    /* A 066433B, local character 155B, as ERFAR-S, START-OSEBERG and UTBILDNING give it (nd-lang probe M2EC on
     * lane 2, 2026-12-22, run as LANE2): P+1, A T as loaded; 230B then 066433B. */
    call(&s, 0227, "", 066433, 1);
    check(answered(0, 066433) && s_cpu.t == 1u, "227B A 66433B: P+1, A T as loaded (M2EC)");
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 066433), "230B after it: 66433B, local character 155B (M2EC)");
    call(&s, 0227, "", 033, 1);
    call(&s, 0227, "", 034, 1);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "227B") != NULL,
          "227B with an escape character other than 33B: not measured, stops by name");
    /* terminal 39 (nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md, ELOCB there) */
    s.terminal_no = 39u;
    call(&s, 0227, "", 0433, 1);
    check(answered(0, 0433) && s_cpu.t == 1u, "227B on terminal 39, A 433B: P+1, A T as loaded (ELOCB there)");
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 0433), "230B on terminal 39 after it: 433B (ELOCB there)");
    call(&s, 0227, "", 033, 1);
    call(&s, 0230, "", 012345, 1);
    check(answered(0, 033), "230B on terminal 39 after 227B A 33B: 33B (ELOCB there)");
    (void)mon_session_serve(before);
}

/* 306B GetTerminalMode from an ND-100 background program on terminal 1 (nd-lang
 * docs/measurements/get-terminal-mode-2026-12-07.md, probe GTMOA, lane 2): T 1 the skip return with the
 * terminal's mode bits (10B there); T 0 and 777B back at P+1 with 33B, T 200B with 240B; T kept. */
static void get_terminal_mode(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    (void)mon_session_serve(&s);
    mon_set_terminal_mode(1, 010);
    call(&s, 0306, "", 012345, 1);
    check(answered(1, 010) && s_cpu.t == 1, "306B T 1: skip, the mode 10B");
    call(&s, 0306, "", 012345, 0);
    check(answered(0, 033) && s_cpu.t == 0, "306B T 0: P+1, 33B");
    call(&s, 0306, "", 012345, 0200);
    check(answered(0, 0240) && s_cpu.t == 0200, "306B T 200B: P+1, 240B");
    call(&s, 0306, "", 012345, 0777);
    check(answered(0, 033), "306B T 777B: P+1, 33B");
    call(&s, 0306, "", 012345, 5);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "306B") != NULL, "306B T 5: not measured, stops by name");

    /* Terminal 1 and terminal 39 (47B), both with a session (nd-lang
     * docs/measurements/get-terminal-mode-other-terminal-2026-12-12.md, probe GTMOB, lane 2): terminal 1 at
     * 17B, terminal 39 at 10B. T 1 is the caller's own terminal; T 47B is terminal 39 from either; T 50B 33B
     * (no terminal there). Here the second terminal is the first free one of the list, n. */
    static MonSession t2;
    mon_session_init(&t2);
    char why2[128] = "";
    const uint16_t n = mon_session_add_why(&t2, 0, why2, sizeof why2);
    if (n == 0) printf("  second terminal: %s\n", why2);
    check(n != 0 && n != 050 && !is_terminal(050), "a session on a second terminal; 50B no terminal");
    mon_set_terminal_mode(1, 017);
    (void)mon_session_serve(&t2);
    mon_set_terminal_mode(1, 010);
    call(&t2, 0306, "", 012345, 1);
    check(answered(1, 010), "306B on the second terminal, T 1: skip, its own mode 10B (GTMOB)");
    call(&t2, 0306, "", 012345, n);
    check(answered(1, 010) && s_cpu.t == n, "306B on the second terminal, T its own number: skip, 10B (GTMOB)");
    call(&t2, 0306, "", 012345, 050);
    check(answered(0, 033), "306B on the second terminal, T 50B: P+1, 33B (GTMOB)");
    call(&t2, 0306, "", 012345, 0);
    check(answered(0, 033), "306B on the second terminal, T 0: P+1, 33B (GTMOB)");
    (void)mon_session_serve(&s);
    call(&s, 0306, "", 012345, 1);
    check(answered(1, 017), "306B on terminal 1, T 1: skip, 17B (GTMOB)");
    call(&s, 0306, "", 012345, n);
    check(answered(1, 010), "306B on terminal 1, T the second terminal: skip, its mode 10B (GTMOB)");
    mon_session_remove(&t2);
    call(&s, 0306, "", 012345, n);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "306B") != NULL,
          "306B T 47B with nobody on terminal 39: its start mode is not kept, stops by name");
    (void)mon_session_serve(before);
}

/* 260B UserControl from an ND-100 background program on terminal 1 with T 1, as COS-CONN-TO-E02 calls it
 * (A 156B): back at P+1 with A 240B, for A 156B and 0 alike; T kept (nd-lang
 * docs/measurements/user-control-2026-12-07.md, probe USCNA, lane 2). */
static void user_control(void)
{
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    call(&s, 0260, "", 0156, 1);
    check(answered(0, 0240) && s_cpu.t == 1, "260B T 1, A 156B: P+1, A 240B");
    call(&s, 0260, "", 0, 1);
    check(answered(0, 0240) && s_cpu.t == 1, "260B T 1, A 0: P+1, A 240B");
    /* Other devices (nd-lang probes USCNB with A 0, USCNC with A 156B, lane 2): the same answer */
    static const uint16_t devs[] = {0, 2, 5, 040, 0400, 0177776};
    for (size_t k = 0; k < sizeof devs / sizeof devs[0]; k++) {
        call(&s, 0260, "", 0156, devs[k]);
        check(answered(0, 0240) && s_cpu.t == devs[k] && !s_ctx.halt_requested, "260B T another device, A 156B: P+1, A 240B (USCNC)");
        call(&s, 0260, "", 0, devs[k]);
        check(answered(0, 0240) && s_cpu.t == devs[k] && !s_ctx.halt_requested, "260B T another device, A 0: P+1, A 240B (USCNB)");
    }
    /* From the telnet terminal 39 (nd-lang docs/measurements/user-control-other-terminal-2026-12-12.md, probe USCNA,
     * commands USC2, lane 2): the same answers as on terminal 1 */
    mon_session_set_terminal(&s, 047);
    call(&s, 0260, "", 0156, 1);
    check(answered(0, 0240) && s_cpu.t == 1 && !s_ctx.halt_requested, "260B on terminal 39, T 1, A 156B: P+1, A 240B (USC2)");
    call(&s, 0260, "", 0, 1);
    check(answered(0, 0240) && s_cpu.t == 1 && !s_ctx.halt_requested, "260B on terminal 39, T 1, A 0: P+1, A 240B (USC2)");
    (void)mon_session_serve(before);
}

/* 313B InBufferState from an ND-100 background program on terminal 1, nothing typed ahead (nd-lang
 * docs/measurements/in-buffer-state-nd100-2026-12-07.md, probe IBSTA, lane 2): T 1 the skip return with
 * A 0 and X 0; T 0 back at P+1 with 240B. */
static void in_buffer_state(void)
{
    static ConsoleIO keys = {.write_char = out_put, .read_char = keys_read, .peek_char = keys_peek,
                             .char_available = keys_there, .peek_waiting = keys_waiting};
    MonSession s;
    MonSession *before = mon_session();
    mon_session_init(&s);
    s.console = &keys;
    s_keys = "";
    call(&s, 0313, "", 012345, 1);
    check(answered(1, 0) && s_cpu.x == 0, "313B T 1, nothing typed: skip, A 0, X 0");
    call(&s, 0313, "", 012345, 0);
    check(answered(0, 0240), "313B T 0: P+1, 240B");
    call(&s, 0313, "", 012345, 2);
    check(s_ctx.halt_requested && strstr(s_ctx.halt_reason, "313B") != NULL, "313B T 2: stops by name");
    /* From the telnet terminal 39, nothing typed (probe IBSTA, commands USC2, lane 2): as on terminal 1 */
    mon_session_set_terminal(&s, 047);
    s_keys = "";
    call(&s, 0313, "", 012345, 1);
    check(answered(1, 0) && s_cpu.x == 0 && !s_ctx.halt_requested, "313B on terminal 39, T 1, nothing typed: skip, A 0, X 0 (USC2)");
    call(&s, 0313, "", 012345, 0);
    check(answered(0, 0240), "313B on terminal 39, T 0: P+1, 240B (USC2)");
    (void)mon_session_serve(before);
    s_n = 0;
}

/* The logical-device database (mon_device_records.h, sintranx PLAN C9): the type and the mode are the
 * terminal's. Lane 2, terminal 39: a type set while logged in stayed over LOGOUT and a new log-in (TTL);
 * a log-in clears only mode bit 4B, 17B became 13B and 10B stayed 10B (TML, probe GTMOB). The start type
 * comes from the host's DEVICES.JSON (owner 2026-12-12: 93); a device it gives none reads 0. */
static void device_records(void)
{
    char why[256] = "";
    char path[600];
    MonLogIn l;
    users_file();
    if (!s_a.listed) (void)mon_session_add(&s_a, 50);
    (void)mon_session_serve(&s_a);
    mon_set_terminal_type(1u, 77);
    mon_terminal_mode_of(1u, 017);
    (void)mon_command_logout(" NOW", why, sizeof why);
    mon_login_begin(&l, &s_a);
    typed(&l, "LANE3\r\r");
    check(mon_login_done(&l, true) == MON_LOGIN_IN, "log in again");
    check(mon_get_terminal_type(1u) == 77, "the type stays over LOGOUT and a new log-in (TTL)");
    check(s_a.terminals[1].terminal_mode == 013 && mon_device_record(s_a.terminal_no)->mode == 013,
          "a log-in clears mode bit 4B only: 17B gives 13B (TML)");
    mon_terminal_mode_of(1u, 010);
    (void)mon_command_logout(" NOW", why, sizeof why);
    mon_login_begin(&l, &s_a);
    typed(&l, "LANE3\r\r");
    (void)mon_login_done(&l, true);
    check(s_a.terminals[1].terminal_mode == 010, "10B stays 10B over a new log-in (TML)");
    s_n = 0;
    s_out[0] = '\0';

    /* DFLAG and BRECH are words of the terminal's datafield: 71B on terminal 50 is seen by a session on
     * another terminal asking for device 50, and so is BRECH; the log-out clears
     * 5IESC (CPRLOGOUT, RP-P2-1.NPL 072177B). */
    mon_set_escape_enabled(1u, false);
    mon_device_record(s_a.terminal_no)->brech = TERM_BRECH_ECHO;
    (void)mon_session_serve(&s_b);
    check(!mon_get_escape_enabled(s_a.terminal_no) && !mon_escape_enabled_in(&s_a, 1u),
          "71B on terminal 50 is in its datafield: another session reads ESCAPE off (DFLAG 5IESC)");
    check((mon_device_record(s_a.terminal_no)->dflag & MON_DFLAG_5IESC) != 0u, "5IESC in the record");
    check(mon_terminal_flags_get(s_a.terminal_no).brechofl == TERM_BRECH_ECHO,
          "BRECH of terminal 50 read from another session is the record's");
    check(mon_get_escape_enabled(1u), "the other session's own terminal keeps ESCAPE on");
    (void)mon_session_serve(&s_a);
    (void)mon_command_logout(" NOW", why, sizeof why);
    check(mon_escape_enabled_in(&s_a, 1u) &&
          (mon_device_record(s_a.terminal_no)->dflag & MON_DFLAG_5IESC) == 0u,
          "the log-out clears 5IESC in the record (CPRLOGOUT)");
    mon_login_begin(&l, &s_a);
    typed(&l, "LANE3\r\r");
    (void)mon_login_done(&l, true);
    s_n = 0;
    s_out[0] = '\0';

    /* DFLAG bit 0 is 5ECHO (J, K03 and N500 symbol tables, BUGS M125): one copy, in the record. TTGET
     * sets it when a read finds nothing waiting (13-MRES-SINI 110616B), a new line clears it. */
    mon_device_record(s_a.terminal_no)->dflag |= MON_DFLAG_5ECHO;
    check(mon_driver_echo(&s_a), "5ECHO is read from the record (DFLAG bit 0)");
    mon_driver_echo_set(&s_a, false);
    check((mon_device_record(s_a.terminal_no)->dflag & MON_DFLAG_5ECHO) == 0u && !mon_driver_echo(&s_a),
          "5ECHO cleared in the record");
    mon_driver_echo_set(&s_a, true);
    check((mon_device_record(s_a.terminal_no)->dflag & MON_DFLAG_5ECHO) != 0u, "5ECHO set in the record");
    mon_driver_echo_set(&s_a, false);

    (void)snprintf(path, sizeof path, "%s/DEVICES.JSON", s_root);
    FILE* f = fopen(path, "w");
    check(f != NULL, "DEVICES.JSON written");
    if (!f) return;
    (void)fputs("{ \"terminal_type\": 93, \"devices\": [ { \"device\": 36, \"terminal_type\": 0 } ] }\n", f);
    (void)fclose(f);
    mon_device_records_reset();
    check(mon_terminal_type_free(047u) == 93 && mon_terminal_type_free(1u) == 93, "start type 93 from DEVICES.JSON");
    check(mon_terminal_type_free(044u) == 0, "a device DEVICES.JSON gives 0 reads 0");
    check(mon_terminal_type_free(011u) == 0 && mon_device_record(011u) == NULL, "no record for a number that is no terminal");
    check(mon_device_record(047u)->mode == MON_DEVICE_MODE_START, "start mode 10B");
    check(mon_device_record(047u)->dflag == MON_DFLAG_5ECHO,
          "a free terminal starts with DFLAG 1, the image value (lane 2: 1 in the image, 1 in memory for terminal 39)");
    (void)remove(path);
    mon_device_records_reset();
    check(mon_terminal_type_free(047u) == 0, "no DEVICES.JSON: type 0");
}

/* mon_shutdown gives back the files the console session holds: the terminal's scratch file
 * mon_init opened (auto scratch 64) is closed, and stays on the disk. A file left open could not
 * be deleted on Windows after a stop (sintranx unit core: SCRATCH/SCRATCH01.DATA, errno 13). */
static void shutdown_closes_files(void)
{
    const int was = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    mon_init();
    MonSession *console = &mon_system()->console;
    MonSession *before = mon_session_serve(console);
    const int opened = mon_ensure_scratch_file(); /* as a front end does before a program */
    (void)mon_session_serve(before);
    printf("     scratch file %d, terminal %u\n", opened, (unsigned)console->terminal_no);
    int open_before = 0;
    for (size_t i = 0; i < sizeof console->open_files / sizeof console->open_files[0]; i++)
    {
        open_before += console->open_files[i].in_use ? 1 : 0;
    }
    mon_shutdown();
    int open_after = 0;
    for (size_t i = 0; i < sizeof console->open_files / sizeof console->open_files[0]; i++)
    {
        open_after += (console->open_files[i].in_use || console->open_files[i].host_file) ? 1 : 0;
    }
    check(open_before > 0, "shutdown: the scratch file was open after mon_init");
    check(open_after == 0, "shutdown: the console session holds no open file after mon_shutdown");
    mon_config_set_auto_scratch_64(was);
}

/* Open files of a session, scratch file included. */
static int open_count(const MonSession *s)
{
    int n = 0;
    for (size_t i = 0; i < sizeof s->open_files / sizeof s->open_files[0]; i++)
    {
        n += s->open_files[i].in_use ? 1 : 0;
    }
    return n;
}

/* BUGS.md M231: the terminal's scratch file is open from the log-in, before any program has run. Lane 2 boot 197
 * (new-planc DOCLO1, SYSTEM on terminal 1, WSL ~/mlow-keep/b197-session.log lines 94-96): the first
 * LIST-OPEN-FILES,, after log-in, with only LIST-BATCH-PROCESS typed before it and no program run, listed
 * "FILE NUMBER 000100 : (PACK-ONE:SCRATCH)SCRATCH01:DATA;1". Whether the log-in or the first command opens it
 * is not told apart by that boot; the log-in is taken. */
static void login_opens_scratch(void)
{
    const int was = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    static MonSession one;
    mon_session_init(&one);
    one.console = &s_io;
    check(mon_session_add(&one, 0) != 0, "M231: a terminal for the log-in");
    char path[600];
    (void)snprintf(path, sizeof path, "%s/SCRATCH", s_root);
    (void)mkdir(path, 0755);
    (void)snprintf(path, sizeof path, "%.400s/%.64s.DATA", s_root, one.scratch_file + 1);
    for (char *c = strchr(path + strlen(s_root), ')'); c != NULL; c = NULL)
    {
        *c = '/';
    }
    FILE *f = fopen(path, "ab");
    check(f != NULL, "M231: the terminal's scratch file on the disc");
    if (f != NULL)
    {
        (void)fclose(f);
    }
    MonLogIn l;
    mon_login_begin(&l, &one);
    typed(&l, "lane2\r\r");
    check(mon_login_done(&l, true) == MON_LOGIN_IN, "M231: log-in as LANE2");
    MonSession *before = mon_session_serve(&one);
    const OpenFileEntry *scr = mon_file_table_get(64);
    check(scr != NULL && scr->in_use && scr->is_terminal_scratch,
          "M231: after the log-in, no program run: 100B is the terminal's scratch file");
    (void)mon_session_serve(before);
    mon_session_end(&one);
    mon_session_remove(&one);
    mon_config_set_auto_scratch_64(was);
}

/* A host without a console (sintranx) started twice in one process: mon_init, the console off the list
 * (mon_session_remove), a terminal's program, mon_shutdown, and again. The console is put on the list only
 * the first time mon_system() is used, so at the second mon_init it is already off it; a session off the
 * list holds no scratch file (mon_file_table_close_terminal_scratch), so mon_init must not open one for it.
 * Before: the second mon_init opened SCRATCH01 for the console, mon_session_remove(NULL) found it off the
 * list and left it open, and the first terminal's open of its SCRATCH01 was refused as open by another
 * (-2109; sintranx BUGS S107, found by its unit test nd100_user_break_running_files). */
static void second_start_without_console(void)
{
    const int was = mon_config_get_auto_scratch_64();
    mon_config_set_auto_scratch_64(1);
    MonSession *console = &mon_system()->console;
    static MonSession one;
    /* The terminal's scratch file on the disc, as a SINTRAN root has it (sintranx makes it): mon_init opens
     * it as it is. */
    char path[600];
    (void)snprintf(path, sizeof path, "%s/SCRATCH", s_root);
    (void)mkdir(path, 0755);
    (void)snprintf(path, sizeof path, "%s/SCRATCH/SCRATCH01.DATA", s_root);
    FILE *f = fopen(path, "ab");
    check(f != NULL, "SCRATCH01.DATA made");
    if (f != NULL)
    {
        (void)fclose(f);
    }
    /* sintranx's kernel thread serves the console when it starts ndmonlib */
    MonSession *served_before = mon_session_serve(console);
    for (int start = 1; start <= 2; start++)
    {
        mon_init();
        mon_session_remove(NULL);
        char what[96];
        (void)snprintf(what, sizeof what, "start %d: the console, off the list, holds no file", start);
        check(!console->listed && open_count(console) == 0, what);
        mon_session_init(&one);
        check(mon_session_add(&one, 0) == 1, "with no console the first terminal is 1");
        MonSession *before = mon_session_serve(&one);
        const int scratch = mon_ensure_scratch_file();
        (void)mon_session_serve(before);
        (void)snprintf(what, sizeof what, "start %d: the terminal's program has SCRATCH01 as 100B (got %d)", start,
                       scratch);
        check(scratch == 64, what);
        mon_session_end(&one);
        mon_session_remove(&one);
        mon_shutdown();
    }
    (void)mon_session_serve(served_before);
    mon_session_init(console); /* back on the list, as at the start */
    mon_config_set_auto_scratch_64(was);
}

/* ---- The start of ndmonlib for a host that runs programs (MON_HOST_START): the sequence nd100x's
 * nd100x_ndmon_enable made itself until 2026-12-19 (nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md step C) ---- */
static void host_start(void)
{
    char why[200] = "";
    static ConsoleIO con;
    check(mon_host_start(sizeof(MonSystem) + 2u, sizeof(MonSession), sizeof(MonProgram), s_root, "GUEST", &con, why,
                         sizeof why) == -1 &&
              why[0] != '\0',
          "a host built with another MonSystem: -1, the record named");
    why[0] = '\0';
    check(MON_HOST_START(s_root, "GUEST", &con, why, sizeof why) == 0, "the host starts ndmonlib");
    check(strcmp(mon_config_get_current_user(), "GUEST") == 0, "the user given is the current user");
    check(strcmp(mon_config_get_sintran_root(), s_root) == 0, "the root given is the SINTRAN root");
    check(mon_file_table_get_console() == &con, "the console given is the console");
    check(MON_HOST_START(NULL, NULL, NULL, why, sizeof why) == 0 && strcmp(mon_config_get_current_user(), "SYSTEM") == 0 &&
              mon_file_table_get_console() == NULL && strcmp(mon_config_get_sintran_root(), s_root) == 0,
          "no user: SYSTEM; no console: none; no root: the root stays");
}

/* 5ECHO off for the FIRST session that starts on a terminal, too (sintranx BUGS S120). Before, the
 * session cleared 5ECHO only in its own field while the records were unread, then mon_session_add read
 * the terminal's record before the session was on the list, so the record took the start value 1 and the
 * session began with the driver's echo on: an ESCAPE typed while escape was off (a program looping on
 * 323B) came in as an ordinary byte and was echoed, which lane 2 never does (nd-lang
 * docs/measurements/escape-user-break-lane2-2026-12-20.md section 5.2). Only the first session paid. */
static void echo_off_first_session(void)
{
    static MonSession f;
    MonSession *before = mon_session();
    mon_device_records_reset();
    mon_session_init(&f);
    const uint16_t n = mon_session_add(&f, 0u);
    check(n != 0u, "a free terminal for the session");
    check(n != 0u && !mon_driver_echo(&f) && (mon_device_record(n)->dflag & MON_DFLAG_5ECHO) == 0u,
          "the first session on a terminal starts with 5ECHO off in the record (S120)");
    mon_session_remove(&f);
    (void)mon_session_serve(before);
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
    boot_header();
    log_in();
    commands();
    starts();
    files();
#ifndef _WIN32
    fifos();
#endif
    passwords();
    user_calls();
    user_entry();
    program_end_terminal();
    nd100_program_end_calls();
    escape_break();
    echo_apart();
    count_break();
    escape_typed_while_off();
    all_echoed();
    vtm_key_timing();
    escape_local_function();
    escape_kept_while_escape_local_off();
    escape_local_chars();
    terminal_line_info();
    user_escape_calls();
    escape_to_handler();
    local_function_calls();
    local_to_handler();
    local_kept_while_escape_local_off();
    set_escape_local_chars();
    get_terminal_mode();
    user_control();
    in_buffer_state();
    terminals();
    no_console();
    background_programs();
    rt_programs();
    user_device2();
    device_records();
    shutdown_closes_files();
    second_start_without_console();
    login_opens_scratch();
    host_start();
    enter_counts_at_start();
    echo_off_first_session();
    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf %s", s_root);
    if (system(cmd) != 0)
    {
        s_failed++;
    }
    printf("sessions: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
