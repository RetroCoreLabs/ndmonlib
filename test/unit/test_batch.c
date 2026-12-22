/*
 * test_batch.c - SINTRAN III batch jobs (include/ndmon/mon_batch.h): APPEND-BATCH, LIST-BATCH-QUEUE,
 * DELETE-BATCH-QUEUE-ENTRY, LIST-BATCH-PROCESS while a job runs, and the job itself run in a session of its
 * own, against the bytes SINTRAN III VSX/500 L wrote on lane 2 (nd-lang
 * docs/measurements/batch-jobs-2026-12-09.md, jobs BJ1 to BJ7).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#define _XOPEN_SOURCE 700
#include "ndmon/mon.h"
#include "ndmon/mon_batch.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_mode.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_session.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NL "\r\n"

static int s_failed = 0;
static char s_root[64];
static char s_out[16384];
static size_t s_n = 0;
static MonCommandStep s_step;
static unsigned s_ready_n = 0;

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

static const char *const own[] = {"EXIT"};

/* A line and its answers, as the shells type them; the result of the last step. */
static int type(const char *line, const char *a, const char *b, const char *c)
{
    const char *const answers[3] = {a, b, c};
    int i = 0;
    s_n = 0;
    s_out[0] = '\0';
    int r = mon_command_begin(line, own, 1u, &s_step);
    while (r == MON_COMMAND_ASK)
    {
        for (const char *p = s_step.prompt; *p; p++)
        {
            put(NULL, *p);
        }
        if (i == 3 || answers[i] == NULL)
        {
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
    return r;
}

static void told(const char *line, const char *a, const char *b, const char *c, const char *text)
{
    const int r = type(line, a, b, c);
    const int ok = r == MON_COMMAND_DONE && strcmp(s_out, text) == 0;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
}

static void stops(const char *line)
{
    const int r = type(line, NULL, NULL, NULL);
    if (r != MON_COMMAND_NOT_SUPPORTED)
    {
        printf("got %d [%s]\n", r, s_out);
    }
    check(r == MON_COMMAND_NOT_SUPPORTED && s_step.why[0] != '\0', line);
}

/* A file under the root with even parity, as the lane-2 job files were written. */
static void file_with(const char *host, const char *bytes, size_t len)
{
    char path[256];
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    for (size_t k = 0; k < len; k++)
    {
        const int c = (unsigned char)bytes[k];
        int ones = 0;
        for (int b = 0; b < 7; b++)
        {
            ones += (c >> b) & 1;
        }
        (void)fputc(c | ((ones & 1) << 7), f);
    }
    (void)fclose(f);
}
#define FILE_WITH(host, lit) file_with((host), (lit), sizeof(lit) - 1u)

/* The bytes of a host file, parity off. */
static void holds(const char *host, const char *text)
{
    char path[256], got[8192];
    size_t n = 0;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "rb");
    if (f != NULL)
    {
        n = fread(got, 1, sizeof got - 1u, f);
        (void)fclose(f);
    }
    for (size_t i = 0; i < n; i++)
    {
        got[i] = (char)(got[i] & 0x7F);
    }
    got[n] = '\0';
    if (f == NULL || strcmp(got, text) != 0)
    {
        printf("holds [%s]\nwant  [%s]\n", got, text);
    }
    check(f != NULL && strcmp(got, text) == 0, host);
}

static void ready(unsigned n, void *ctx)
{
    (void)ctx;
    s_ready_n = n;
}

/* The host's part: in the batch session, the next job begun, each line carried out as at the @ prompt with the
 * job's console as the console, then the end. The begin's result. */
static MonSession s_batch;
static int run_job(char *why, size_t why_max)
{
    MonSession *before = mon_session_serve(&s_batch);
    ConsoleIO *console = mon_file_table_get_console();
    int r = mon_batch_job_begin(1u, why, why_max);
    if (r == 1)
    {
        char line[256];
        mon_file_table_set_console(mon_mode_console());
        while (mon_mode_next(line, sizeof line, why, why_max) == MON_MODE_RUN)
        {
            const int c = mon_command_begin(line, own, 1u, &s_step);
            if (c == MON_COMMAND_NO_SUCH)
            {
                /* what the shells print for a name that is no command and no program (lane 2, BJ1) */
                const char *t = "\"NOSUCHCMD\"" NL "NO SUCH FILE NAME" NL NL;
                for (const char *p = t; *p; p++)
                {
                    mon_mode_console()->write_char(mon_mode_console()->context, *p);
                }
            }
        }
        (void)mon_batch_job_end(1u, why, why_max);
    }
    mon_file_table_set_console(console);
    (void)mon_session_serve(before);
    return r;
}

static void setup(void)
{
    char path[256];
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_batch_XXXXXX");
    if (mkdtemp(s_root) == NULL)
    {
        exit(2);
    }
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    FILE *f = fopen(path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs("{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0},"
                "{\"name\":\"LANE2\",\"directory_index\":0,\"user_index\":9}]}",
                f);
    (void)fclose(f);
    (void)snprintf(path, sizeof path, "%s/SYSTEM", s_root);
    (void)mkdir(path, 0700);
    mon_config_set_sintran_root(s_root);
    mon_init();
    mon_file_table_init();
    mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
    mon_cpu_rate_set(MON_CPU_ND100, 1000u);
    mon_file_table_set_console(&s_io);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    mon_session_init(&s_batch);
    s_batch.console = &s_io;
}

static int rm_entry(const char *p, const struct stat *st, int flag, struct FTW *w)
{
    (void)st;
    (void)flag;
    (void)w;
    return remove(p);
}

/* The batch heading and end as lane 2 wrote them (BO1), at the pinned clock. */
static void heading(char *out, size_t max, const char *date)
{
    (void)snprintf(out, max,
                   "\f" NL " SINTRAN III - VSX/500 L" NL NL " --- SINTRAN III BATCH PROCESSOR ---" NL NL
                   " USER SYSTEM ENTERED AT%s" NL NL NL "MAXIMUM TIME IS      1 MINUTES" NL "\f" NL,
                   date);
}

static void ending(char *out, size_t max, const char *date)
{
    (void)snprintf(out, max,
                   " BATCH USER LOGGED OUT AT%s" NL NL " ND-100 CPU TIME USED IS    0 SECS" NL
                   " TIME LOGGED ON IS    0 SECS\f" NL,
                   date);
}

static void commands(void)
{
    /* the files are there, as on lane 2 when these were typed */
    FILE_WITH("SYSTEM/BJ5.BATC", "@ENTER SYSTEM,,,\r@CC BJ5\r@LOGOUT\r@CC AFTER LOGOUT\r");
    FILE_WITH("SYSTEM/BO5.SYMB", "");
    FILE_WITH("SYSTEM/BJ1.BATC", "");
    FILE_WITH("SYSTEM/BO1.SYMB", "");
    told("ABORT-BATCH 1", NULL, NULL, NULL, NL " BATCH PROCESS PASSIVE" NL);
    told("APPEND-BATCH 2,BJ5:BATC,BO5:SYMB", NULL, NULL, NULL, NL "BATCH PASSIVE" NL);
    told("APPEND-BATCH 9,BJ5:BATC,BO5:SYMB", NULL, NULL, NULL, NL " NO SUCH BATCH" NL);
    told("BATCH", NULL, NULL, NULL, NL "BATCH NUMBER =      1" NL);
    check(mon_batch_bind(1u, &s_batch) == 0, "the host's session is batch process 1");
    told("WHO-IS-ON", NULL, NULL, NULL, NL "===>      1  SYSTEM" NL "        670  SYSTEM" NL);
    told("LIST-BATCH-QUEUE", "1", NULL, NULL, "BATCH NUMBER: 1" NL "EMPTY" NL);
    stops("APPEND-BATCH 1,NOSUCHJ:BATC,BO5:SYMB");
    stops("APPEND-BATCH 1,BJ1,BO1:SYMB");
    stops("APPEND-BATCH 1,BJ1:BATC,TERMINAL");
}

static void jobs(void)
{
    char date[64], want[4096], head[512], end[256];
    char why[300] = "";
    check(type("DATCL", NULL, NULL, NULL) == MON_COMMAND_DONE, "DATCL");
    (void)snprintf(date, sizeof date, "%.*s", (int)strcspn(s_out, "\r"), s_out);
    heading(head, sizeof head, date);
    ending(end, sizeof end, date);
    mon_batch_set_ready(ready, NULL);

    /* BJ1 (without its program run): a command error goes on, a name that is no command goes on, two ESC end the
     * job and the next @ENTER is a second job into the same output file */
    FILE_WITH("SYSTEM/BJ1.BATC", "@ENTER SYSTEM,,,\r@CC BJ1 START\r@LIST-BATCH-PROCESS\r@DELETE-FILE NOSUCHF\r"
                                 "@CC AFTER ERROR\r@NOSUCHCMD\r@CC NOT RUN\r\033\033@ENTER SYSTEM,,,\r@CC JOB TWO\r\033\033");
    FILE_WITH("SYSTEM/BO1.SYMB", "");
    told("APPEND-BATCH 1,BJ1:BATC,BO1:SYMB", NULL, NULL, NULL, NL);
    check(s_ready_n == 1u, "the host is told process 1 has a job");
    check(run_job(why, sizeof why) == 1, "BJ1: the first job runs");
    check(run_job(why, sizeof why) == 1, "BJ1: the second job of the same file runs");
    check(run_job(why, sizeof why) == 0, "BJ1: then nothing");
    (void)snprintf(want, sizeof want,
                   "%s@CC BJ1 START\r" NL NL "@LIST-BATCH-PROCESS\r" NL NL "      1 ACTIVE, USER SYSTEM LOGGED IN" NL
                   "      2 PASSIVE" NL "      3 PASSIVE" NL "      4 PASSIVE" NL "      5 PASSIVE" NL NL
                   "@DELETE-FILE NOSUCHF\r" NL NL "NO SUCH FILE NAME" NL "@CC AFTER ERROR\r" NL NL "@NOSUCHCMD\r" NL
                   "\"NOSUCHCMD\"" NL "NO SUCH FILE NAME" NL NL "@CC NOT RUN\r" NL NL NL "%s"
                   "%s@CC JOB TWO\r" NL NL NL "%s",
                   head, end, head, end);
    holds("SYSTEM/BO1.SYMB", want);

    /* BJ3 waiting, BJ2 and BJ4 behind it: LIST-BATCH-QUEUE lists the two waiting, the last with a space */
    FILE_WITH("SYSTEM/BJ2.BATC", "@CC NO ENTER\r\033\033");
    FILE_WITH("SYSTEM/BJ4.BATC", "@ENTER SYSTEM,,,\r@CC BJ4\r");
    FILE_WITH("SYSTEM/BO2.SYMB", "");
    FILE_WITH("SYSTEM/BO4.SYMB", "");
    told("APPEND-BATCH 1,BJ2:BATC,BO2:SYMB", NULL, NULL, NULL, NL);
    told("APPEND-BATCH", "1", "BJ4:BATC", "BO4:SYMB",
         "BATCH NUMBER: 1" NL "INPUT FILE: BJ4:BATC" NL "OUTPUT FILE: BO4:SYMB" NL NL);
    told("LIST-BATCH-QUEUE 1", NULL, NULL, NULL,
         "      1  (SYSTEM)BJ2:BATC BO2:SYMB" NL "      2  (SYSTEM)BJ4:BATC BO4:SYMB " NL);
    told("DELETE-BATCH-QUEUE-ENTRY 1,BJ4:BATC,BO4:SYMB", NULL, NULL, NULL, "NO SUCH ENTRY" NL);
    stops("ABORT-BATCH 1");
    /* BJ2: no @ENTER first: on lane 2 a BATCH ERROR on the error device, nothing in BO2 - not built, stops by name */
    why[0] = '\0';
    check(run_job(why, sizeof why) == -1 && strstr(why, "@ENTER") != NULL, "BJ2: no @ENTER first stops by name");
    holds("SYSTEM/BO2.SYMB", "");
    check(run_job(why, sizeof why) == 1, "BJ4 runs");
    (void)snprintf(want, sizeof want, "%s@CC BJ4\r" NL NL NL "%s", head, end);
    holds("SYSTEM/BO4.SYMB", want);

    /* BJ5: LOGOUT in a batch job is ILLEGAL COMMAND and aborts it; the output file is appended to; after the abort the
     * process is not on WHO-IS-ON */
    FILE_WITH("SYSTEM/BJ5.BATC", "@ENTER SYSTEM,,,\r@CC BJ5\r@LOGOUT\r@CC AFTER LOGOUT\r");
    FILE_WITH("SYSTEM/BO5.SYMB", "");
    told("APPEND-BATCH 1,BJ5:BATC,BO5:SYMB", NULL, NULL, NULL, NL);
    check(run_job(why, sizeof why) == 1, "BJ5 runs");
    told("APPEND-BATCH 1,BJ5:BATC,BO5:SYMB", NULL, NULL, NULL, NL);
    check(run_job(why, sizeof why) == 1, "BJ5 again");
    char one[2048];
    (void)snprintf(one, sizeof one,
                   "%s@CC BJ5\r" NL NL "@LOGOUT\r" NL NL "ILLEGAL COMMAND" NL " *** BATCH JOB ABORTED ***" NL NL "%s",
                   head, end);
    (void)snprintf(want, sizeof want, "%s%s", one, one);
    holds("SYSTEM/BO5.SYMB", want);
    told("WHO-IS-ON", NULL, NULL, NULL, NL "===>      1  SYSTEM" NL);
    told("LIST-BATCH-PROCESS", NULL, NULL, NULL,
         NL "      1 IDLE,    NO USER LOGGED IN" NL "      2 PASSIVE" NL "      3 PASSIVE" NL "      4 PASSIVE" NL
            "      5 PASSIVE" NL NL);

    /* BJ6: a user that does not exist: on lane 2 a BATCH ERROR on the error device - not built */
    FILE_WITH("SYSTEM/BJ6.BATC", "@ENTER NOSUCHUSER,,,\r@CC BJ6\r\033\033");
    told("APPEND-BATCH 1,BJ6:BATC,BO5:SYMB", NULL, NULL, NULL, NL);
    check(run_job(why, sizeof why) == -1 && strstr(why, "NOSUCHUSER") != NULL, "BJ6: no such user stops by name");
    holds("SYSTEM/BO5.SYMB", want);
    (void)mon_batch_abort(1u);
}


/* The batch job's files, as 143B gives them (nd-lang probe MEXA, docs/measurements/
 * execution-info-kinds-lane2-2026-12-19.md section 4: T 101B the batch input, D 102B the output): the batch-input
 * file is open while its job runs, the output file opened after it takes the next number, and both are closed
 * at the end. */
static void numbers(void)
{
    char why[300] = "";
    FILE_WITH("SYSTEM/BJ7.BATC", "@ENTER SYSTEM,,,\r@CC BJ7\r");
    FILE_WITH("SYSTEM/BO7.SYMB", "");
    told("APPEND-BATCH 1,BJ7:BATC,BO7:SYMB", NULL, NULL, NULL, NL);
    MonSession *before = mon_session_serve(&s_batch);
    ConsoleIO *console = mon_file_table_get_console();
    const int r = mon_batch_job_begin(1u, why, sizeof why);
    if (r != 1) printf("BJ7: begin %d, %s\n", r, why);
    check(r == 1, "BJ7 begins");
    int in = 0, out = 0;
    const int kind = mon_mode_job_files(&in, &out);
    printf("BJ7: kind %d, input %o, output %o\n", kind, (unsigned)in, (unsigned)out);
    /* lane 2 (nd-lang execution-info-kinds-lane2-2026-12-19.md section 7): @LIST-OPEN-FILES in the job gave 100B
     * (SCRATCH)SCRATCH35:DATA, 101B the batch-input file, 102B the output file; batch process 2 had SCRATCH36 */
    check(kind == 1 && in == 0101 && out == 0102, "BJ7: a batch job, input 101B, output 102B");
    OpenFileEntry *scr = mon_file_table_get(0100);
    check(scr != NULL && scr->in_use && strstr(scr->host_path, "SCRATCH35") != NULL,
          "BJ7: 100B is batch process 1's scratch file SCRATCH35");
    if (r == 1)
    {
        char line[256];
        mon_file_table_set_console(mon_mode_console());
        while (mon_mode_next(line, sizeof line, why, sizeof why) == MON_MODE_RUN)
        {
            (void)mon_command_begin(line, own, 1u, &s_step);
        }
        (void)mon_batch_job_end(1u, why, sizeof why);
    }
    mon_file_table_set_console(console);
    while (mon_batch_job_begin(1u, why, sizeof why) == 1)
    {
        (void)mon_batch_job_end(1u, why, sizeof why);
    }
    check(in < FILE_NUMBER_MIN || !mon_file_table_get(in)->in_use, "BJ7: its input closed after the job");
    check(out < FILE_NUMBER_MIN || !mon_file_table_get(out)->in_use, "BJ7: its output closed after the job");
    (void)mon_session_serve(before);
}

/* TERMINAL-STATUS while a batch job is in @HOLD (nd-lang ue-installer-commands-lane2-2026-12-21.md section 5.21, probe
 * MTS3T on lane 2): the job TSJ:BATC (@HOLD 120,2) showed "    670 SYSTEM           HOLD         0     0  HOLD 120,2";
 * BCH01's RT description had word 0 (TLNK, the time-queue link) 177777B and word 13B (WLINK) 0. TERMS (L07 S3CP
 * 115100B-115117B): WLINK 0 and TLNK not 0 give " HOLD". After the HOLD the job goes on, and the row is no longer HOLD. */
static void held(void)
{
    char why[300] = "";
    FILE_WITH("SYSTEM/TSJ.BATC", "@ENTER SYSTEM,,,\r@HOLD 120,2\r@CC AFTER\r\033\033");
    FILE_WITH("SYSTEM/TSJO.SYMB", "");
    told("APPEND-BATCH 1,TSJ:BATC,TSJO:SYMB", NULL, NULL, NULL, NL);
    const MonCommandFn ts = mon_command_at_door("TERMINAL-STATUS", MON_DOOR_70B_ND100);
    check(ts != NULL, "TERMINAL-STATUS has a 70B door");
    MonSession *before = mon_session_serve(&s_batch);
    ConsoleIO *console = mon_file_table_get_console();
    const int r = mon_batch_job_begin(1u, why, sizeof why);
    check(r == 1, "TSJ begins");
    char line[256];
    int c = -1;
    mon_file_table_set_console(mon_mode_console());
    if (r == 1 && mon_mode_next(line, sizeof line, why, sizeof why) == MON_MODE_RUN)
    {
        c = mon_command_begin(line, own, 1u, &s_step);
    }
    mon_file_table_set_console(console);
    check(c == MON_COMMAND_WAIT, "TSJ: @HOLD 120,2 waits");
    (void)mon_session_serve(before);
    s_n = 0;
    s_out[0] = '\0';
    mon_file_table_set_console(&s_io);
    const int t = ts ? ts(" 670,,,", why, sizeof why) : -1;
    mon_file_table_set_console(console);
    if (t != MON_COMMAND_DONE)
        printf("got %d [%s] %s\n", t, s_out, why);
    check(t == MON_COMMAND_DONE &&
              strcmp(s_out, NL " LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND" NL
                               "    670 SYSTEM           HOLD         0     0  HOLD 120,2" NL) == 0,
          "MTS3T: a batch job in @HOLD 120,2: its row shows HOLD and the HOLD line");
    /* CPU-MIN of a minute or more: TERMS divides every row's CPU time by 9TIM2 with RDIV (NDInsight
     * command-processor/TERMINAL-STATUS-ROW.md, 115121B-115136B); 9TIM2 (004122B) read on lane 2 2026-12-22 through
     * the monitor's data page table: 3000 (MON lane low, run qtim2). 2 minutes 30 s of CPU print 2. */
    {
        const uint64_t rate = mon_system()->cpu_per_second[MON_CPU_ND100];
        const uint64_t ran = s_batch.cpu_instructions[MON_CPU_ND100];
        mon_system()->cpu_per_second[MON_CPU_ND100] = 1000u;
        s_batch.cpu_instructions[MON_CPU_ND100] = 150000u;   /* 150 s */
        s_n = 0;
        s_out[0] = '\0';
        mon_file_table_set_console(&s_io);
        const int t2 = ts ? ts(" 670,,,", why, sizeof why) : -1;
        mon_file_table_set_console(console);
        if (t2 != MON_COMMAND_DONE)
            printf("got %d [%s] %s\n", t2, s_out, why);
        check(t2 == MON_COMMAND_DONE &&
                  strcmp(s_out, NL " LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND" NL
                                   "    670 SYSTEM           HOLD         2     0  HOLD 120,2" NL) == 0,
              "a batch job in @HOLD with 2 min 30 s of CPU: CPU-MIN 2 (9TIM2 3000)");
        mon_system()->cpu_per_second[MON_CPU_ND100] = rate;
        s_batch.cpu_instructions[MON_CPU_ND100] = ran;
    }
    (void)mon_session_serve(&s_batch);
    mon_file_table_set_console(mon_mode_console());
    while (mon_mode_next(line, sizeof line, why, sizeof why) == MON_MODE_RUN)
    {
        (void)mon_command_begin(line, own, 1u, &s_step);
    }
    (void)mon_batch_job_end(1u, why, sizeof why);
    mon_file_table_set_console(console);
    (void)mon_session_serve(before);
}

/* A batch job running a program (lane 2, MON lane low 2026-12-22, WSL ~/laneB-keep/qtsb/run1): TSL:BATC ran PMBRN (a
 * CPU loop that gives TIME-USED through 70B) on batch processor 1; PMTS1 on terminal 1 showed
 * "    670 SYSTEM           USER         0     0  TIME-USED" twice, 20 s apart. */
static void running_job(void)
{
    char why[300] = "";
    FILE_WITH("SYSTEM/TSL.BATC", "@ENTER SYSTEM,,,\r@CC ONE\r@CC TWO\r\033\033");
    FILE_WITH("SYSTEM/TSLO.SYMB", "");
    told("APPEND-BATCH 1,TSL:BATC,TSLO:SYMB", NULL, NULL, NULL, NL);
    const MonCommandFn ts = mon_command_at_door("TERMINAL-STATUS", MON_DOOR_70B_ND100);
    MonSession *before = mon_session_serve(&s_batch);
    ConsoleIO *console = mon_file_table_get_console();
    const int r = mon_batch_job_begin(1u, why, sizeof why);
    check(r == 1, "TSL begins");
    char line[256];
    mon_file_table_set_console(mon_mode_console());
    if (r == 1 && mon_mode_next(line, sizeof line, why, sizeof why) == MON_MODE_RUN)
        (void)mon_command_begin(line, own, 1u, &s_step);
    mon_file_table_set_console(console);
    /* the job's program is running: loaded, not inside a call that waits, its last 70B line TIME-USED */
    const bool was = s_batch.program.loaded;
    s_batch.program.loaded = true;
    s_batch.mon_call_waits = false;
    (void)snprintf(s_batch.last_command, sizeof s_batch.last_command, "%s", "TIME-USED");
    (void)mon_session_serve(before);
    s_n = 0;
    s_out[0] = '\0';
    mon_file_table_set_console(&s_io);
    const int t = ts ? ts(" 670,,,", why, sizeof why) : -1;
    mon_file_table_set_console(console);
    if (t != MON_COMMAND_DONE)
        printf("got %d [%s] %s\n", t, s_out, why);
    check(t == MON_COMMAND_DONE &&
              strcmp(s_out, NL " LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND" NL
                               "    670 SYSTEM           USER         0     0  TIME-USED" NL) == 0,
          "qtsb: a batch job running a program: USER, its last 70B line");
    s_batch.program.loaded = was;
    (void)mon_session_serve(&s_batch);
    mon_file_table_set_console(mon_mode_console());
    while (mon_mode_next(line, sizeof line, why, sizeof why) == MON_MODE_RUN)
        (void)mon_command_begin(line, own, 1u, &s_step);
    (void)mon_batch_job_end(1u, why, sizeof why);
    mon_file_table_set_console(console);
    (void)mon_session_serve(before);
}

int main(void)
{
    setup();
    commands();
    numbers();
    held();
    running_job();
    jobs();
    mon_file_table_set_console(NULL);
    (void)nftw(s_root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    printf("batch: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
