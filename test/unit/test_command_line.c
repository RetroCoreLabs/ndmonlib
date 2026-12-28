/*
 * test_command_line.c - a command line at the @ prompt (include/ndmon/mon_command_line.h): the
 * lookup, the cut, the questions and the commands of the list, against what SINTRAN III VSX/500 L
 * printed on lane 2 (nd-lang docs/measurements/sintran-command-lines-2026-12-02.md).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#define _XOPEN_SOURCE 700
#include "ndmon/mon_mode.h"
#include "ndmon/mon.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_batch.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_segments.h"
#include "ndmon/mon_host_services.h"
#include "ndmon/mon_host_files.h"
#include "ndmon/mon_calling_gen.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_terminal_input.h"
#include "ndmon/mon_xat.h"
#include "ndmon/mon_rt_loader.h"
#include "ndmon/mon_rt.h"
#include "ndmon/mon_xmsg.h"
#include "support/mon_command_priv.h"

#include <ftw.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_failed = 0;
static char s_root[64];
static void list_reentrant_domains(void);
static void copy_file_to_terminal(void); /* LIST-REENTRANT with ND-500 standard domains, below */
static void indexed_pages_kept(void);
static char s_out[32768];
static size_t s_n = 0;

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

static const char *const own[] = {"LOGIN", "EXIT", "TYPE"};
#define OWN (sizeof own / sizeof own[0])
static MonCommandStep s_step;

/* A line and up to three answers: every prompt as the host prints it, the answer echoed with CR LF.
 * The result of the last step. */
static int type(const char *line, const char *a, const char *b, const char *c)
{
    const char *const answers[3] = {a, b, c};
    int i = 0;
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
        if (i == 3 || answers[i] == NULL)
        {
            return r;
        }
        for (const char *p = answers[i]; *p && !s_step.secret; p++)
        {
            put(NULL, *p);
        }
        put(NULL, '\r');
        put(NULL, '\n');
        r = mon_command_answer(answers[i++], &s_step);
    }
    return r;
}

static void told(const char *line, const char *a, const char *b, const char *text)
{
    const int r = type(line, a, b, NULL);
    const int ok = r == MON_COMMAND_DONE && strcmp(s_out, text) == 0;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
}

static void asked(const char *line, const char *a, const char *b, const char *text)
{
    const int r = type(line, a, b, NULL);
    const int ok = r == MON_COMMAND_ASK && strcmp(s_out, text) == 0;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
    mon_command_cancel();
}

static void stops(const char *line, const char *a)
{
    const int r = type(line, a, NULL, NULL);
    if (r != MON_COMMAND_NOT_SUPPORTED)
    {
        printf("got %d [%s]\n", r, s_out);
    }
    check(r == MON_COMMAND_NOT_SUPPORTED && s_step.why[0] != '\0', line);
}

/* HOLD's wait (MON_COMMAND_WAIT): the line gives the wait in milliseconds and the text before it; the wait's end
 * (an ESCAPE or the time) gives the text after it. */
static void waits(const char *line, long long ms, const char *before, bool escaped, const char *after)
{
    char head[sizeof s_out];
    const int r = type(line, NULL, NULL, NULL);
    int ok = r == MON_COMMAND_WAIT && s_step.wait_ms == ms && strcmp(s_out, before) == 0;
    if (!ok)
    {
        printf("got %d wait %lld [%s] %s\n", r, s_step.wait_ms, s_out, s_step.why);
    }
    (void)snprintf(head, sizeof head, "%s", s_out);
    if (r == MON_COMMAND_WAIT)
    {
        const int e = mon_command_wait_end(escaped, &s_step);
        const int ok2 = e == MON_COMMAND_DONE && strncmp(s_out, head, strlen(head)) == 0 &&
                        strcmp(s_out + strlen(head), after) == 0;
        if (!ok2)
        {
            printf("end %d [%s] %s\n", e, s_out, s_step.why);
        }
        ok = ok && ok2;
    }
    check(ok, line);
}

static int there(const char *host)
{
    char path[256];
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    return access(path, F_OK) == 0;
}

static void file(const char *host)
{
    char path[256];
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    f = fopen(path, "w");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fclose(f);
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
    static const char *const dirs[] = {"SYSTEM", "UTILITY", "LANE2", "ZZ1"};
    char path[256];
    FILE *f;
    (void)snprintf(s_root, sizeof s_root, "/tmp/ndmon_cmdline_XXXXXX");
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
                "{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0},"
                "{\"name\":\"FLOPPY-USER\",\"directory_index\":0,\"user_index\":1},"
                "{\"name\":\"UTILITY\",\"directory_index\":0,\"user_index\":2},"
                "{\"name\":\"ZZ1\",\"directory_index\":0,\"user_index\":10,"
                "\"ndfs.pages_reserved\":0,\"ndfs.pages_used\":0}]}", f);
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
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
}

#define NL "\r\n"

static void lookup(void)
{
    /* an empty line runs nothing; the prompt CR LF follows as after CC (lane 2, 2026-12-11: "@\r\n\r\n@" in the raw
     * session log, the echo and then the prompt; nd-lang probe NINB) */
    check(type("", NULL, NULL, NULL) == MON_COMMAND_EMPTY && strcmp(s_out, NL) == 0, "an empty line");
    check(type("  ", NULL, NULL, NULL) == MON_COMMAND_EMPTY && strcmp(s_out, NL) == 0, "spaces");
    check(type("L", NULL, NULL, NULL) == MON_COMMAND_DONE &&
          strcmp(s_out, NL "AMBIGUOUS COMMAND" NL NL) == 0, "L: AMBIGUOUS COMMAND");
    check(type("LOGIN X", NULL, NULL, NULL) == MON_COMMAND_HOST && s_step.own_index == 0u &&
          strcmp(s_step.params, " X") == 0, "LOGIN: the host's own");
    check(type("ty file", NULL, NULL, NULL) == MON_COMMAND_HOST && s_step.own_index == 2u, "ty: the host's TYPE");
    check(type("RECOVER X", NULL, NULL, NULL) == MON_COMMAND_NO_ROW && strcmp(s_step.command, "RECOVER") == 0 &&
          strcmp(s_step.params, " X") == 0, "RECOVER: no row");
    check(type("MYPROG A,B", NULL, NULL, NULL) == MON_COMMAND_NO_SUCH, "no command");
    /* a line that starts with a character that is no letter, digit, * or -: the empty-name record 255, nothing runs
     * (S3CP 054073B; lane 2, NDInsight S3CP-PARSER/TEST-VECTORS.md V5, V20-V23) */
    check(type(",X", NULL, NULL, NULL) == MON_COMMAND_EMPTY && strcmp(s_out, NL) == 0, "a line that begins with a comma: nothing");
    check(mon_command_own_clash(own, OWN) == 0u, "no own command is a SINTRAN III command");
    {
        static const char *const bad[] = {"EXIT", "HELP"};
        static const char *const part[] = {"STAT"};
        check(mon_command_own_clash(bad, 2u) == 2u, "HELP clashes");
        check(mon_command_own_clash(part, 1u) == 1u, "STAT fits a SINTRAN III command");
    }
}

static void the_list(void)
{
    const char *name;
    const char *const *all;
    const size_t n = mon_command_names(0, &all);
    unsigned doors = 0;
    for (size_t i = 0; (name = mon_command_row_at(i, &doors)) != NULL; i++)
    {
        const char *full = NULL;
        check(mon_command_find(0, name, strlen(name), &full) == 0 && strcmp(full, name) == 0 && doors != 0u, name);
    }
    check(mon_command_at_door("CREATE-FILE", MON_DOOR_70B_ND500) == mon_command_create_file &&
              mon_command_at_door("TERMINAL-MODE", MON_DOOR_317B) == mon_command_terminal_mode &&
              mon_command_at_door("TERMINAL-MODE", MON_DOOR_70B_ND500) == NULL &&
              mon_command_at_door("CC", MON_DOOR_70B_ND100) != NULL &&
              mon_command_at_door("TAKE-USER-SPACE", MON_DOOR_70B_ND100) == NULL &&
              mon_command_at_door("LIST-FILES", MON_DOOR_70B_ND100) != NULL,
          "the doors of a program");
    {
        FILE *f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_commands.txt", "r");
        char line[256];
        size_t k = 0;
        int same = f != NULL;
        while (f != NULL && fgets(line, sizeof line, f) != NULL)
        {
            char cmd[64], mark[64];
            if (line[0] == '#' || sscanf(line, "%63s %63s", cmd, mark) != 2)
            {
                continue;
            }
            same = same && k < n && mon_command_mark(k) == mark[0];
            k++;
        }
        if (f != NULL)
        {
            (void)fclose(f);
        }
        check(same && k == n, "the mark of every command is the data file's");
    }
}

static void create_delete(void)
{
    asked("CREATE-FILE", NULL, NULL, "FILE NAME: ");
    asked("CREATE-FILE", "CFA:DATA", NULL, "FILE NAME: CFA:DATA" NL "NUMBER OF PAGES: ");
    told("CREATE-FILE", "CFA:DATA", "", "FILE NAME: CFA:DATA" NL "NUMBER OF PAGES: " NL);
    check(there("LANE2/CFA.DATA"), "CFA:DATA made");
    /* nd-lang probe MTS1 c (docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.17 (1)): after
     * CREATE-FILE's questions answered, TERMINAL-STATUS shows the answer typed last as the LAST COMMAND */
    told("CREATE-FILE", "CFD:DATA", "0", "FILE NAME: CFD:DATA" NL "NUMBER OF PAGES: 0" NL);
    check(strcmp(mon_session()->last_command, "0") == 0,
          "MTS1 c: the answer typed last is the last command");
    told("CREATE-FILE CFA:DATA,0", NULL, NULL, NL "FILE ALREADY EXISTS" NL);
    told("CREATE-FILE,CFC:DATA,0", NULL, NULL, "");
    told("create-file cfb:data 0", NULL, NULL, "");
    check(there("LANE2/CFB.DATA") && there("LANE2/CFC.DATA"), "lower case, a space");
    told("CREATE-FILE CQ5 ,0", NULL, NULL, "");
    told("CREATE-FILE CQ6:DATA, 0", NULL, NULL, "");
    told("CREATE-FILE CQ7:,0", NULL, NULL, "");
    told("CREATE-FILE CQ8:DATA;0,0", NULL, NULL, "");
    check(there("LANE2/CQ5.DATA") && there("LANE2/CQ6.DATA") && there("LANE2/CQ7.DATA") && there("LANE2/CQ8.DATA"),
          "CQ5 to CQ8");
    told("CREATE-FILE", "CQ1:DATA,0", NULL, "FILE NAME: CQ1:DATA,0" NL);
    asked("CREATE-FILE CQ2,", NULL, NULL, "NUMBER OF PAGES: ");
    asked("CREATE-FILE ,", NULL, NULL, "NUMBER OF PAGES: ");
    told("CREATE-FILE CQ3:DATA", "0,5", NULL, "NUMBER OF PAGES: 0,5" NL);
    /* NAME, with one comma: NUMBER OF PAGES: asked, then the answer (nd-lang command file mlu, lane 2, SYSTEM, MON
     * lane low 2026-12-23, WSL ~/laneB-keep/qmlu and qmlt; list-termination-70b-lane2-2026-12-20.md section 4): 3 made
     * a file of 3 pages and an empty answer one of 0 pages, nothing printed; X NOT DECIMAL NUMBER; a file there FILE
     * ALREADY EXISTS; the name in quotes asked too, then ILLEGAL CHARACTER IN PARAMETER and nothing made */
    told("CREATE-FILE CQK:DATA,", "3", NULL, "NUMBER OF PAGES: 3" NL);
    told("CREATE-FILE CQL:DATA,", "", NULL, "NUMBER OF PAGES: " NL);
    check(there("LANE2/CQK.DATA") && there("LANE2/CQL.DATA"), "mlu: NAME, answered 3 and empty made the files");
    told("CREATE-FILE CQM:DATA,", "X", NULL, "NUMBER OF PAGES: X" NL NL "NOT DECIMAL NUMBER" NL);
    told("CREATE-FILE CQK:DATA,", "2", NULL, "NUMBER OF PAGES: 2" NL NL "FILE ALREADY EXISTS" NL);
    told("CREATE-FILE \"CQN:DATA\",", "3", NULL, "NUMBER OF PAGES: 3" NL NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    check(!there("LANE2/CQM.DATA") && !there("LANE2/CQN.DATA"), "mlu: X and the name in quotes made nothing");
    told("CREATE-FILE C_F:DATA,0", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("CREATE-FILE \"CFQ\",0", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("CREATE-FILE C_F:DATA,X", NULL, NULL, NL "NOT DECIMAL NUMBER" NL);
    told("CREATE-FILE A2345678901234567,0", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    told("CREATE-FILE AB:TYPES,0", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    told("CREATE-FILE (NOUSER)AB:DATA,0", NULL, NULL, NL "NO SUCH USER NAME IN MAIN DIRECTORY" NL);
    told("CREATE-FILE (SYSTEM)AB:DATA,0", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
    told("CREATE-FILE (ZZ1)AB:DATA,0", NULL, NULL, NL "NO SPACE IN DEFAULT DIRECTORIES" NL);
    /* Another user's directory goes by the caller's tier there, as through 70B (one routine,
     * mon_command_create_as; lane B, new-planc create-file-friend-access-lane2-2026-12-20.md, @ and 70B the
     * same): a friend with D makes the file in the owner's folder, one without D is refused; pages there stop. */
    {
        MonFriendSlot slots[MON_FRIEND_SLOTS];
        char fwhy[160];
        memset(slots, 0, sizeof slots);
        slots[0].used = true;
        (void)snprintf(slots[0].name, sizeof slots[0].name, "LANE2");
        slots[0].bits = MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_D;
        check(mon_config_write_friend_slots("UTILITY", slots, fwhy, sizeof fwhy) == 0,
              "LANE2 a friend of UTILITY, RWAD");
        told("CREATE-FILE (UTILITY)CQA:DATA,0", NULL, NULL, "");
        check(there("UTILITY/CQA.DATA") && !there("LANE2/CQA.DATA"),
              "CQA:DATA made in UTILITY's folder");
        stops("CREATE-FILE (UTILITY)CQB:DATA,2", NULL);
        slots[0].bits = MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C;
        check(mon_config_write_friend_slots("UTILITY", slots, fwhy, sizeof fwhy) == 0,
              "LANE2 a friend of UTILITY, RWAC");
        told("CREATE-FILE (UTILITY)CQC:DATA,0", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
        check(!there("UTILITY/CQC.DATA"), "no CQC:DATA in UTILITY's folder");
        memset(slots, 0, sizeof slots);
        check(mon_config_write_friend_slots("UTILITY", slots, fwhy, sizeof fwhy) == 0,
              "UTILITY's friends as before");
        char up[300];
        (void)snprintf(up, sizeof up, "%s/UTILITY/CQA.DATA", s_root);
        (void)unlink(up);
    }
    told("CREATE-FILE (LANE2)CQ9:DATA,2", NULL, NULL, "");
    told("CREATE-FILE AB:DATA,99999", NULL, NULL, NL "NO MORE PAGES AVAILABLE FOR THIS USER" NL);
    stops("CREATE-FILE CFE:DATA;2,0", NULL);
    stops("CREATE-FILE", ",0");
    told("DELETE-FILE", "", NULL, "FILE NAME: " NL NL "NO SUCH FILE NAME" NL);
    told("DELETE-FILE ,", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("DELETE-FILE CQ9:DATA,EXTRA,MORE", NULL, NULL, "");
    check(!there("LANE2/CQ9.DATA"), "CQ9:DATA deleted");
    told("DELETE-FILE \"CFA:DATA\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("DELETE-FILE (SYSTEM)X:DATA", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
    told("DELETE-FILE CQ", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    /* From a program (70B, ND-100): the name, spaces, then more text. MERO (NOTIS) on lane 2, MON lane low's boot 135,
     * 2026-12-25, as SYSTEM: the text at A was "DEL-FI SDB-APPDB-ORDB1:DATA", 9 spaces, "DEL-FI ", a 0 byte and more,
     * up to an apostrophe at byte 90; SDB-APPDB-ORDB1:DATA was deleted and nothing was printed. */
    {
        char dwhy[200];
        told("CREATE-FILE QD70:DATA,0", NULL, NULL, "");
        check(there("LANE2/QD70.DATA"), "QD70:DATA made");
        check(mon_command_delete_file("QD70:DATA         DEL-FI ", dwhy, sizeof dwhy) == MON_COMMAND_DONE,
              "MERO (boot 135): DELETE-FILE from a program with text after the name and spaces: done");
        check(!there("LANE2/QD70.DATA"), "MERO (boot 135): the file is deleted");
    }
}

/* The access word of a LANE2 file, or 0177777 when it cannot be read. */
static unsigned access_of(const char *name)
{
    char path[256], owner[64], why[200];
    unsigned word = 0177777u;
    (void)snprintf(path, sizeof path, "%s/LANE2/%s", s_root, name);
    if (mon_rights_of_file(path, &word, owner, sizeof owner, why, sizeof why) != 0) return 0177777u;
    return word & 077777u;
}

/* SET-FILE-ACCESS at the @ prompt as LANE2 (nd-lang docs/measurements/set-file-access-2026-12-09.md, lane 2,
 * commands SFA1 and SFA2) */
static void set_file_access(void)
{
#define PROMPT_OF(t) t " ACCESS (R,W,A,C,D IN COMBINATIONS OR N): "
    file("LANE2/SFA1.DATA");
    file("LANE2/SFA2.SYMB");
    file("LANE2/SFA3.DATA");
    asked("SET-FILE-ACCESS", NULL, NULL, "FILE NAME: ");
    asked("SET-FILE-ACCESS", "SFA1:DATA", "N", "FILE NAME: SFA1:DATA" NL PROMPT_OF("PUBLIC") "N" NL
          PROMPT_OF("FRIEND"));
    asked("SET-FILE-ACCESS SFA1:DATA", NULL, NULL, PROMPT_OF("PUBLIC"));
    asked("SET-FILE-ACCESS SFA1:DATA,", NULL, NULL, PROMPT_OF("PUBLIC"));
    asked("SET-FILE-ACCESS SFA1:DATA,R,,", NULL, NULL, PROMPT_OF("OWN"));
    asked("SET-FILE-ACCESS SFA1:DATA", "N", "R", PROMPT_OF("PUBLIC") "N" NL PROMPT_OF("FRIEND") "R" NL PROMPT_OF("OWN"));
    told("SET-FILE-ACCESS SFA1:DATA RWACD,RWACD,RWACD", NULL, NULL, "");
    check(access_of("SFA1.DATA") == MON_RIGHTS_WORD(037, 037, 037), "SFA1: RWACD in all three tiers");
    told("SET-FILE-ACCESS SFA1:DATA,R,R", "", NULL, PROMPT_OF("OWN") NL);
    check(access_of("SFA1.DATA") == MON_RIGHTS_WORD(1, 1, 037), "an empty answer keeps the own tier");
    told("SET-FILE-ACCESS SFA2 R,R,RWACD", NULL, NULL, "");
    check(access_of("SFA2.SYMB") == MON_RIGHTS_WORD(1, 1, 037), "no type: :SYMB");
    told("SET-FILE-ACCESS ZZNOFIL:DATA,R,R,R", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("SET-FILE-ACCESS SFA3:DATA,X,R,R", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("SET-FILE-ACCESS SFA3:DATA,NR,R,R", NULL, NULL, "");
    check(access_of("SFA3.DATA") == MON_RIGHTS_WORD(1, 1, 1), "NR is R");
    told("SET-FILE-ACCESS SFA3:DATA,rw,r,rwacd", NULL, NULL, "");
    check(access_of("SFA3.DATA") == MON_RIGHTS_WORD(3, 1, 037), "lower case letters");
    told("SET-FILE-ACCESS SFA3:DATA,N,N,N", NULL, NULL, "");
    told("SET-FILE-ACCESS SFA3:DATA,N,N,RWACD", NULL, NULL, "");
    check(access_of("SFA3.DATA") == MON_RIGHTS_WORD(0, 0, 037), "the owner sets the access after N,N,N");
    told("SET-FILE-ACCESS SFA1:DATA,R,R,R,R", NULL, NULL, "");
    check(access_of("SFA1.DATA") == MON_RIGHTS_WORD(1, 1, 1), "a fifth parameter is not looked at");
    told("SET-FILE-ACCESS (LANE2)SFA1:DATA RWACD,RWACD,RWACD", NULL, NULL, "");
    check(access_of("SFA1.DATA") == MON_RIGHTS_WORD(037, 037, 037), "(LANE2) on the own file");
    file("SYSTEM/SFAX.DATA");
    told("SET-FILE-ACCESS (SYSTEM)SFAX:DATA,R,R,RWACD", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
    told("SET-FILE-ACCESS SFA1:DATA,R,R,R,R,R", NULL, NULL, "");
#undef PROMPT_OF
}

static void rename_file(void)
{
    unsigned before = 99, after = 98;
    char path[256], why[200];
    file("LANE2/ABCDEF.DATA");
    file("LANE2/ONE.SYMB");
    (void)snprintf(path, sizeof path, "%s/LANE2/ABCDEF.DATA", s_root);
    check(mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 1, why, sizeof why) == 0, "a side file");
    check(mon_config_get_object_index("LANE2", "ABCDEF:DATA", NULL, NULL, &before), "an index");
    asked("RENAME-FILE", "AB", NULL, "FILE NAME: AB" NL "NEW FILE NAME AND TYPE: ");
    asked("RENAME-FILE AB,", NULL, NULL, "NEW FILE NAME AND TYPE: ");
    told("RENAME-FILE ABCDEF:DATA", "", NULL, "NEW FILE NAME AND TYPE: " NL);
    told("RENAME-FILE AB,XX:DATA", NULL, NULL, "");
    check(!there("LANE2/ABCDEF.DATA") && there("LANE2/XX.DATA") && there("LANE2/XX.DATA.xat") &&
          !there("LANE2/ABCDEF.DATA.xat"), "the file and its side file have the new name");
    check(mon_config_get_object_index("LANE2", "XX:DATA", NULL, NULL, &after) && after == before, "the index is kept");
    told("RENAME-FILE XX:DATA,XX:DATA", NULL, NULL, NL "FILE ALREADY EXISTS" NL);
    told("RENAME-FILE XX:DATA,CFA:DATA", NULL, NULL, NL "FILE ALREADY EXISTS" NL);
    told("RENAME-FILE XX:DATA,(LANE2)YY:DATA", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("RENAME-FILE XX:DATA,\"YY\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("RENAME-FILE XX:DATA,Y_Y", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("RENAME-FILE XX:DATA,YY:DATA;1", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("RENAME-FILE XX:DATA,A2345678901234567", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    /* another user's file: looked up first, then NOT DIRECTORY ACCESS (nd-lang probe MBC1 on lane 2, LANE2 and
     * SYSTEM alike: RENAME-FILE (SYSTEM)NOSUCH:DATA gave NO SUCH FILE NAME, (UTILITY)R7A:DATA there gave NOT
     * DIRECTORY ACCESS; docs/measurements/monb12-2026-12-14.md section 1) */
    told("RENAME-FILE (SYSTEM)XX:DATA,YY:DATA", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    file("SYSTEM/XX.DATA");
    told("RENAME-FILE (SYSTEM)XX:DATA,YY:DATA", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
    check(there("SYSTEM/XX.DATA") && !there("SYSTEM/YY.DATA"), "another user's file keeps its name");
    told("RENAME-FILE NOSUCH:DATA,YY:DATA", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("RENAME-FILE ,YY:DATA", NULL, NULL, NL "AMBIGUOUS FILE NAME" NL);
    told("RENAME-FILE XX:DATA;1,YY:DATA", NULL, NULL, "");
    told("RENAME-FILE (LANE2)YY:DATA,ZZ,THIRD", NULL, NULL, "");
    check(there("LANE2/ZZ.DATA"), "ZZ:DATA");
    told("RENAME-FILE ZZ:DATA,:SYMB", NULL, NULL, "");
    check(there("LANE2/ZZ.SYMB") && !there("LANE2/ZZ.DATA"), "ZZ:SYMB");
    stops("RENAME-FILE ONE:SYMB,TWO", NULL);
}

static void users(void)
{
    asked("LIST-USERS", NULL, NULL, "USER NAME: ");
    asked("LIST-USERS U,", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-USERS ,TERMINAL", NULL, NULL,
         "USER 0 : PACK-ONE:SYSTEM" NL "USER 1 : PACK-ONE:FLOPPY-USER" NL "USER 2 : PACK-ONE:UTILITY" NL
         "USER 9 : PACK-ONE:LANE2" NL "USER 10 : PACK-ONE:ZZ1" NL);
    told("LIST-USERS F-U,TERMINAL", NULL, NULL, "USER 1 : PACK-ONE:FLOPPY-USER" NL);
    told("LIST-USERS", "LANE2,TERMINAL", NULL, "USER NAME: LANE2,TERMINAL" NL "USER 9 : PACK-ONE:LANE2" NL);
    told("LIST-USERS PACK-ONE:UTIL", "", NULL, "OUTPUT FILE: " NL "USER 2 : PACK-ONE:UTILITY" NL);
    told("LIST-USERS NODIR:LANE2,TERMINAL", NULL, NULL, "");
    told("LIST-USERS (LANE2),TERMINAL", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("LIST-USERS U,NOSUCH", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("CREATE-USER ZZ2", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("CREATE-USER", "ZZ2", NULL, "USER NAME: ZZ2" NL NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("CREATE-USER zz2,PACK-ONE,X", NULL, NULL, "");
    {
        unsigned dir = 9, index = 99, word = 0;
        check(mon_config_get_user_index("ZZ2", &dir, &index) && dir == 0u && index == 3u, "the lowest free slot");
        check(mon_config_get_default_file_access("ZZ2", &word) == 1 && word == MON_RIGHTS_WORD(0u, 037u, 037u),
              "public none, friend and own RWACD");
        check(mon_config_user_has_no_pages("ZZ2") && there("ZZ2"), "0 pages, the host folder");
    }
    {
        /* The entry CREATE-USER M55NEW made on lane 2 (slot 11B; nd-lang
         * docs/measurements/create-user-entry-and-escape-function-2026-12-09.md): enter count 0,
         * created = the clock, last entered 0, 0 pages, access 001777B, the slot twice in bytes 42-45. */
        uint8_t e[64];
        char why[200] = "";
        const int rc = mon_config_user_entry("ZZ2", e, why, sizeof why);
        check(rc == 0, "44B: the entry of a user CREATE-USER made can be given");
        if (rc == 0) {
            check(e[0] == 0201u && e[1] == 0u && e[24] == 0u && e[25] == 0u && e[26] == 0u && e[27] == 0u,
                  "a new user: enter count 0, last entered 0 (lane 2)");
            check(e[37] == 3u && e[42] == 0u && e[43] == 3u && e[44] == 0u && e[45] == 3u &&
                      e[40] == 003u && e[41] == 0377u,
                  "a new user: the slot in bytes 37, 42-45, access 001777B");
        }
    }
    told("CREATE-USER ZZ2", NULL, NULL, NL "USER ALREADY EXISTS" NL);
    told("CREATE-USER Z_7", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("CREATE-USER A2345678901234567890", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    told("CREATE-USER PACK-ONE:ZZ3", NULL, NULL, "");
    told("CREATE-USER", "", NULL, "USER NAME: " NL); /* SYSTEM, bare RETURN: back at @ (fourth.corpus) */
    {
        /* From an ND-100 program (317B and 70B, one routine), as SYSTEM: nd-lang probe MPEF on lane 2
         * (docs/measurements/317b-lane2-2026-12-17.md, section "CREATE-USER from a program"), the form INSTALL-UNIQ
         * gives (CREATE-USER DIALOG-SYS): a new name made the user, nothing printed; the same name again printed
         * CR LF, USER ALREADY EXISTS, CR LF; a second parameter (QQCU-SYS2,X) was passed over, the user made. */
        const MonCommandFn fn = mon_command_at_door("CREATE-USER", MON_DOOR_70B_ND100);
        unsigned dir = 9, index = 99;
        char why[200] = "";
        check(fn != NULL, "CREATE-USER has a door for an ND-100 program");
        if (fn) {
            s_n = 0;
            s_out[0] = '\0';
            check(fn(" QQCU-SYS", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0' &&
                      mon_config_get_user_index("QQCU-SYS", &dir, &index) && dir == 0u,
                  "MPEF 01: CREATE-USER QQCU-SYS from a program: made, nothing printed");
            s_n = 0;
            s_out[0] = '\0';
            check(fn(" QQCU-SYS", why, sizeof why) == MON_COMMAND_DONE &&
                      strcmp(s_out, NL "USER ALREADY EXISTS" NL) == 0,
                  "MPEF 02: the same again: USER ALREADY EXISTS");
            s_n = 0;
            s_out[0] = '\0';
            check(fn(" QQCU-SYS2,X", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0' &&
                      mon_config_get_user_index("QQCU-SYS2", &dir, &index),
                  "MPEF 03: QQCU-SYS2,X: the second parameter passed over, made");
            why[0] = '\0';
            check(fn(" Z_7", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
                  "from a program, a name with another character: not measured, stops by name");
            why[0] = '\0';
            check(fn("", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
                  "from a program, no name (USER NAME: asked): not measured, stops by name");
            check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
            why[0] = '\0';
            check(fn(" QQCU-L2", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
                  "from a program, a user other than SYSTEM: not measured, stops by name");
            check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
            /* the later tests count the users: these two go again */
            check(mon_config_delete_user("QQCU-SYS", why, sizeof why) == 0 &&
                      mon_config_delete_user("QQCU-SYS2", why, sizeof why) == 0,
                  "QQCU-SYS and QQCU-SYS2 deleted again");
        }
    }
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
}

/* The command class (sintranx BUGS S37), lane 2 2026-12-04 (sintranx
 * src/docs/measurements-command-class-and-case.md section 1): a command marked RT (3COMT word 3
 * class 1) is refused to an ordinary user, one marked SYSTEM (class 2) to every user but SYSTEM;
 * the refusal comes after the lookup and before any question or parameter check, framed as
 * AMBIGUOUS COMMAND. CREATE-USER is not refused by class: it asks USER NAME: first. */
/* BATCH, SET-ERROR-DEVICE, GET-ERROR-DEVICE, LIST-INITIAL-COMMANDS as SYSTEM (lane 2, nd-lang
 * docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md). */
static void batch_and_start(void)
{
    char why[200];
    stops("GET-ERROR-DEVICE", NULL);   /* SINTRAN's value before any SET-ERROR-DEVICE is not measured */
    told("SET-ERROR-DEVICE 1", NULL, NULL, NL);
    told("GET-ERROR-DEVICE", NULL, NULL, "ERROR DEVICE:      1" NL);
    stops("SET-ERROR-DEVICE 2", NULL);
    stops("LIST-INITIAL-COMMANDS", "TERMINAL");   /* an empty list: not measured */
    mon_initial_commands_clear();
    check(mon_initial_commands_add("ENTER-DIRECTORY PACK-ONE DISC-75MB-1 0", why, sizeof why) == 0 &&
              mon_initial_commands_add("SET-ERROR-DEVICE 1", why, sizeof why) == 0,
          "initial commands set");
    asked("LIST-INITIAL-COMMANDS", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-INITIAL-COMMANDS", "TERMINAL", NULL,
         "OUTPUT FILE: TERMINAL" NL NL "ENTER-DIRECTORY PACK-ONE DISC-75MB-1 0" NL "SET-ERROR-DEVICE 1" NL);
    stops("LIST-INITIAL-COMMANDS", "X");
    told("BATCH", NULL, NULL, NL "BATCH NUMBER =      1" NL);
    s_n = 0;
    s_out[0] = '\0';
    check(mon_command_who_is_on("", why, sizeof why) == MON_COMMAND_DONE &&
              strstr(s_out, "        670  SYSTEM" NL) != NULL,
          "WHO-IS-ON lists batch process 1 as 670 SYSTEM");
    told("BATCH", NULL, NULL, NL "BATCH NUMBER =      2" NL);
    stops("BATCH", NULL);   /* process 3's terminal number is not measured */
    check(mon_batch_running(1) && mon_batch_running(2) && !mon_batch_running(3), "processes 1 and 2 run");
    mon_initial_commands_clear();
}

/* The LIST- commands that had no row, as lane 2 printed them in boot 192 (row LST1, user SYSTEM on terminal 1,
 * ~/mlow-keep/b192-session.log offsets 2104 to 3004, 2026-12-26; new-planc docs/measurements/list-commands-2026-12-26.md):
 * - LIST-SEGMENT, empty answer: "SEGMENT (NAME OR NUMBER (OCT)): ", after the echo "ILLEGAL SEGMENT NUMBER" CR LF;
 * - LIST-SPOOLING-QUEUE and LIST-SPOOLING-FORM, empty answer: "PERIPHERAL FILE NAME: ", then CR LF
 *   "AMBIGUOUS FILE NAME" CR LF;
 * - LIST-REMOTE-QUEUE, empty answer: "REMOTE COMPUTER: ", then CR LF "AMBIGUOUS FILE NAME" CR LF CR LF.
 * Not measured here or not built, so stopped by name: a segment given (LIST-SEGMENT 1 prints SINTRAN's own segment
 * table), a file or computer named, LIST-TITLE (the start-up title block of the system), LIST-EXECUTION-QUEUE (the
 * names in SINTRAN's execution queue, which ndmonlib does not keep). */
static void list_commands_lst1(void)
{
    told("LIST-SEGMENT", "", NULL, "SEGMENT (NAME OR NUMBER (OCT)): " NL "ILLEGAL SEGMENT NUMBER" NL);
    told("LIST-SPOOLING-QUEUE", "", NULL, "PERIPHERAL FILE NAME: " NL NL "AMBIGUOUS FILE NAME" NL);
    told("LIST-SPOOLING-FORM", "", NULL, "PERIPHERAL FILE NAME: " NL NL "AMBIGUOUS FILE NAME" NL);
    told("LIST-REMOTE-QUEUE", "", NULL, "REMOTE COMPUTER: " NL NL "AMBIGUOUS FILE NAME" NL NL);
    stops("LIST-SEGMENT 1", NULL);
    stops("LIST-SEGMENT", "1");
    /* A name in neither segment list (SINTRAN's own names, ndmonlib's SEGMENTS.JSON): lane 2, boot 772 (row
     * MLA-PICD1, ~/mlow-keep/b772-session.log line 178): after the echo CR LF, "ILLEGAL SEGMENT NAME" CR LF CR LF,
     * then @. A name that is in a list keeps its stop (its print is not measured), and so does the name typed as the
     * answer to the question (not measured). */
    told("LIST-SEGMENT PICD01", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    stops("LIST-SEGMENT S3CP", NULL);
    stops("LIST-SEGMENT", "PICD01");
    stops("LIST-SPOOLING-QUEUE LINE-PRINTER", NULL);
    stops("LIST-REMOTE-QUEUE", "NODE1");
    stops("LIST-TITLE", NULL);
    stops("LIST-EXECUTION-QUEUE", NULL);
}

static void command_class(void)
{
    static const char protected_text[] = NL "PROTECTED COMMAND" NL NL;
    /* 3COMT holds STOP-SYSTEM, RESTART-SYSTEM and COLD-START twice each (records 13/14, 65/66, 124/125).
     * Lane 2 as user LANE2 (nd-lang docs/measurements/s3cp-command-table-lane2-2026-12-11.md): a
     * shortening of one of them fits two records, AMBIGUOUS COMMAND; the whole name is an exact match,
     * found at once, PROTECTED COMMAND. */
    told("COLD", NULL, NULL, NL "AMBIGUOUS COMMAND" NL NL);
    told("STOP-SYS", NULL, NULL, NL "AMBIGUOUS COMMAND" NL NL);
    told("RESTART-S", NULL, NULL, NL "AMBIGUOUS COMMAND" NL NL);
    told("COLD-START", NULL, NULL, protected_text);
    told("STOP-SYSTEM", NULL, NULL, protected_text);
    told("RESTART-SYSTEM", NULL, NULL, protected_text);
    told("SET-UNAV", NULL, NULL, protected_text);
    /* UE- and UE shorten UE-AUTOMATIC-LOGIN (class 2): PROTECTED COMMAND at @ as USER-ENVIRONMENT (nd-lang run MB64,
     * docs/measurements/monb6-2026-12-14.md section 5) */
    told("UE-", NULL, NULL, protected_text);
    told("UE", NULL, NULL, protected_text);
    told("RT XYZ", NULL, NULL, protected_text);
    told("rt xyz", NULL, NULL, protected_text);
    told("LIST-RT-PROGRAMS", NULL, NULL, protected_text);
    told("LIST-RT-ACCOUNT", NULL, NULL, protected_text);
    told("LIST-INITIAL-COMMANDS", NULL, NULL, protected_text);
    told("GET-ERROR-DEVICE", NULL, NULL, protected_text);
    told("LIST-SERVERS", NULL, NULL, protected_text);
    /* a class-0 command passes: an unknown RT program name, ILLEGAL PARAMETER (bak corpus, lane 2) */
    told("LIST-RT-DESCRIPTION XYZ", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    /* An octal address no RT description is at (MON lane low boot 519, lane 2, row MLB-RTD3, base8, SYSTEM,
     * ~/mlow-keep/b519-transcript.txt): LIST-RT-DESCRIPTION 147421 printed nothing of its own (the empty line before @
     * is the prompt's); LIST-RT-PROGRAMS listed no description near 147421B. An address inside the table is not
     * measured, so it stops by name. */
    told("LIST-RT-DESCRIPTION 147421", NULL, NULL, "");
    stops("LIST-RT-DESCRIPTION 100000", NULL);
    told("CREATE-USER", "", NULL, "USER NAME: " NL NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    {
        char why[200];
        check(mon_config_create_user("RT", why, sizeof why) == 0, "user RT made");
    }
    check(mon_session_set_user(NULL, "RT") == MON_PASSWORD_OK, "RT");
    /* RT passes class 1: RT XYZ, ILLEGAL PARAMETER (bak corpus fourth, lane 2) */
    told("RT XYZ", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    asked("LIST-RT-PROGRAMS", NULL, NULL, "OUTPUT FILE: ");   /* RT passes class 1: the question (bak corpus fifth) */
    told("LIST-INITIAL-COMMANDS", NULL, NULL, protected_text);
    told("LIST-SERVERS", NULL, NULL, protected_text);
    told("CREATE-USER", "", NULL, "USER NAME: " NL NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    /* SYSTEM passes class 1 */
    told("RT XYZ", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    asked("LIST-SERVERS", NULL, NULL, "OUTPUT FILE: ");   /* SYSTEM passes class 2: the question (bak corpus fourth) */
    told("CREATE-USER", "", NULL, "USER NAME: " NL);
    /* UE-AUTOMATIC-LOGIN Y 0 as SYSTEM at @: nothing printed, the @ back (nd-lang lane B section 5.25, runs MUAL1T to
     * MUAL3T; the empty line before the @ in the transcript, as for CC). Turning it on (1) is not built and stops by
     * name: what log-in does with the bit (5UEAL, datafield word 25B) is not carved. */
    told("UE-AUTOMATIC-LOGIN Y,0", NULL, NULL, NL);
    check(type("UE-AUTOMATIC-LOGIN Y,1", NULL, NULL, NULL) != MON_COMMAND_DONE, "UE-AUTOMATIC-LOGIN Y,1 stops by name");
    /* Lane 2 boot 691 (row NOTIS-UEAL1, SYSTEM on terminal 1, terminal 39 a telnet terminal; nd-lang
     * docs/measurements/notis-lane-2026-12-23.md, boot 691 section): with no parameters it asks ALL TERMINALS ? ,
     * then ENABLE=1/DISABLE=0: , then after N TERMINAL NUMBER: ; N,0,39 printed nothing of its own (the @ back, as
     * Y,0); N,2,39 printed ILLEGAL PARAMETER. Turning it on (N,1,39, Y,1, N,1,0) needs a place per terminal and the
     * UE log-in, neither built: they stop by name. */
    asked("UE-AUTOMATIC-LOGIN", NULL, NULL, "ALL TERMINALS ? ");
    asked("UE-AUTOMATIC-LOGIN N", NULL, NULL, "ENABLE=1/DISABLE=0: ");
    asked("UE-AUTOMATIC-LOGIN N,1", NULL, NULL, "TERMINAL NUMBER: ");
    told("UE-AUTOMATIC-LOGIN N,0,39", NULL, NULL, NL);
    told("UE-AUTOMATIC-LOGIN N,2,39", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    stops("UE-AUTOMATIC-LOGIN N,1,39", NULL);
    stops("UE-AUTOMATIC-LOGIN N,1,0", NULL);
    batch_and_start();
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
}

static void terminal(void)
{
    asked("SET-TERMINAL-TYPE", NULL, NULL, "TERMINAL NUMBER: ");
    asked("SET-TERMINAL-TYPE", "", NULL, "TERMINAL NUMBER: " NL "TERMINAL TYPE: ");
    told("SET-TERMINAL-TYPE ,53", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:      53" NL);
    told("GET-TERMINAL-TYPE", "", NULL, "TERMINAL NUMBER: " NL NL "TERMINAL TYPE:      53" NL);
    told("SET-TERMINAL-TYPE ,65535", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:  -    1" NL);
    told("SET-TERMINAL-TYPE ,65536", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    /* The forms of the line, lane 2 as LANE2 on terminal 1 (nd-lang
     * docs/measurements/set-terminal-type-forms-2026-12-09.md). CSTTY 075302B reads the number with AGPAR and the
     * type with GPAR (GPAR.md): one space or comma after the name is the separator, spaces after it are passed
     * over, and a comma there is the empty number and stays as the separator before the type. */
    told("SET-TERMINAL-TYPE,,103", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:     103" NL);
    told("SET-TERMINAL-TYPE ,,7", NULL, NULL, NL);   /* the type is the empty field between the commas: 0 */
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    told("SET-TERMINAL-TYPE ,103", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:     103" NL);
    told("SET-TERMINAL-TYPE ,,103", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    {
        /* From an ND-100 program, 70B (nd-lang probe MSTT, lane 2, SYSTEM on terminal 1,
         * docs/measurements/set-terminal-type-70b-lane2-2026-12-19.md; sintranx BUGS S116, the UE installer's
         * 'SET-TERMINAL-TYPE,,53'): SET prints nothing and sets the own terminal, ' ,,7' sets 0 as at the prompt;
         * GET prints CR LF and the line with no CR LF after it. */
        static const struct { const char* name; const char* params; const char* out; } prog[] = {
            {"SET-TERMINAL-TYPE", ",,0", ""},
            {"GET-TERMINAL-TYPE", ",", NL "TERMINAL TYPE:       0"},
            {"SET-TERMINAL-TYPE", ",,53", ""},
            {"GET-TERMINAL-TYPE", ",", NL "TERMINAL TYPE:      53"},
            {"SET-TERMINAL-TYPE", " ,,7", ""},
            {"GET-TERMINAL-TYPE", ",", NL "TERMINAL TYPE:       0"},
        };
        for (size_t q = 0; q < sizeof prog / sizeof prog[0]; q++) {
            const MonCommandFn fn = mon_command_at_door(prog[q].name, MON_DOOR_70B_ND100);
            char why[200] = "";
            char msg[120];
            s_n = 0;
            s_out[0] = '\0';
            const int r = fn ? fn(prog[q].params, why, sizeof why) : -99;
            (void)snprintf(msg, sizeof msg, "MSTT, from a program: %s%s", prog[q].name, prog[q].params);
            if (r != MON_COMMAND_DONE || strcmp(s_out, prog[q].out) != 0) printf("got %d [%s] %s\n", r, s_out, why);
            check(r == MON_COMMAND_DONE && strcmp(s_out, prog[q].out) == 0, msg);
        }
    }
    told("SET-TERMINAL-TYPE,103", NULL, NULL, "ILLEGAL PARAMETER" NL);   /* 103 is the terminal number */
    told("SET-TERMINAL-TYPE 103", NULL, NULL, "ILLEGAL PARAMETER" NL);
    told("SET-TERMINAL-TYPE 1,103", NULL, NULL, NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:     103" NL);
    told("SET-TERMINAL-TYPE", "", "103", "TERMINAL NUMBER: " NL "TERMINAL TYPE: 103" NL NL);
    told("GET-TERMINAL-TYPE ,", NULL, NULL, NL "TERMINAL TYPE:     103" NL);
    told("SET-TERMINAL-TYPE LIST", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    told("SET-TERMINAL-TYPE 999,53", NULL, NULL, "ILLEGAL PARAMETER" NL);
    told("GET-TERMINAL-TYPE -1", NULL, NULL, "ILLEGAL PARAMETER" NL);
    /* a terminal of the system that nobody uses: 0 (36, 48 and 768 on lane 2; 5 is none) */
    told("GET-TERMINAL-TYPE 36", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    told("GET-TERMINAL-TYPE 768", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    told("GET-TERMINAL-TYPE 5", NULL, NULL, "ILLEGAL PARAMETER" NL);
    /* Another terminal (nd-lang docs/measurements/set-terminal-type-other-2026-12-09.md, lane 2 STA1/STA2, console):
     * a user who is not SYSTEM is refused for a terminal of the system, ILLEGAL PARAMETER for none (5, 999) */
    told("SET-TERMINAL-TYPE 36,53", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL NL);
    told("SET-TERMINAL-TYPE 5,53", NULL, NULL, "ILLEGAL PARAMETER" NL);
    told("GET-TERMINAL-TYPE 36", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
    {
        /* SYSTEM sets a terminal nobody uses (36, 39, 880 there), and GET of it gives it back; 65536 is 0, -1 is
         * kept; 0, 2, 5, 999 are no terminal */
        char was[sizeof mon_session()->user];
        (void)snprintf(was, sizeof was, "%s", mon_session()->user);
        (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
        told("SET-TERMINAL-TYPE 36,53", NULL, NULL, NL);
        told("GET-TERMINAL-TYPE 36", NULL, NULL, NL "TERMINAL TYPE:      53" NL);
        /* -1 was measured on 880; the terminals of this test system have no 880, so 768 */
        told("SET-TERMINAL-TYPE 768,-1", NULL, NULL, NL);
        told("GET-TERMINAL-TYPE 768", NULL, NULL, NL "TERMINAL TYPE:  -    1" NL);
        told("SET-TERMINAL-TYPE 36,65536", NULL, NULL, NL);
        told("GET-TERMINAL-TYPE 36", NULL, NULL, NL "TERMINAL TYPE:       0" NL);
        told("SET-TERMINAL-TYPE 5,53", NULL, NULL, "ILLEGAL PARAMETER" NL);
        told("SET-TERMINAL-TYPE 0,53", NULL, NULL, "ILLEGAL PARAMETER" NL);
        told("SET-TERMINAL-TYPE 36,X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
        told("SET-TERMINAL-TYPE 37", "103", NULL, "TERMINAL TYPE: 103" NL NL);
        told("GET-TERMINAL-TYPE 37", NULL, NULL, NL "TERMINAL TYPE:     103" NL);
        (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was);
    }
    asked("TERMINAL-MODE", "N", NULL, "CAPITAL LETTERS? N" NL "DELAY AFTER CR? ");
    told("TERMINAL-MODE N,N,N", NULL, NULL, NL);
    told("CC ANY TEXT", NULL, NULL, NL);
    /* more than 8 words, and a word longer than a field: CC takes any text (lane-2 MODE files) */
    told("CC ONE TWO THREE FOUR FIVE SIX SEVEN EIGHT NINE TEN, ELEVEN", NULL, NULL, NL);
    told("CC ABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJABCDEFGHIJ", NULL, NULL, NL);
    told("DATCL X", NULL, NULL, " 12.00.00      1 JANUARY   1990" NL);
    told("WHO-IS-ON X", NULL, NULL, NL "===>      1  LANE2" NL);
    /* TIME-USED (nd-lang probes GTPC, MONPF, lane 2): the ND-500 line only when it was used; seconds,
     * then minutes and seconds; the time logged on is 0 with the clock pinned. No rate: by name. */
    memset(mon_session()->cpu_instructions, 0, sizeof mon_session()->cpu_instructions);
    memset(mon_session()->cpu_used, 0, sizeof mon_session()->cpu_used);
    mon_cpu_rate_set(MON_CPU_ND100, 0u);
    told("TIME-USED", NULL, NULL, NL " ND-100 CPU TIME USED IS    0 SECS" NL " TIME LOGGED ON IS    0 SECS" NL);  /* nothing ran */
    mon_cpu_executed(MON_CPU_ND100, 1u);
    check(type("TIME-USED", NULL, NULL, NULL) != MON_COMMAND_DONE, "TIME-USED with no rate: stops by name");
    mon_session()->cpu_instructions[MON_CPU_ND100] = 0u;
    mon_cpu_rate_set(MON_CPU_ND100, 1000u);
    mon_cpu_rate_set(MON_CPU_ND500, 2000u);
    mon_cpu_executed(MON_CPU_ND100, 3019u);
    told("TIME-USED X", NULL, NULL, NL " ND-100 CPU TIME USED IS    3 SECS" NL " TIME LOGGED ON IS    0 SECS" NL);
    mon_cpu_executed(MON_CPU_ND500, 150000u);
    told("TIME-USED", NULL, NULL, NL " ND-100 CPU TIME USED IS    3 SECS" NL " ND-500 CPU TIME USED IS    1 MINS   15 SECS" NL
                                     " TIME LOGGED ON IS    0 SECS" NL);
    mon_cpu_executed(MON_CPU_ND500, 7200000u);
    /* past an hour still minutes ("   61 MINS   54 SECS" logged on, lane 2) */
    told("TIME-USED", NULL, NULL, NL " ND-100 CPU TIME USED IS    3 SECS" NL " ND-500 CPU TIME USED IS   61 MINS   15 SECS" NL
                                     " TIME LOGGED ON IS    0 SECS" NL);
    check(mon_session_set_user(mon_session(), "LANE2") == MON_PASSWORD_OK &&
          mon_session()->cpu_instructions[MON_CPU_ND500] == 0u && !mon_session()->cpu_used[MON_CPU_ND500],
          "a log-in starts the CPU time again");
    /* MON 241B NewUser switches the user and keeps both counts running from the log-in: nd-lang probe MUE6 on
     * lane 2 (XCOM's ^ENTER: MON 242B, then 241B to SYSTEM), TIME-USED CPU 3 and logged on 16 before, 3 and 17
     * after, 8 and 21 after another loop (docs/measurements/ue-installer-commands-lane2-2026-12-21.md 5.10). */
    {
        mon_cpu_executed(MON_CPU_ND100, 3019u);
        const uint64_t ran = mon_session()->cpu_instructions[MON_CPU_ND100];
        const struct timespec began = mon_session()->clock_start;
        check(ran != 0u && mon_session_switch_user(mon_session(), "SYSTEM") == MON_PASSWORD_OK &&
                  mon_session()->cpu_instructions[MON_CPU_ND100] == ran &&
                  mon_session()->cpu_used[MON_CPU_ND100] &&
                  mon_session()->clock_start.tv_sec == began.tv_sec &&
                  mon_session()->clock_start.tv_nsec == began.tv_nsec,
              "MUE6: 241B's switch of user keeps the CPU time and the time logged on");
        check(mon_session_set_user(mon_session(), "LANE2") == MON_PASSWORD_OK, "LANE2 again");
    }
    mon_cpu_rate_set(MON_CPU_ND100, 0u);
    mon_cpu_rate_set(MON_CPU_ND500, 0u);
}

static void help(void)
{
    asked("HELP", NULL, NULL, "COMMAND: ");
    asked("HELP CRE", NULL, NULL, "OUTPUT FILE: ");
    told("HELP CREATE-F,", NULL, NULL, "          CREATE-FRIEND" NL "          CREATE-FILE" NL NL);
    told("HELP STOP-SYS,TERMINAL", NULL, NULL, "SYSTEM:   STOP-SYSTEM" NL "SYSTEM:   STOP-SYSTEM" NL NL);
    told("HELP NOSUCH,TERMINAL", NULL, NULL, NL);
    told("HELP CRE,NOSUCH", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    {
        const size_t len = (type("HELP ,", NULL, NULL, NULL) == MON_COMMAND_DONE) ? s_n : 0u;
        static const char tail[] = "AUTOMATIC-ND5000-ERROR-MESSAGES" NL "          " NL NL;
        size_t lines = 0;
        for (size_t i = 0; i < len; i++)
        {
            lines += s_out[i] == '\n';
        }
        check(lines == 257u && len > sizeof tail && strcmp(s_out + len - (sizeof tail - 1u), tail) == 0,
              "HELP , : 255 lines, the line of spaces, the empty line");
    }
}

/* The two lines from the test sintranx (2026-12-09): LIST-FILES VTP,, is the name VTP - the files whose names start
 * VTP - to the terminal, LIST-FILES ,, every file of the user to the terminal. Lane 2 the same with A,, and ,,
 * (nd-lang docs/measurements/command-params-lane2-2026-12-09.md: li-fi a,, A:SYMB and AB:DATA, li-fi ,, all
 * three; S3FS CLPAR 044777B, COLFI 033604B-033617B). */
static void list_files_empty_output(void)
{
    file("LANE2/VTPA.SYMB");
    file("LANE2/VTPB.DATA");
    file("LANE2/QVT.SYMB");
    {
        const int r = type("LIST-FILES VTP,,", NULL, NULL, NULL);
        const int ok = r == MON_COMMAND_DONE && strstr(s_out, "(PACK-ONE:LANE2)VTPA:SYMB;1" NL) != NULL &&
                       strstr(s_out, "(PACK-ONE:LANE2)VTPB:DATA;1" NL) != NULL && strstr(s_out, "QVT") == NULL &&
                       strstr(s_out, "NO SUCH") == NULL;
        if (!ok) printf("got %d [%s] %s\n", r, s_out, s_step.why);
        check(ok, "LIST-FILES VTP,, lists VTPA and VTPB on the terminal, not QVT");
    }
    {
        const int r = type("LIST-FILES ,,", NULL, NULL, NULL);
        const int ok = r == MON_COMMAND_DONE && strstr(s_out, "(PACK-ONE:LANE2)VTPA:SYMB;1" NL) != NULL &&
                       strstr(s_out, "(PACK-ONE:LANE2)VTPB:DATA;1" NL) != NULL &&
                       strstr(s_out, "(PACK-ONE:LANE2)QVT:SYMB;1" NL) != NULL && strstr(s_out, "NO SUCH") == NULL;
        if (!ok) printf("got %d [%s] %s\n", r, s_out, s_step.why);
        check(ok, "LIST-FILES ,, lists every file on the terminal");
    }
}

static void listing(void)
{
    file("UTILITY/BACKUP.PROG");
    asked("LIST-FILES", NULL, NULL, "FILE NAME: ");
    asked("LIST-FILES ZZ,", NULL, NULL, "OUTPUT FILE: ");
    /* Empty parameters on the line: the file name empty lists all the user's files, the output file empty is the
     * terminal; what follows the two parameters is not read (lane 2, nd-lang
     * docs/measurements/command-params-lane2-2026-12-09.md; S3FS CLPAR 044777B and COLFI 033571B) */
    {
        static const char *const all[] = {"LIST-FILES ,,", "li-fi,,,,", "li-fi ,,terminal", "li-fi ,terminal",
                                          "li-fi zz,,", "li-fi zz ,terminal", "li-fi zz,terminal,x"};
        for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        {
            const int r = type(all[i], NULL, NULL, NULL);
            const int ok = r == MON_COMMAND_DONE && strstr(s_out, "(PACK-ONE:LANE2)ZZ:SYMB;1" NL) != NULL &&
                           strstr(s_out, "NO SUCH") == NULL;
            if (!ok)
            {
                printf("got %d [%s] %s\n", r, s_out, s_step.why);
            }
            check(ok, all[i]);
        }
    }
    asked("li-fi ,", NULL, NULL, "OUTPUT FILE: ");
    asked("li-fi zz", NULL, NULL, "OUTPUT FILE: ");
    asked("li-us,,", NULL, NULL, "OUTPUT FILE: ");
    check(type("list-files zz,terminal", NULL, NULL, NULL) == MON_COMMAND_DONE &&
          strstr(s_out, "(PACK-ONE:LANE2)ZZ:SYMB;1" NL) != NULL, "list-files zz,terminal");
    told("LIST-FILES ZZ,NOSUCH", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    asked("COPY-FILE", "\"NEW\"", NULL, "DESTINATION FILE: \"NEW\"" NL "SOURCE FILE: ");
    told("COPY-FILE \"NEW:SYMB\",ZZ:SYMB", NULL, NULL, "");
    /* Lane 2 (nd-lang probe MSLY through 70B, 2026-12-23): a quoted new destination, 52 spaces, a source not there:
     * the source named, NO SUCH FILE NAME, no destination made (lane B: the quoted name is not made when the source
     * fails) */
    told("COPY-FILE \"MLXD:SYMB\"                                                     ABCDEFGHIJ", NULL, NULL,
         NL "\"ABCDEFGHIJ\"" NL "NO SUCH FILE NAME" NL);
    check(!there("LANE2/MLXD.SYMB"), "MLXD not made");
    /* Both names refused, the destination unquoted and not there, the source's directory not entered: lane 2 named the
     * source (lane B, probes CPFA-CPFC, 2026-12-23, case 5: "(ND-:FLOPPY-USER)SRCF:SYMB", DIRECTORY NOT ENTERED) */
    told("COPY-FILE QQNEWX:SYMB (ND-:FLOPPY-USER)SRCF:SYMB", NULL, NULL,
         NL "\"(ND-:FLOPPY-USER)SRCF:SYMB\"" NL "DIRECTORY NOT ENTERED" NL);
    check(!there("LANE2/QQNEWX.SYMB"), "QQNEWX not made");
    /* "C6 ,ZZ": C6, then an empty source file (the space ended C6, the comma ended the empty one), ZZ not read.
     * Lane 2 with three files: "" and AMBIGUOUS FILE NAME; LANE2 holds ZZ and NEW here. ",ZZ": the empty
     * destination the same (nd-lang docs/measurements/command-params-lane2-2026-12-09.md) */
    told("copy-file c6 ,zz", NULL, NULL, NL "\"\"" NL "AMBIGUOUS FILE NAME" NL);
    told("copy-file ,zz", NULL, NULL, NL "\"\"" NL "AMBIGUOUS FILE NAME" NL);
    /* (SYS). with no system name and no file-access client here: OUTPUT FILE:, then 260B (lane 2) */
    told("li-fi (system).,,", NULL, NULL, NL "FILE-ACCESS REENTRANT SEGMENTS NOT LOADED" NL);
    check(there("LANE2/NEW.SYMB"), "copied");
}

/* A file holds this text: with even parity, or flagged in its side file and without it. */
static void holds(const char *host, const char *text)
{
    char path[256];
    char got[4096];
    size_t n = 0;
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    f = fopen(path, "rb");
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
        printf("%s: [%s]\n", f != NULL ? "holds" : "not there", f != NULL ? got : "");
    }
    check(f != NULL && strcmp(got, text) == 0, host);
}

/* Output files, as LIST-FILES, LIST-USERS and HELP made them on lane 2 */
static void output_files(void)
{
    static char line[sizeof s_out];
    file("LANE2/M1.SYMB");
    file("LANE2/M1.MODE");
    file("SYSTEM/OUT9.DATA");
    check(type("LIST-FILES M1,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_DONE && s_n > 60u, "M1 listed");
    (void)snprintf(line, sizeof line, "%s", s_out);
    told("LIST-FILES M1,\"LF1:SYMB\"", NULL, NULL, "");
    holds("LANE2/LF1.SYMB", line);
    {
        char path[256];
        FILE *f;
        (void)snprintf(path, sizeof path, "%s/LANE2/LF1.SYMB.xat", s_root);
        f = fopen(path, "rb");
        check(f != NULL, "LF1:SYMB has a side file");
        if (f != NULL)
        {
            char got[1024];
            got[fread(got, 1, sizeof got - 1u, f)] = '\0';
            (void)fclose(f);
            check(strstr(got, "ndfs.parity") != NULL, "LF1:SYMB was written with even parity");
        }
    }
    told("LIST-FILES M1,\"LF2\"", NULL, NULL, "");
    holds("LANE2/LF2.SYMB", line);
    told("LIST-FILES NOSUCH,\"LF3:SYMB\"", NULL, NULL, "");
    holds("LANE2/LF3.SYMB", "");
    told("LIST-FILES NOSUCH,LF2", NULL, NULL, "");                 /* an existing one is cut to what is written */
    holds("LANE2/LF2.SYMB", "");
    told("LIST-FILES M1,LF2:SYMB", NULL, NULL, "");
    holds("LANE2/LF2.SYMB", line);
    told("LIST-FILES M1,LF1:DATA", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("LIST-FILES M1,\"LF1:SYMB\"", NULL, NULL, NL "FILE ALREADY EXISTS" NL);
    told("LIST-FILES M1,\"(SYSTEM)LF5:SYMB\"", NULL, NULL, NL "NOT DIRECTORY ACCESS" NL);
    told("LIST-FILES M1,(SYSTEM)NOSUCH5", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("LIST-FILES M1,(SYSTEM)OUT9:DATA", NULL, NULL, NL "NOT WRITE ACCESS" NL);
    told("LIST-FILES M1,\"LF_6\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("LIST-FILES \"M1\",\"NQ3:SYMB\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    holds("LANE2/NQ3.SYMB", "");
    told("LIST-FILES", "M1", "\"LF7\"", "FILE NAME: M1" NL "OUTPUT FILE: \"LF7\"" NL);
    holds("LANE2/LF7.SYMB", line);
    stops("LIST-FILES M1,\"\"", NULL);
    check(strstr(s_step.why, "unclosed quote") != NULL, "the reason names the quotes");
    stops("LIST-FILES M1,\"LF8", NULL);
    check(!there("LANE2/LF.SYMB") && !there("LANE2/LF8.SYMB"), "an unclosed quote makes no file");
    stops("LIST-FILES M1,\"", NULL);
    check(strstr(s_step.why, "unclosed quote") != NULL, "the reason names the quotes");
    told("LIST-FILES M1,LINE-PRINTER", NULL, NULL, NL "NO SUCH LOGICAL UNIT" NL);   /* lane 2, GTPA as SYSTEM */
    told("LIST-FILES M1,\"LINE-PRINTER\"", NULL, NULL, NL "FILE ALREADY EXISTS" NL);
    check(!there("LANE2/LINE-PRINTER.SYMB"), "no file LINE-PRINTER is made");
    stops("LIST-FILES M1,TERMI", NULL);
    told("LIST-USERS LANE2,\"LU1:SYMB\"", NULL, NULL, "");
    holds("LANE2/LU1.SYMB", "USER 9 : PACK-ONE:LANE2" NL);
    told("LIST-USERS NOSUCH,LU1", NULL, NULL, "");
    holds("LANE2/LU1.SYMB", "");
    told("LIST-USERS NODIR:X,\"LU4:SYMB\"", NULL, NULL, "");
    holds("LANE2/LU4.SYMB", "");
    told("LIST-USERS (X),\"NQ4:SYMB\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    check(!there("LANE2/NQ4.SYMB"), "NQ4 is not made");
    told("HELP CREATE-F,\"HE1:SYMB\"", NULL, NULL, NL);
    holds("LANE2/HE1.SYMB", "          CREATE-FRIEND" NL "          CREATE-FILE" NL);
    told("HELP NOSUCH,\"HE3\"", NULL, NULL, NL);
    holds("LANE2/HE3.SYMB", "");
    told("HELP CREATE,\"NQ_5\"", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL NL);
    told("HELP CREATE,\"HE1:SYMB\"", NULL, NULL, NL "FILE ALREADY EXISTS" NL NL);
    told("HELP CREATE,NQ6:DATA", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
}

static void sessions(void)
{
    MonSession s;
    asked("CHANGE-PASSWORD", NULL, NULL, "OLD PASSWORD: ");
    told("CHANGE-PASSWORD", "WRONG", "X", "OLD PASSWORD: " NL "NEW PASSWORD: " NL NL "WRONG PASSWORD" NL);
    told("CLEAR-PASSWORD LANE2", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("ENTER LANE2", NULL, NULL, NL);
    /* a question open when the session ends goes with it (the sanitizer sees a leak) */
    mon_session_init(&s);
    s.console = &s_io;
    {
        MonSession *before = mon_session_serve(&s);
        check(type("CREATE-FILE", NULL, NULL, NULL) == MON_COMMAND_ASK && s.pending_command != NULL, "a question open");
        (void)mon_session_serve(before);
    }
    mon_session_end(&s);
    check(s.pending_command == NULL, "mon_session_end drops the question");
    check(mon_command_answer("X", &s_step) == MON_COMMAND_NOT_SUPPORTED, "an answer with no question open");
    told("LOGOUT", NULL, NULL, " 12.00.00      1 JANUARY   1990" NL "--EXIT--" NL);
    check(!mon_system()->console.logged_in, "logged out");
}

/* ---- MODE (mon_mode.h): the lines of a job carried out as a shell does ---- */

/* A file with these bytes, each with even parity, as SINTRAN III keeps a text file. */
static void file_with(const char *host, const char *bytes)
{
    char path[256];
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    for (const char *p = bytes; *p; p++)
    {
        int c = (unsigned char)*p;
        int ones = 0;
        for (int b = 0; b < 7; b++)
        {
            ones += (c >> b) & 1;
        }
        (void)fputc(c | ((ones & 1) << 7), f);
    }
    (void)fclose(f);
}

/* One line as a shell carries it out: inside a job a question is answered with nothing, and a
 * MODE runs its job here. */
static int job_line(const char *line)
{
    char cmd[256];
    MonModeNext k;
    int r = mon_command_begin(line, own, OWN, &s_step);
    while (r == MON_COMMAND_ASK && mon_mode_running())
    {
        char *answer = mon_mode_question(s_step.prompt);
        if (answer == NULL)
        {
            mon_command_cancel();
            return MON_COMMAND_NOT_SUPPORTED;
        }
        r = mon_command_answer(answer, &s_step);
        free(answer);
    }
    if (r == MON_COMMAND_RT_LOADER && mon_mode_running())
    {
        /* the RT LOADER reads its lines from the job, as sintranx's shell hands them */
        char pl[256];
        MonRtLoaderNext n = MON_RT_LOADER_MORE;
        while (n == MON_RT_LOADER_MORE && mon_mode_program_line(pl, sizeof pl, s_step.why, sizeof s_step.why) == 1)
        {
            n = mon_rt_loader_line(pl, s_step.why, sizeof s_step.why);
        }
        return n == MON_RT_LOADER_STOP ? MON_COMMAND_NOT_SUPPORTED : MON_COMMAND_DONE;
    }
    if (r != MON_COMMAND_MODE)
    {
        return r;
    }
    ConsoleIO *prev = mon_file_table_get_console();
    mon_file_table_set_console(mon_mode_console());
    int stopped = 0;
    while ((k = mon_mode_next(cmd, sizeof cmd, s_step.why, sizeof s_step.why)) == MON_MODE_RUN)
    {
        stopped |= job_line(cmd) == MON_COMMAND_NOT_SUPPORTED;   /* a shell says so and goes on */
    }
    mon_mode_end();
    mon_file_table_set_console(prev);
    return k == MON_MODE_STOP || stopped ? MON_COMMAND_NOT_SUPPORTED : MON_COMMAND_DONE;
}

/* A MODE line typed at the prompt prints this at the terminal. */
static void job(const char *line, const char *text)
{
    s_n = 0;
    s_out[0] = '\0';
    const int r = job_line(line);
    const int ok = r == MON_COMMAND_DONE && strcmp(s_out, text) == 0 && !mon_mode_running();
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
}

/* The lines a program takes from the job while the job runs it (mon_mode_program_line): the RT
 * LOADER inside CHATRT:MODE on lane 2 (nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md
 * section 4, run RTL3, output to the terminal) echoed each line as it stands with CR LF, after the
 * loader's own prompt. A program reads RIFIL whatever the job's output is (RP-P2-MONCALLS.NPL 2611-2615); the echo
 * goes to the job's output file. */
/* An output file named without a user that only SYSTEM has is SYSTEM's file, and SYSTEM's default access (public R)
 * refuses the write: NOT WRITE ACCESS (nd-lang probe MR70U on lane 2, 2026-12-23, through 70B after 241B NewUser
 * RONNY; typed at @ by another user than SYSTEM it goes through the same output_open). Until then this stopped by
 * name with the look-up's reason (UE-INSTALL-C01's MODE ...,UE-TEMP:SYMB, application lane runs nue57, nue58). */
static void mode_output_lookup_reason(void)
{
    file_with("LANE2/RTJ2.MODE", "@CC X\r\n");
    file_with("SYSTEM/QQ-ONLY.SYMB", "X\r\n");
    const int r = type("MODE RTJ2,QQ-ONLY:SYMB", NULL, NULL, NULL);
    check(r != MON_COMMAND_NOT_SUPPORTED && strstr(s_out, "NOT WRITE ACCESS") != NULL,
          "MODE to SYSTEM's file by another user with public R only: NOT WRITE ACCESS (MR70U)");
    if (r == MON_COMMAND_MODE) mon_mode_end();
}

static void mode_program_lines(void)
{
    char line[64], why[200];
    file_with("LANE2/RTJ.MODE", "RELEASE-SEGMENT 2529\r\nCHATSER\r\n\r\n");
    check(type("MODE RTJ,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_MODE && mon_mode_running(), "MODE RTJ");
    ConsoleIO *prev = mon_file_table_get_console();
    mon_file_table_set_console(mon_mode_console());
    s_n = 0;
    s_out[0] = '\0';
    check(mon_mode_program_line(line, sizeof line, why, sizeof why) == 1 && strcmp(line, "RELEASE-SEGMENT 2529") == 0,
          "the job's first line to the program");
    check(strcmp(s_out, "RELEASE-SEGMENT 2529" NL) == 0, "echoed with CR LF");
    check(mon_mode_program_line(line, sizeof line, why, sizeof why) == 1 && strcmp(line, "CHATSER") == 0, "second line");
    check(mon_mode_program_line(line, sizeof line, why, sizeof why) == 1 && line[0] == '\0', "an empty line");
    check(strcmp(s_out, "RELEASE-SEGMENT 2529" NL "CHATSER" NL NL) == 0, "all three echoed");
    check(mon_mode_program_line(line, sizeof line, why, sizeof why) == 0, "no line left");
    mon_mode_end();
    mon_file_table_set_console(prev);
    check(type("MODE RTJ,\"ORTJ\"", NULL, NULL, NULL) == MON_COMMAND_MODE, "MODE RTJ to a file");
    check(mon_mode_program_line(line, sizeof line, why, sizeof why) == 1 && strcmp(line, "RELEASE-SEGMENT 2529") == 0,
          "a program reads the job's line when the job writes to a file");
    mon_mode_end();
    holds("LANE2/ORTJ.SYMB", NL "RELEASE-SEGMENT 2529" NL NL);
}


/* A loader error inside a job, nd-lang run RTL6 (docs/measurements/rt-start-lane2-2026-12-06.md,
 * RTERRA:MODE, output to the terminal): LOAD of a file that is not there answers CR LF
 * "NO SUCH FILE NAME" CR LF CR LF "PARAMETER NO.  1 IS ILLEGAL" CR LF CR LF and the loader ends; the
 * job's next line goes to the command processor (echo LINE CR CR LF), where XYZZY gave ILLEGAL
 * COMMAND and the job was aborted. */
static void mode_loader_error(void)
{
    file_with("LANE2/RTE.MODE", "@RT-LOADER\r\nLOAD NOSUCHF,2540,\r\nXYZZY\r\nWRITE-LOAD-ADDRESS\r\nEXIT-LOADER\r\n");
    char was[sizeof mon_session()->user];
    (void)snprintf(was, sizeof was, "%s", mon_session()->user);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");   /* RT-LOADER: RT or SYSTEM */
    job("MODE (LANE2)RTE,,",
        NL "@RT-LOADER\r" NL NL NL "REAL TIME LOADER,  SINTRAN III VSX - L" NL NL "*LOAD NOSUCHF,2540," NL NL
           "NO SUCH FILE NAME" NL NL "PARAMETER NO.  1 IS ILLEGAL" NL NL "XYZZY\r" NL NL "ILLEGAL COMMAND" NL
           " *** BATCH JOB ABORTED ***" NL NL);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was);
}

/* The bytes of nd-lang docs/measurements/sintran-command-lines-2026-12-02.md section 3 (mode files MMA to MML, each
 * job written to an output file on lane 2); the date is DATCL's here. */
static void mode_jobs(void)
{
    char date[64], want[1024];
    check(type("DATCL", NULL, NULL, NULL) == MON_COMMAND_DONE, "DATCL");
    check(snprintf(date, sizeof date, "%s", s_out) < (int)sizeof date, "DATCL's answer fits the date buffer");
    file_with("LANE2/MMA.MODE", "@CC A\r\r@\r@ DATCL\r   @DATCL\rDATCL\r@CC NOT RUN\r");
    (void)snprintf(want, sizeof want,
                   NL "@CC A\r" NL NL "\r" NL "@\r" NL NL "@ DATCL\r" NL NL "   @DATCL\r" NL "%sDATCL\r" NL NL
                      "ILLEGAL COMMAND" NL " *** BATCH JOB ABORTED ***" NL NL, date);
    job("MODE MMA,\"OA\"", "");
    holds("LANE2/OA.SYMB", want);
    {
        /* the output file has even parity: the host keeps it plain and says so in its side file */
        char path[256], got[1024];
        FILE *o;
        size_t n = 0;
        (void)snprintf(path, sizeof path, "%s/LANE2/OA.SYMB.xat", s_root);
        o = fopen(path, "rb");
        if (o != NULL)
        {
            n = fread(got, 1, sizeof got - 1u, o);
            (void)fclose(o);
        }
        got[n] = '\0';
        check(strstr(got, "ndfs.parity") != NULL, "the MODE output file has even parity");
    }
    job("MODE MMA,TERMINAL", want);
    asked("MODE MMA", NULL, NULL, "OUTPUT FILE: ");   /* no output file and no comma (lane 2) */
    file_with("LANE2/MMB.MODE", "@CC B\r@MODE C,\"OC\"\r@CC AFTER\r");
    job("MODE MMB,\"OB\"", "");
    holds("LANE2/OB.SYMB", NL "@CC B\r" NL NL "@MODE C,\"OC\"\r" NL NL "NO SUCH FILE NAME" NL NL
                           " *** BATCH JOB ABORTED ***" NL NL);
    file_with("LANE2/MMF.MODE", "@CC F\r@DATCL");
    job("MODE MMF,\"OF\"", "");
    holds("LANE2/OF.SYMB", NL "@CC F\r" NL NL "@DATCL" NL);
    file_with("LANE2/MMG.MODE", "@CC G\n@DATCL\n");
    job("MODE MMG,\"OG\"", "");
    holds("LANE2/OG.SYMB", NL "@CC G@DATCL" NL);
    file_with("LANE2/MMH.MODE", "@CC H\r\n@DATCL\r\n");
    (void)snprintf(want, sizeof want, NL "@CC H\r" NL NL "@DATCL\r" NL "%s" NL, date);
    job("MODE MMH,\"OH\"", "");
    holds("LANE2/OH.SYMB", want);
    file_with("LANE2/MMI.MODE", "");
    job("MODE MMI,\"OI\"", "");
    holds("LANE2/OI.SYMB", NL NL);
    job("MODE MMI,  ", NL NL);
    job("MODE MMI,", NL NL);
    file_with("LANE2/MMK.MODE", "@CC K\r@CREATE-FILE KQ:DATA\r5\r@CC K END\r");
    job("MODE MMK,\"OK\"", "");
    holds("LANE2/OK.SYMB", NL "@CC K\r" NL NL "@CREATE-FILE KQ:DATA\r" NL NL "NOT DECIMAL NUMBER" NL "5\r" NL NL
                           "ILLEGAL COMMAND" NL " *** BATCH JOB ABORTED ***" NL NL);
    file_with("LANE2/MML.MODE", "@CC L\r@LIST-FILES NOSUCH,\"OL2\"\r@CC L END\r");
    job("MODE MML,\"OL\"", "");
    holds("LANE2/OL.SYMB", NL "@CC L\r" NL NL "@LIST-FILES NOSUCH,\"OL2\"\r" NL "@CC L END\r" NL NL NL);
    holds("LANE2/OL2.SYMB", "");
    job("MODE NOSUCH,\"OJ\"", NL "NO SUCH FILE NAME" NL NL);
    check(!there("LANE2/OJ.SYMB"), "a refused MODE makes no output file");
    /* a job inside a job: the outer job goes on after it */
    file_with("LANE2/MMN.MODE", "@CC N\r@MODE MMI,TERMINAL\r@CC N END\r");
    /* the inner job's TERMINAL is the terminal: it gets the inner job's first empty line; the end of the inner job
     * prints nothing (NWBPA 042452B, vector Q2) */
    job("MODE MMN,\"ON\"", NL);
    holds("LANE2/ON.SYMB", NL "@CC N\r" NL NL "@MODE MMI,TERMINAL\r" NL "@CC N END\r" NL NL NL);
    stops("MODE ,TERMINAL", NULL);
    /* a missing parameter inside a job (mode files MP1 to MP8) */
    file_with("LANE2/MP1.MODE", "@CC P1\r@CREATE-FILE PQ1:DATA\r@CC P1 END\r");
    job("MODE MP1,\"OP1\"", "");
    holds("LANE2/OP1.SYMB", NL "@CC P1\r" NL NL "@CREATE-FILE PQ1:DATA\r" NL NL "NOT DECIMAL NUMBER" NL "@CC P1 END\r" NL NL NL);
    check(!there("LANE2/PQ1.DATA"), "no PQ1:DATA made");
    file_with("LANE2/MP2.MODE", "@CC P2\r@CREATE-FILE ZZZ:DATA,0\r@RENAME-FILE ZZZ:DATA\r@LIST-FILES ZZZ\r@CC P2 END\r");
    job("MODE MP2,\"OP2\"", "");
    check(type("LIST-FILES ZZZ,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_DONE, "ZZZ:DATA kept its name");
    check(snprintf(want, sizeof want, NL "@CC P2\r" NL NL "@CREATE-FILE ZZZ:DATA,0\r" NL "@RENAME-FILE ZZZ:DATA\r" NL
                   "@LIST-FILES ZZZ\r" NL "%s@CC P2 END\r" NL NL NL, s_out) < (int)sizeof want,
          "the LIST-FILES answer fits the expected text");   /* lane 2: FILE 11 : (PACK-ONE:LANE2)ZZZ:DATA;1 */
    holds("LANE2/OP2.SYMB", want);
    /* the answer is a command line of the job without its @: "@CC P3 END" names the output file CC (lane 2: NO SUCH
     * FILE NAME) */
    file_with("LANE2/MP3.MODE", "@CC P3\r@HELP DATCL\r@CC P3 END\r");
    job("MODE MP3,\"OP3\"", "");
    holds("LANE2/OP3.SYMB", NL "@CC P3\r" NL NL "@HELP DATCL\r" NL "OUTPUT FILE: @CC P3 END\r" NL NL "NO SUCH FILE NAME" NL NL NL);
    file_with("LANE2/MPA.MODE", "@HELP DATCL\r@CC P3 END\r");
    job("MODE MPA,TERMINAL", NL "@HELP DATCL\r" NL "OUTPUT FILE: @CC P3 END\r" NL NL "NO SUCH FILE NAME" NL NL NL);
    file_with("LANE2/MP4.MODE", "@CC P4\r@LIST-USERS LANE2\r@CC P4 END\r");
    job("MODE MP4,\"OP4\"", "");
    holds("LANE2/OP4.SYMB", NL "@CC P4\r" NL NL "@LIST-USERS LANE2\r" NL "USER 9 : PACK-ONE:LANE2" NL "@CC P4 END\r" NL NL NL);
    /* the empty inner file ends at once and the answer comes from the outer file (lane 2, MP6 with MPI empty) */
    file_with("LANE2/MP6.MODE", "@CC P6\r@MODE MMI\r@CC P6 END\r");
    job("MODE MP6,\"OP6\"", "");
    holds("LANE2/OP6.SYMB", NL "@CC P6\r" NL NL "@MODE MMI\r" NL "OUTPUT FILE: @CC P6 END\r" NL NL "NO SUCH FILE NAME" NL NL
                            " *** BATCH JOB ABORTED ***" NL NL);
    file_with("LANE2/MP7.MODE", "@CC P7\r@CREATE-FILE PQ7:DATA\r\r@CC P7 END\r");
    job("MODE MP7,\"OP7\"", "");
    holds("LANE2/OP7.SYMB", NL "@CC P7\r" NL NL "@CREATE-FILE PQ7:DATA\r" NL NL "NOT DECIMAL NUMBER" NL "\r" NL "@CC P7 END\r" NL NL NL);
    file_with("LANE2/MP9.MODE", "@DELETE-FILE\r");
    s_n = 0;
    check(job_line("MODE MP9,TERMINAL") == MON_COMMAND_NOT_SUPPORTED && !mon_mode_running(),
          "DELETE-FILE's question in a job was not measured: stops by name");
    mode_output_lookup_reason();
    mode_program_lines();
    mode_loader_error();
}

/* A file with exactly these bytes (no parity added): vector Q4's job file. */
static void file_raw(const char *host, const unsigned char *bytes, size_t n)
{
    char path[256];
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fwrite(bytes, 1, n, f);
    (void)fclose(f);
}

/* No file of the jobs is left open after a job (the abort closes every level's files, JABOR and the restart
 * 050073B; the end of a level closes its own, NWBPA 042452B). */
static int s_files_before_jobs;

/* Only the slots in use count: mon_file_table_get gives a slot whether it is open or not, so a count of
 * non-NULL slots was always 64 and proved nothing. */
static int mode_open_files(void)
{
    int open = 0;
    for (int i = 0; i < FILE_TABLE_SIZE; i++)
    {
        open += mon_session()->open_files[i].in_use ? 1 : 0;
    }
    return open;
}

static void mode_files_closed(const char *label)
{
    check(mode_open_files() == s_files_before_jobs, label);
}

/* The open files: the slots in use (mon_file_table_get gives a slot whether it is open or not). */
static int files_in_use(void)
{
    int open = 0;
    for (int i = 0; i < FILE_TABLE_SIZE; i++)
    {
        open += mon_session()->open_files[i].in_use ? 1 : 0;
    }
    return open;
}

/* A program that ends inside a job leaves the job's files open: nd-lang
 * docs/measurements/program-exit-open-files-2026-12-09.md, SINTRAN III VSX/500 L on lane 2. PEJ1:MODE ran
 * the probe program PPEA (it ends at once with MON 0); after it LIST-OPEN-FILES still showed the job file 101B,
 * and the @MODE PEI after it got 102B and read its OUTPUT FILE: answer @TERMINAL from PEI. A @CLOSE-FILE -1
 * in the job (PEJ2) left the job file open too. A file the program opened, and a file opened with @OPEN-FILE
 * at the prompt, were closed when the program ended. mon_end_program closes files with
 * mon_file_table_close_all_but_scratch, which is called here where the program would end. */
static void mode_program_end_keeps_job_file(void)
{
    char cmd[256], why[200] = "";
    MonModeNext k;
    int stopped = 0, lines = 0;
    const int before = files_in_use();
    file_with("LANE2/PEJ1.MODE", "@CC PEJ1\r@MODE PEI\r");
    file_with("LANE2/PEI.MODE", "@TERMINAL\r@CC INNER LINE\r");
    file_with("LANE2/PEP.DATA", "");
    s_n = 0;
    s_out[0] = '\0';
    check(type("MODE PEJ1,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_MODE && mon_mode_running(), "MODE PEJ1");
    ConsoleIO *prev = mon_file_table_get_console();
    mon_file_table_set_console(mon_mode_console());
    while ((k = mon_mode_next(cmd, sizeof cmd, why, sizeof why)) == MON_MODE_RUN)
    {
        stopped |= job_line(cmd) == MON_COMMAND_NOT_SUPPORTED;
        if (++lines == 1)
        {
            /* a program started here opens a file of its own and ends without closing it */
            const int own_file = mon_file_open("PEP", "DATA", ACCESS_SEQ_READ);
            check(own_file >= FILE_NUMBER_MIN, "the program opens PEP:DATA");
            mon_file_table_close_all_but_scratch(NULL);
            check(own_file >= FILE_NUMBER_MIN && !mon_session()->open_files[own_file - FILE_NUMBER_MIN].in_use,
                  "the program's own file is closed at its end");
            check(files_in_use() == before + 1, "the job file is still open after the program ended");
        }
    }
    mon_mode_end();
    mon_file_table_set_console(prev);
    const int ok = k == MON_MODE_END && !stopped && strstr(s_out, "OUTPUT FILE: @TERMINAL") != NULL &&
                   strstr(s_out, "@CC INNER LINE") != NULL && strstr(s_out, "not carried out") == NULL;
    if (!ok)
    {
        printf("got %d stopped %d [%s] %s / %s\n", (int)k, stopped, s_out, why, s_step.why);
    }
    check(ok, "after a program ended, @MODE PEI reads its OUTPUT FILE: answer from PEI");
    check(files_in_use() == before, "every file of the jobs closed at the end");
}

/* The lane-2 vectors of NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/MODE-BATCH/
 * TEST-VECTORS.md, set Q (SINTRAN III VSX/500 L, the job's output file taken back off the pack). */
static void mode_vectors(void)
{
    char want[2048];
    s_files_before_jobs = mode_open_files();
    /* Q1: the OUTPUT FILE question of an inner MODE reads the NEW input (MODE 102640B before 102644B); an answer
     * without @ is ILLEGAL COMMAND and aborts the job (GCOM 035641B); the abort text goes to the outer output */
    file_with("LANE2/MQA.MODE", "@CC QA\r@MODE MQB\r@CC QA END\r");
    file_with("LANE2/MQB.MODE", "\"OQB\"\r@CC QB\r");
    static const char q1[] = NL "@CC QA\r" NL NL "@MODE MQB\r" NL "OUTPUT FILE: \"OQB\"\r" NL NL "ILLEGAL COMMAND" NL
                             " *** BATCH JOB ABORTED ***" NL NL;
    job("MODE MQA,\"OQA\"", "");
    holds("LANE2/OQA.SYMB", q1);
    check(!there("LANE2/OQB.SYMB"), "Q1: no OQB made");
    mode_files_closed("Q1: every file of the job closed");
    job("MODE MQA,TERMINAL", q1);
    mode_files_closed("Q1t: every file of the job closed");
    /* Q2: an empty output parameter in a job is the job's current output (102660B-102666B); the end of the inner
     * job prints nothing and does not close the outer output (NWBPA 042452B) */
    file_with("LANE2/MQC.MODE", "@CC QC\r@MODE MQD,\r@CC QC END\r");
    file_with("LANE2/MQD.MODE", "@CC QD\r");
    job("MODE MQC,\"OQC\"", "");
    holds("LANE2/OQC.SYMB", NL "@CC QC\r" NL NL "@MODE MQD,\r" NL NL "@CC QD\r" NL NL "@CC QC END\r" NL NL NL);
    mode_files_closed("Q2: every file of the job closed");
    /* Q3: a line of spaces is echoed and passed over, lower case runs, TAB inside a line is a space, TAB first is not
     * @ (GCOM 035613B-035641B, TCI 027071B-027077B) */
    file_with("LANE2/MQE.MODE", "@CC E1\r   \r@cc e2\r@CC\tE3\r\t@CC E4\r@CC NOTRUN\r");
    static const char q3[] = NL "@CC E1\r" NL NL "   \r" NL "@cc e2\r" NL NL "@CC\tE3\r" NL NL "\t@CC E4\r" NL NL
                             "ILLEGAL COMMAND" NL " *** BATCH JOB ABORTED ***" NL NL;
    job("MODE MQE,\"OQE\"", "");
    holds("LANE2/OQE.SYMB", q3);
    job("MODE MQE,TERMINAL", q3);
    /* Q4: a parity CR (215B) ends the line (TCI 027065B); the bare CR after it is passed over by GCOM but echoed as
     * it is in the file, 015B without parity, then CR LF; the LF never reaches GCOM */
    {
        static const unsigned char mqf[] = {0300, 0303, 0303, 0240, 0306, 0261, 0215, 0015, 0012,
                                            0300, 0303, 0303, 0240, 0306, 0262, 0215};
        static const unsigned char oqf[] = {0215, 0012, 0300, 0303, 0303, 0240, 0306, 0261, 0215, 0215, 0012,
                                            0215, 0012, 0015, 0215, 0012, 0300, 0303, 0303, 0240, 0306, 0262,
                                            0215, 0215, 0012, 0215, 0012, 0215, 0012};
        char path[256];
        unsigned char got[256];
        size_t n = 0;
        FILE *f;
        file_raw("LANE2/MQF.MODE", mqf, sizeof mqf);
        job("MODE MQF,\"OQF\"", "");
        (void)snprintf(path, sizeof path, "%s/LANE2/OQF.SYMB", s_root);
        f = fopen(path, "rb");
        if (f != NULL)
        {
            n = fread(got, 1, sizeof got, f);
            (void)fclose(f);
        }
        if (n != sizeof oqf || memcmp(got, oqf, n) != 0)
        {
            printf("Q4 OQF: %zu bytes:", n);
            for (size_t i = 0; i < n; i++)
            {
                printf(" %03o", got[i]);
            }
            printf("\n");
        }
        check(n == sizeof oqf && memcmp(got, oqf, n) == 0, "Q4: OQF byte for byte, the bare CR echoed as 015");
        job("MODE MQF,TERMINAL", NL "@CC F1\r" NL NL "\r" NL "@CC F2\r" NL NL NL);
    }
    /* Q5: 11 jobs open, the 12th MODE overflows (the limit M[145444B] is 20 words, 10 saved levels; the text 102510B,
     * then JABOR) */
    file_with("LANE2/MQG.MODE", "@MODE MQG,TERMINAL\r");
    (void)snprintf(want, sizeof want, NL);
    for (int i = 0; i < 11; i++)
    {
        (void)strcat(want, "@MODE MQG,TERMINAL\r" NL NL);
    }
    (void)strcat(want, " MODE STACK OVERFLOW" NL " *** BATCH JOB ABORTED ***" NL NL);
    job("MODE MQG,TERMINAL", want);
    mode_files_closed("Q5: every file of the 11 jobs closed");
}

/* A MODE job belongs to the session that started it: sintranx serves many sessions in one
 * process, and a job running at one terminal must not take the questions of another. */
static void mode_per_session(void)
{
    MonSession other;
    file_with("LANE2/MPS.MODE", "@CC S1\r@CC S2\r");
    s_n = 0;
    check(type("MODE MPS,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_MODE && mon_mode_running(),
          "a job runs in the console session");
    mon_session_init(&other);
    strcpy(other.user, mon_session()->user);   /* the same user: the file is in its folder */
    other.console = &s_io;
    {
        MonSession *before = mon_session_serve(&other);
        check(!mon_mode_running(), "another session has no job running");
        (void)mon_session_serve(before);
    }
    check(mon_mode_running(), "the console session's job is still there");
    {
        MonSession *before = mon_session_serve(&other);
        check(type("MODE MPS,TERMINAL", NULL, NULL, NULL) == MON_COMMAND_MODE && mon_mode_running(),
              "the other session starts a job of its own");
        (void)mon_session_serve(before);
    }
    mon_session_end(&other);   /* its job goes with it (the sanitizer sees a leak) */
    check(mon_mode_running(), "ending the other session leaves the console session's job");
    while (mon_mode_running())
    {
        mon_mode_end();
    }
}

/* The user commands, as SINTRAN III VSX/500 L did them on lane 2 (docs/measurements/
 * user-commands-and-mode-crlf-2026-12-03.md sections 1 to 4). */
static void users_json_has(const char *what, int want, const char *label)
{
    char path[256], got[8192];
    FILE *f;
    size_t n = 0;
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", s_root);
    f = fopen(path, "rb");
    if (f != NULL)
    {
        n = fread(got, 1, sizeof got - 1u, f);
        (void)fclose(f);
    }
    got[n] = 0;
    check((strstr(got, what) != NULL) == (want != 0), label);
}

static int64_t free_pages(void)
{
    int64_t pages = -1;
    return mon_config_get_unreserved_pages(&pages) == 1 ? pages : -1;
}

static int64_t reserved_of(const char *user)
{
    int64_t pages = -1;
    return mon_config_get_pages_reserved(user, &pages) == 1 ? pages : -1;
}

static void list_users_more(void)
{
    asked("LIST-USERS LANE2", NULL, NULL, "OUTPUT FILE: ");
    asked("LIST-USERS ,", NULL, NULL, "OUTPUT FILE: ");
    asked("LIST-USERS LANE2,", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-USERS LANE2", "", NULL, "OUTPUT FILE: " NL "USER 9 : PACK-ONE:LANE2" NL);
    told("LIST-USERS ,,", NULL, NULL,
         "USER 0 : PACK-ONE:SYSTEM" NL "USER 1 : PACK-ONE:FLOPPY-USER" NL "USER 2 : PACK-ONE:UTILITY" NL
         "USER 3 : PACK-ONE:ZZ2" NL "USER 4 : PACK-ONE:ZZ3" NL "USER 9 : PACK-ONE:LANE2" NL "USER 10 : PACK-ONE:ZZ1" NL);
    told("LI-US F-U,,", NULL, NULL, "USER 1 : PACK-ONE:FLOPPY-USER" NL);
    told("LIST-USERS FL-U,,", NULL, NULL, "USER 1 : PACK-ONE:FLOPPY-USER" NL);
    told("LIST-USERS PACK-ONE:LANE2,,", NULL, NULL, "USER 9 : PACK-ONE:LANE2" NL);
    told("LIST-USERS NOSUCHU,,", NULL, NULL, "");
    told("LIST-USERS R-W,,", NULL, NULL, "");
    /* LIST-USERS through 70B from an ND-100 program (the UE installer's FIND_NO_USERS, line 2244: LIST-USERS
     * ,<file>). nd-lang probe MUE1 cases 14 and 15 on lane 2, SYSTEM (docs/measurements/
     * ue-installer-commands-lane2-2026-12-21.md section 1): ,TERMINAL printed USER n : PACK-ONE:NAME CR LF for
     * each user, no blank line before; ,"MUE1U:DATA" wrote the same bytes and printed nothing; P+1. */
    {
        const MonCommandFn lu = mon_command_at_door("LIST-USERS", MON_DOOR_70B_ND100);
        check(lu != NULL, "MUE1 14: LIST-USERS has a 70B door");
        if (lu)
        {
            char why[200];
            s_n = 0;
            s_out[0] = '\0';
            check(lu(" ,TERMINAL", why, sizeof why) == MON_COMMAND_DONE &&
                      strcmp(s_out, "USER 0 : PACK-ONE:SYSTEM" NL "USER 1 : PACK-ONE:FLOPPY-USER" NL
                                    "USER 2 : PACK-ONE:UTILITY" NL "USER 3 : PACK-ONE:ZZ2" NL
                                    "USER 4 : PACK-ONE:ZZ3" NL "USER 9 : PACK-ONE:LANE2" NL
                                    "USER 10 : PACK-ONE:ZZ1" NL) == 0,
                  "MUE1 14: 70B LIST-USERS ,TERMINAL: every user, no blank line before");
            s_n = 0;
            s_out[0] = '\0';
            check(lu(" ,\"QQLU:DATA\"", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0' &&
                      there("LANE2/QQLU.DATA"),
                  "MUE1 15: 70B LIST-USERS to a quoted new file: nothing on the terminal, the file "
                  "made");
            /* A user name through 70B/317B: nd-lang probe M317L on lane 2, SYSTEM (MON lane low's boot 34, seven
             * cases): PACK-ONE:SYSTEM, SYSTEM and SYS each printed USER 0 : PACK-ONE:SYSTEM CR LF with no blank
             * line before; QQNOUSER and NOTIS (no such user) printed nothing; to a new file the same text (even
             * parity, 1 page), and with no user matching the file was made, 0 pages; all P+1. */
            static const char *const named[] = {" PACK-ONE:SYSTEM,TERMINAL", " SYSTEM,TERMINAL", " SYS,TERMINAL"};
            for (size_t k = 0; k < sizeof named / sizeof named[0]; k++)
            {
                s_n = 0;
                s_out[0] = '\0';
                check(lu(named[k], why, sizeof why) == MON_COMMAND_DONE &&
                          strcmp(s_out, "USER 0 : PACK-ONE:SYSTEM" NL) == 0,
                      "M317L: 70B LIST-USERS of a name to the terminal: that user's line, no blank line before");
            }
            s_n = 0;
            s_out[0] = '\0';
            check(lu(" QQNOUSER,TERMINAL", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0',
                  "M317L: 70B LIST-USERS of no such user: nothing printed");
            check(lu(" SYSTEM,\"QQLM1:DATA\"", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0',
                  "M317L: 70B LIST-USERS of a name to a new file: nothing on the terminal");
            holds("LANE2/QQLM1.DATA", "USER 0 : PACK-ONE:SYSTEM" NL);
            check(lu(" QQNOUSER,\"QQLM2:DATA\"", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0',
                  "M317L: 70B LIST-USERS of no such user to a new file: nothing on the terminal");
            holds("LANE2/QQLM2.DATA", "");
        }
    }
}

/* SET-DEFAULT-FILE-ACCESS <public>,<friend>,<own> (the UE installer's MODE job: ",N,RWAD,," as USER-ENVIRONMENT,
 * ",,RWACD,," as SCRATCH). Lane 2 (nd-lang lane2-commands/SDF.cmds and probe SDFA, round 42 of
 * docs/measurements/test-system-layout-2026-12-13.md; lane B's log-out and cold-boot runs,
 * ue-installer-commands-lane2-2026-12-21.md sections 5.4 and 5.5): the current user's default access word, kept
 * with the user (it lasts over a log-out and a cold boot); an empty field leaves that tier; a fourth field is not
 * looked at; a bad letter: ILLEGAL CHARACTER IN PARAMETER; nothing printed; through 70B the same. */
static unsigned default_access_of(const char *user)
{
    unsigned w = 0;
    const int r = mon_config_get_default_file_access(user, &w);
    check(r >= 0, "the user's default access word is not of a wrong form");
    return r == 1 ? w : 0177777u; /* not there: the system default */
}

static void set_default_access(void)
{
    /* own bits 0-4, friend 5-9, public 10-14; R=1 W=2 A=4 C=8 D=16 */
    const unsigned R = 1, W = 2, A = 4, C = 8, D = 16;
    char user_was[sizeof mon_session()->user];
    (void)snprintf(user_was, sizeof user_was, "%s", mon_session()->user);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    const unsigned system_was = default_access_of("SYSTEM");
    told("SET-DEFAULT-FILE-ACCESS R,RWA,RWAD", NULL, NULL, "");
    check(default_access_of("SYSTEM") == ((R << 10) | ((R | W | A) << 5) | (R | W | A | D)),
          "SDF: R,RWA,RWAD sets the three tiers (lane 2's SYSTEM before the run)");
    told("SET-DEFAULT-FILE-ACCESS,N,RWAD,,", NULL, NULL, "");
    check(default_access_of("SYSTEM") == (((R | W | A | D) << 5) | (R | W | A | D)),
          "SDF: ,N,RWAD,, gives PUBLIC NONE, FRIEND RWAD, own as it was");
    told("SET-DEFAULT-FILE-ACCESS,,RWACD,,", NULL, NULL, "");
    check(default_access_of("SYSTEM") == (((R | W | A | C | D) << 5) | (R | W | A | D)),
          "SDF: ,,RWACD,, gives FRIEND RWACD, the rest as it was");
    told("SET-DEFAULT-FILE-ACCESS W,,,", NULL, NULL, "");
    check(default_access_of("SYSTEM") == ((W << 10) | ((R | W | A | C | D) << 5) | (R | W | A | D)),
          "SDF: W,,, gives PUBLIC WRITE");
    const unsigned util = default_access_of("UTILITY");
    told("SET-DEFAULT-FILE-ACCESS N,N,RWACD,UTILITY", NULL, NULL, "");
    check(default_access_of("UTILITY") == util &&
              default_access_of("SYSTEM") == (R | W | A | C | D),
          "SDF: a fourth field (UTILITY) is not looked at: SYSTEM's own goes RWACD");
    const unsigned before = default_access_of("SYSTEM");
    told("SET-DEFAULT-FILE-ACCESS X,,,", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("SET-DEFAULT-FILE-ACCESS,,,NOSUCHU", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("SET-DEFAULT-FILE-ACCESS R,RX,R", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    check(default_access_of("SYSTEM") == before,
          "SDF: a bad letter changes nothing (SDFIA reads all three fields before it writes)");
    stops("SET-DEFAULT-FILE-ACCESS", NULL);
    /* through 70B (probe SDFA: ,R,RW,, printed nothing, P+1, then PUBLIC READ, FRIEND READ, WRITE) */
    const MonCommandFn sd = mon_command_at_door("SET-DEFAULT-FILE-ACCESS", MON_DOOR_70B_ND100);
    check(sd != NULL, "SDFA: SET-DEFAULT-FILE-ACCESS has a 70B door");
    if (sd)
    {
        char why[200];
        s_n = 0;
        s_out[0] = '\0';
        check(sd(",R,RW,,", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0' &&
                  default_access_of("SYSTEM") == ((R << 10) | ((R | W) << 5) | (R | W | A | C | D)),
              "SDFA: 70B ,R,RW,, sets public and friend, nothing printed");
    }
    /* SYSTEM's word put back for the tests after this one (not there before: the system default) */
    char why2[200];
    check(mon_config_set_default_file_access(
              "SYSTEM", system_was == 0177777u ? MON_RIGHTS_SYSTEM_DEFAULT : system_was, why2,
              sizeof why2) == 0,
          "SYSTEM's default access word put back");
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", user_was);
}

static void user_space(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("CREATE-USER TST.E", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("CREATE-USER ABCDEFGHIJKLMNOPQ", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    told("CREATE-USER ABCDEFGHIJKLMNOP", NULL, NULL, "");
    told("CREATE-USER 123", NULL, NULL, "");
    {
        unsigned dir = 9, index = 99;
        check(mon_config_get_user_index("123", &dir, &index) && index == 6u, "123: the lowest free slot (6)");
    }
    users_json_has("\"ndfs.user_date_created\"", 1, "a new user has its created date");
    stops("GIVE-USER-SPACE ZZ2,1", NULL);
    check(mon_config_set_unreserved_pages(0) == 1, "the directory: 0 pages unreserved");
    asked("GIVE-USER-SPACE", NULL, NULL, "USER NAME: ");
    asked("GIVE-USER-SPACE ZZ2,", NULL, NULL, "NUMBER OF PAGES: ");
    told("GIVE-USER-SPACE ZZ2,100", NULL, NULL, NL "NOT SO MUCH SPACE UNRESERVED IN DIRECTORY" NL);
    told("GIVE-USER-SPACE ZZ2,0", NULL, NULL, NL "TWO PAGES MUST BE LEFT UNRESERVED" NL);
    told("GIVE-USER-SPACE ZZ2,", "", NULL, "NUMBER OF PAGES: " NL NL "TWO PAGES MUST BE LEFT UNRESERVED" NL);
    told("GIVE-USER-SPACE ZZ2,-1", NULL, NULL, NL "ILLEGAL PARAMETER" NL);
    told("GIVE-USER-SPACE ZZ2,X", NULL, NULL, NL "NOT DECIMAL NUMBER" NL);
    told("GIVE-USER-SPACE NOSUCHU,1", NULL, NULL, NL "NO SUCH USER NAME IN MAIN DIRECTORY" NL);
    told("GIVE-USER-SPACE ZZ,1", NULL, NULL, NL "AMBIGUOUS USER NAME" NL);
    told("GIVE-USER-SPACE ZZ_2,1", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("GIVE-USER-SPACE ZZ2,99999", NULL, NULL, NL "NOT SO MUCH SPACE UNRESERVED IN DIRECTORY" NL);
    check(mon_config_set_unreserved_pages(100) == 1, "the directory: 100 pages unreserved");
    told("GIVE-USER-SPACE ZZ2 97", NULL, NULL, "");
    check(reserved_of("ZZ2") == 97 && free_pages() == 3, "97 given: 97 reserved, 3 unreserved");
    told("GIVE-USER-SPACE ZZ2,1", NULL, NULL, "");
    check(reserved_of("ZZ2") == 98 && free_pages() == 2, "1 more: added, 98 reserved");
    told("GIVE-USER-SPACE ZZ2,3", NULL, NULL, NL "NOT SO MUCH SPACE UNRESERVED IN DIRECTORY" NL);
    told("GIVE-USER-SPACE ZZ2,2", NULL, NULL, NL "TWO PAGES MUST BE LEFT UNRESERVED" NL);
    /* GIVE-USER-SPACE through 70B from an ND-100 program (the UE installer's GIVE_USER_SPACE). nd-lang probes GUSA,
     * GUSB and GUSC on lane 2 as SYSTEM (lane2-commands/GUS.cmds, round 42 of
     * docs/measurements/test-system-layout-2026-12-13.md): PACK-ONE:QQGU 5 gave 5 pages and printed nothing;
     * QQGU 999999 printed NOT SO MUCH SPACE UNRESERVED IN DIRECTORY; QQGU,-1 printed ILLEGAL PARAMETER; each back at
     * P+1 with A D T X as loaded. The carve: GIUSE (006-S3FS 144612B) is the routine for both doors. */
    {
        const MonCommandFn gu = mon_command_at_door("GIVE-USER-SPACE", MON_DOOR_70B_ND100);
        check(gu != NULL, "GUSA: GIVE-USER-SPACE has a 70B door");
        if (gu)
        {
            char why[200];
            s_n = 0;
            s_out[0] = '\0';
            check(gu(" PACK-ONE:ZZ2 3", why, sizeof why) == MON_COMMAND_DONE &&
                      strcmp(s_out, NL "NOT SO MUCH SPACE UNRESERVED IN DIRECTORY" NL) == 0,
                  "GUSB: 70B GIVE-USER-SPACE past the unreserved pages: NOT SO MUCH SPACE");
            s_n = 0;
            s_out[0] = '\0';
            check(gu(" ZZ2,-1", why, sizeof why) == MON_COMMAND_DONE &&
                      strcmp(s_out, NL "ILLEGAL PARAMETER" NL) == 0,
                  "GUSC: 70B GIVE-USER-SPACE ZZ2,-1: ILLEGAL PARAMETER");
            check(mon_config_set_unreserved_pages(7) == 1, "the directory: 7 pages unreserved");
            s_n = 0;
            s_out[0] = '\0';
            check(gu(" PACK-ONE:ZZ2 5", why, sizeof why) == MON_COMMAND_DONE && s_out[0] == '\0' &&
                      reserved_of("ZZ2") == 103 && free_pages() == 2,
                  "GUSA: 70B GIVE-USER-SPACE PACK-ONE:ZZ2 5: given, nothing printed");
            told("TAKE-USER-SPACE ZZ2,5", NULL, NULL, "");
            check(mon_config_set_unreserved_pages(2) == 1,
                  "the directory: back to 2 pages unreserved");
            check(gu(" ZZ2", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                  "70B GIVE-USER-SPACE without a page count (its question): not measured, stops by "
                  "name");
            check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
            check(gu(" ZZ2,1", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
                  "70B GIVE-USER-SPACE by a user other than SYSTEM: not measured, stops by name");
            check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
        }
    }
    told("TAKE-USER-SPACE ZZ2,8", NULL, NULL, "");
    check(reserved_of("ZZ2") == 90 && free_pages() == 10, "TAKE-USER-SPACE: the pages go back");
    stops("TAKE-USER-SPACE ZZ2,91", NULL);
    stops("TAKE-USER-SPACE", NULL);
    /* DELETE-USER */
    asked("DELETE-USER", NULL, NULL, "USER NAME: ");
    told("DELETE-USER NOSUCHU", NULL, NULL, NL "NO SUCH USER NAME IN MAIN DIRECTORY" NL);
    told("DELETE-USER ZZ", NULL, NULL, NL "AMBIGUOUS USER NAME" NL);
    told("DELETE-USER ZZ_X", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    file("ZZ3/F1.DATA");
    told("DELETE-USER ZZ3", NULL, NULL, NL "USER HAS FILES" NL);
    told("DELETE-USER", "ZZ2", NULL, "USER NAME: ZZ2" NL);
    {
        unsigned dir = 9, index = 99;
        check(!mon_config_get_user_index("ZZ2", &dir, &index) && free_pages() == 100 && !there("ZZ2"),
              "ZZ2 gone, its 90 pages back, its folder gone");
    }
    told("CREATE-USER QQ", NULL, NULL, "");
    {
        unsigned dir = 9, index = 99;
        check(mon_config_get_user_index("QQ", &dir, &index) && index == 3u, "QQ takes ZZ2s free slot 3");
    }
    told("DELETE-USER QQ,X", NULL, NULL, "");
    told("DELETE-USER 123", NULL, NULL, "");
    told("DELETE-USER ABCDEFGHIJKLMNOP", NULL, NULL, "");
    {
        /* a user logged in at another terminal: not measured */
        MonSession other;
        memset(&other, 0, sizeof other);
        mon_session_init(&other);
        other.console = &s_io;
        check(mon_session_add(&other, 0u) != 0u, "a second terminal");
        (void)snprintf(other.user, sizeof other.user, "%s", "ZZ1");
        other.logged_in = true;
        stops("DELETE-USER ZZ1", NULL);
        mon_session_end(&other);
        mon_session_remove(&other);   /* off the list before the record goes out of scope */
    }
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    told("GIVE-USER-SPACE ZZ3,1", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("GIVE-USER-SPACE", "ZZ3", NULL, "USER NAME: ZZ3" NL NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("DELETE-USER ZZ3", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("DELETE-USER", "ZZ3", NULL, "USER NAME: ZZ3" NL NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    stops("TAKE-USER-SPACE ZZ3,1", NULL);
}

/* A program that reads from a MODE job (section 5): probe PRDB reads bytes from terminal 1 with
 * MON 1, prints each as 6 octal digits and a space, stops at Q; the host ends a program with CR LF. */
static void prdb(void)
{
    ConsoleIO *c = mon_file_table_get_console();
    char text[16];
    for (int i = 0; i < 16; i++)
    {
        uint8_t b = 0;
        bool brk = false;
        if (mon_tin_take(true, &b, &brk) != MON_TIN_BYTE)
        {
            break;
        }
        (void)snprintf(text, sizeof text, "%06o ", b);
        for (const char *p = text; *p; p++)
        {
            c->write_char(c->context, (unsigned char)*p);
        }
        if (b == 'Q')
        {
            break;
        }
    }
    c->write_char(c->context, '\r');
    c->write_char(c->context, '\n');
}

static void mode_program_one(const char *host, const char *bytes, const char *mode_line)
{
    char cmd[256];
    file_with(host, bytes);
    check(mon_command_begin(mode_line, own, OWN, &s_step) == MON_COMMAND_MODE, mode_line);
    ConsoleIO *prev = mon_file_table_get_console();
    mon_file_table_set_console(mon_mode_console());
    while (mon_mode_next(cmd, sizeof cmd, s_step.why, sizeof s_step.why) == MON_MODE_RUN)
    {
        if (strcmp(cmd, "PRDB") == 0)
        {
            prdb();
        }
        else
        {
            (void)job_line(cmd);
        }
    }
    mon_mode_end();
    mon_file_table_set_console(prev);
}

static void mode_program(void)
{
    mode_program_one("LANE2/MR1.MODE", "@CC R1\r\n@PRDB\r\nAB\r\nQ\r\n@CC R1 END\r\n", "MODE MR1,\"OR1\"");
    holds("LANE2/OR1.SYMB", NL "@CC R1\r" NL NL "@PRDB\r" NL "A000101 B000102 \r000015 Q000121 " NL "\r" NL
                            "@CC R1 END\r" NL NL NL);
    mode_program_one("LANE2/MR2.MODE", "@CC R1\r@PRDB\rAB\rQ\r@CC R1 END\r", "MODE MR2,\"OR2\"");
    holds("LANE2/OR2.SYMB", NL "@CC R1\r" NL NL "@PRDB\r" NL "A000101 B000102 \r000015 Q000121 " NL "\r" NL
                            "@CC R1 END\r" NL NL NL);
    mode_program_one("LANE2/MR3.MODE", "@CC R1\r\n@PRDB\r\nA\nB\rQ\r\n@CC R1 END\r\n", "MODE MR3,\"OR3\"");
    holds("LANE2/OR3.SYMB", NL "@CC R1\r" NL NL "@PRDB\r" NL "A000101 B000102 \r000015 Q000121 " NL "\r" NL
                            "@CC R1 END\r" NL NL NL);
}


/* A :PROG file shaped like the NOTIS-DS files of the lane-2 measurement: header words 2-5 the
 * banks, Bank 1 from byte 512, Bank 2 from byte 0x20200; word i of a bank is i XOR tag. Header
 * words 0 and 1 (start, restart) 0B and s_prog_restart: the products on lane 2 had 0B 1B
 * (NOTIS-DS-NO-D04, WP-MAIN-NO-M08), probe PREGSA 0B 0B. */
static unsigned s_prog_restart = 1u;
static unsigned prog_word(unsigned i, unsigned tag) { return (i ^ tag) & 0xFFFFu; }
static void prog_file(const char *host, unsigned last1, unsigned first2, unsigned last2, unsigned tag1,
                      unsigned tag2)
{
    char path[256];
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "wb");
    if (f == NULL) exit(2);
    unsigned hdr[256] = {0};
    hdr[1] = s_prog_restart;
    hdr[3] = last1; hdr[4] = first2; hdr[5] = last2;
    for (int i = 0; i < 256; i++) { fputc((int)(hdr[i] >> 8), f); fputc((int)(hdr[i] & 0xFF), f); }
    for (unsigned i = 0; i < 0x10000u; i++) {   /* Bank 1, then the rest of the first 64K words */
        unsigned w = i <= last1 ? prog_word(i, tag1) : 0u;
        fputc((int)(w >> 8), f); fputc((int)(w & 0xFF), f);
    }
    if (last2 >= first2) {
        for (unsigned i = first2; i <= last2; i++) {
            unsigned w = prog_word(i, tag2);
            fputc((int)(w >> 8), f); fputc((int)(w & 0xFF), f);
        }
    }
    (void)fclose(f);
}

/* The pages ndmonlib keeps, against the lane-2 rule (mon_segments.h): the bank's words, then up to
 * the page end the loader's buffer. */
static void segment_pages(void)
{
    uint16_t *w = NULL;
    const MonSegment *s = NULL;
    char why[200];
    int ok;
    check(mon_segment_pages(0132, &w, &s, why, sizeof why) == 0 && s->pages == 56 && s->logad == 0100
              && s->sgsta == 0160000, "DS1D: 56 pages, LOGAD 100B, SGSTA 160000B (lane 2)");
    ok = w != NULL;
    for (unsigned k = 0; ok && k < 56u * 1024u; k++)
        ok = w[k] == (k <= 0156013u ? prog_word(k, 0x1111) : prog_word(k - 0140000u, 0x1111));
    check(ok, "DS1D: Bank 1, then each word after the end = the word 140000B earlier");
    uint16_t *d1 = w;
    w = NULL;
    check(mon_segment_pages(0133, &w, &s, why, sizeof why) == 0 && s->pages == 42, "DS2D: 42 pages");
    ok = w != NULL && d1 != NULL;
    for (unsigned k = 0; ok && k < 42u * 1024u; k++)
        ok = w[k] == (k <= 0123265u ? prog_word(k, 0x2222) : d1[k]);
    check(ok, "DS2D: after the end, the DS1D words at the same addresses (the buffer of the load before)");
    free(w); free(d1);
    w = NULL;
    check(mon_segment_pages(0134, &w, &s, why, sizeof why) == 0 && s->pages == 110, "DSD: 110 pages (lane 2)");
    ok = w != NULL;
    for (unsigned k = 0; ok && k < 64u * 1024u; k++)
        ok = w[k] == (k <= 0177300u ? prog_word(k, 0x3333) : prog_word(k - 0140000u, 0x3333));
    for (unsigned v = 0; ok && v < 46u * 1024u; v++) {
        unsigned want = v < 02000u ? 0u : v <= 0133661u ? prog_word(v, 0x4444) : prog_word(v - 02000u, 0x3333);
        ok = w[0100u * 1024u + v] == want;
    }
    check(ok, "DSD: Bank 1 on pages 0-77B, page 100B 0, Bank 2 from 101B, its tail Bank 1 words at buffer v-2000B");
    free(w);
}

/* Two-bank :PROG files whose Bank 1 is shorter than 64 pages, shaped like the three files of the
 * lane-2 measurement (nd-lang docs/measurements/reentrant-segments-short-bank1-2026-12-09.md):
 * WP-PRM-M08 (Bank 1 0-073652B, Bank 2 014000B-032376B), TF-MAIN-N09 (0-170350B, 073000B-176212B,
 * Bank 2 not on a page) and WP-PRINT-N09 (0-1760B, 170000B-170143B). On lane 2 the segments were 78,
 * 128 and 125 pages: Bank 1 from page 0, the pages after it up to 77B all 0, Bank 2 from segment
 * page 100B + its first address, the Bank 2 pages below that all 0; Bank 2's first piece in the
 * loader's buffer from word (first address AND 1777B), so the words below it in its first page are
 * what the buffer held. Loaded after the DS files, so every buffer word they need is known:
 * DSD Bank 2 (46002 words from 2000B) left buffer word i = word 2000B+i of that bank. */
static int seg_words(unsigned number, unsigned pages, uint16_t **w)
{
    const MonSegment *s = NULL;
    char why[200];
    *w = NULL;
    return mon_segment_pages(number, w, &s, why, sizeof why) == 0 && s->pages == pages && *w != NULL;
}
static void short_bank1_segments(void)
{
    uint16_t *w = NULL;
    int ok;
    prog_file("SYSTEM/SB-PRM.PROG", 073652, 014000, 032376, 0x5151, 0x5252);
    prog_file("SYSTEM/SB-TF.PROG", 0170350, 073000, 0176212, 0x6161, 0x6262);
    prog_file("SYSTEM/SB-PRINT.PROG", 01760, 0170000, 0170143, 0x7171, 0x7272);
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)SB-PRM SBPRM", NULL, NULL, "");
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)SB-TF SBTF", NULL, NULL, "");
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)SB-PRINT SBPRINT", NULL, NULL, "");

    check(seg_words(mon_segment_number("SBPRM", 5), 78, &w), "WP-PRM shape: 78 pages (lane 2 WPPRMM)");
    ok = w != NULL;
    for (unsigned k = 0; ok && k < 0100u * 1024u; k++)
        ok = w[k] == (k <= 073652u ? prog_word(k, 0x5151) : k < 074000u ? prog_word(02000u + k, 0x4444) : 0u);
    for (unsigned v = 0; ok && v < 016u * 1024u; v++)
        ok = w[0100u * 1024u + v] == (v < 014000u ? 0u : v <= 032376u ? prog_word(v, 0x5252)
                                                                       : prog_word(v - 014000u, 0x5151));
    check(ok, "WP-PRM shape: Bank 1, buffer to its page end, 0 to page 77B; Bank 2 at 100B+6, 0 below, "
              "its tail Bank 1 words at buffer v-14000B");
    free(w);

    check(seg_words(mon_segment_number("SBTF", 4), 128, &w), "TF-MAIN shape: 128 pages (lane 2 TFMAINN)");
    ok = w != NULL;
    for (unsigned k = 0; ok && k < 0100u * 1024u; k++)
        ok = w[k] == (k <= 0170350u ? prog_word(k, 0x6161) : k < 0172000u ? prog_word(k - 0140000u, 0x6161) : 0u);
    for (unsigned v = 0; ok && v < 0100u * 1024u; v++) {
        unsigned want = v < 072000u    ? 0u
                        : v < 073000u  ? prog_word(0140000u + v - 072000u, 0x6161)   /* buffer words 0-777B */
                        : v <= 0176212u ? prog_word(v, 0x6262)
                                        : prog_word(v - 072000u, 0x6161);
        ok = w[0100u * 1024u + v] == want;
    }
    check(ok, "TF-MAIN shape: Bank 2 from buffer word 1000B, so its first page starts with buffer words 0-777B");
    free(w);

    check(seg_words(mon_segment_number("SBPRINT", 7), 125, &w), "WP-PRINT shape: 125 pages (lane 2 WPPRINN)");
    ok = w != NULL;
    for (unsigned k = 0; ok && k < 0100u * 1024u; k++)
        ok = w[k] == (k <= 01760u ? prog_word(k, 0x7171) : k < 02000u ? prog_word(072000u + k, 0x6262) : 0u);
    for (unsigned v = 0; ok && v < 075u * 1024u; v++) {
        unsigned i = v - 0170000u;
        unsigned want = v < 0170000u   ? 0u
                        : v <= 0170143u ? prog_word(v, 0x7272)
                        : i <= 01760u   ? prog_word(i, 0x7171)
                                        : prog_word(072000u + i, 0x6262);
        ok = w[0100u * 1024u + v] == want;
    }
    check(ok, "WP-PRINT shape: Bank 1 one page, 0 to 77B; Bank 2 alone on page 100B+60");
    free(w);
}


/* 323B with a reentrant segment: fake ND-100 page tables (mon_323B_SegmentOverlay.c has the
 * sources: SPLRE, STRSEG, REPT). */
static uint32_t s_pit[16][64];
static unsigned s_placed_segment, s_placed_pages, s_place_calls;
static int fake_in_memory(void *cpu, unsigned segment, const uint16_t *words, unsigned pages, uint32_t *first,
                          char *why, size_t why_max)
{
    (void)cpu; (void)why; (void)why_max;
    s_place_calls++;
    s_placed_segment = segment;
    s_placed_pages = pages;
    *first = 0200u;   /* physical page 200B on */
    return words != NULL ? 0 : -1;
}
static void fake_pit_write(void *cpu, unsigned pit, unsigned page, uint16_t protect, uint32_t phys)
{
    (void)cpu;
    s_pit[pit & 15u][page & 63u] = ((uint32_t)protect << 16) | (phys & 0xFFFFu);
}

static unsigned s_swap_writes, s_page_backs;
static uint32_t s_back[16][64];
static int s_escape_seen_in_call = -1;
static int fake_swap_write(void *cpu, char *why, size_t why_max)
{
    s_escape_seen_in_call = mon_get_escape_enabled(1) ? 1 : 0;
    (void)cpu; (void)why; (void)why_max;
    s_swap_writes++;
    return 0;
}
static int fake_page_back(void *cpu, unsigned pit, unsigned page, char *why, size_t why_max)
{
    (void)cpu; (void)why; (void)why_max;
    s_page_backs++;
    s_back[pit & 15u][page & 63u]++;
    return 0;
}

/* nd100_page_unwritten: the entry back to the program's own page, the words of a swap area never written */
#define UNW (((uint32_t)0160000u << 16) | 07777u)
static unsigned s_unwritten;
static int fake_page_unwritten(void *cpu, unsigned pit, unsigned page, char *why, size_t why_max)
{
    (void)cpu; (void)why; (void)why_max;
    s_unwritten++;
    s_pit[pit & 15u][page & 63u] = UNW;
    return 0;
}

static uint32_t fake_pit_read(void *cpu, unsigned pit, unsigned page);
static MonResult overlay_call(int hooks, unsigned seg, unsigned f1, unsigned n1, unsigned f2, unsigned n2)
{
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    if (hooks) {
        ctx.nd100_segment_in_memory = fake_in_memory;
        ctx.nd100_pit_write = fake_pit_write;
        ctx.nd100_swap_write = fake_swap_write;
        ctx.nd100_page_back = hooks == 3 ? NULL : fake_page_back;
        ctx.nd100_pit_read = hooks == 4 ? NULL : fake_pit_read;
        ctx.nd100_page_unwritten = hooks == 2 ? NULL : fake_page_unwritten;
    }
    MonArgs_323B a;
    memset(&a, 0, sizeof a);
    a.SegmentNo = seg; a.Page1A1 = f1; a.NoPageA1 = n1; a.Page1A2 = f2; a.NoPageA2 = n2;
    MonResult r = mon_work_323B_SegmentOverlay(&ctx, &a);
    return ctx.halt_requested ? MON_ERROR : r;
}

static int pit_only(unsigned pit, unsigned from, unsigned to, unsigned phys0)
{
    for (unsigned t = 0; t < 16u; t++)
        for (unsigned k = 0; k < 64u; k++) {
            uint32_t want = (t == pit && k >= from && k < to) ? (((uint32_t)060000u << 16) | (phys0 + k)) : 0u;
            if (s_pit[t][k] != want) return 0;
        }
    return 1;
}

/* BUGS S79 (sintranx): SINTRAN III's 323B (SPLRE, RP-P2-SEGADM.NPL 071072B) sets 5IESC of the caller's terminal
 * DFLAG on entry and clears it at the normal end (ESPLRE 071043B) only when it was clear before; the error exits
 * (CR15ERRD 071040B, RETSTUPR at 071111B) do not pass ESPLRE. */
static void segment_overlay_escape(void)
{
    printf("== 323B disables ESCAPE while it runs (S79) ==\n");
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    rt->w[MON_RT_RSEGM] = 0;
    prog->subsystem_whole = false;

    mon_set_escape_enabled(1, true);
    MonResult r = overlay_call(1, 0, 0, 0, 0, 0);
    check(r == MON_SUCCESS && mon_get_escape_enabled(1), "323B normal end, escape on before: on after (ESPLRE)");

    mon_set_escape_enabled(1, false);
    r = overlay_call(1, 0, 0, 0, 0, 0);
    check(r == MON_SUCCESS && !mon_get_escape_enabled(1), "323B normal end, escape off before: still off");

    mon_set_escape_enabled(1, true);
    r = overlay_call(1, 5, 0201, 1, 0, 0);
    check(r == MON_ERROR && !mon_get_escape_enabled(1), "323B error exit (CR15ERRD): escape left off");

    /* while 323B runs, escape is off: seen by the swap-write hook, called inside SPLRE (WSEGX 071134B) */
    mon_set_escape_enabled(1, true);
    s_escape_seen_in_call = -1;
    r = overlay_call(1, 0, 0, 0, 0, 0);
    check(r == MON_SUCCESS && s_escape_seen_in_call == 0, "inside 323B: escape off");
    mon_set_escape_enabled(1, true);
    rt->w[MON_RT_RSEGM] = 0;
}

/* The order of SPLRE's steps, read in the L07 carve (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/
 * segments/025-S3IRPIT.bin, base 032000B; nd-lang docs/measurements/323b-carve-2026-12-18.md):
 *   071130B-071136B  SegmentNo 0 and RSEGM 0: CALL WSEGX, the swap copy written;
 *   071137B-071161B  SegmentNo not 0: LEGSEG (066715B: above SGMAX or equal to 1 is ERROR 15), ...;
 *   071162B-071167B  CCHLIMS on area 1, then area 2.
 * So the swap copy is written before an area is checked, and segment 1 is ERROR 15 whatever the areas. */
/* 221B CreateFile from an ND-500 program with fewer than 3 arguments: the handler filled in a start address of 0 and
 * a page count of 1, values nobody measured (every lane-2 case, nd-lang tests/moncall M221, passed all 3); now it stops
 * by name (BUGS M12). */
extern MonResult mon_221B_CreateFile(MonContext* ctx);
static void create_file_few_args_stops(void)
{
    printf("== 221B CreateFile with fewer than 3 arguments stops by name (M12) ==\n");
    for (unsigned n = 1; n <= 2; n++) {
        MonContext ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.mon_number = 0221;
        ctx.arg_count = n;
        (void)mon_221B_CreateFile(&ctx);
        check(ctx.halt_requested && ctx.halt_reason != NULL && strstr(ctx.halt_reason, "221B") != NULL,
              n == 1 ? "221B with 1 argument: stops by name" : "221B with 2 arguments: stops by name");
    }
}

/* 236B SetPermanentOpen. The generated stub answered error -1 for every call, an answer SINTRAN III never gave; from
 * an ND-500 program it stops by name (not measured). From an ND-100 program, measured on lane 2 (probes MHPOA and
 * MHPOB, BUGS M215): an open file is marked, the call skips, and 43B -1 and the program's end leave it open while a
 * file not marked is closed; 77B (no file) and 1 (the terminal) skip with nothing done. The ND-100 part is in
 * test_mon_handlers.c (test_236B_set_permanent_open). */
extern MonResult mon_236B_SetPermanentOpen(MonContext* ctx);
static void set_permanent_open_stops(void)
{
    printf("== 236B SetPermanentOpen (M215) ==\n");
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.mon_number = 0236;
    (void)mon_236B_SetPermanentOpen(&ctx);
    check(ctx.halt_requested && ctx.halt_reason != NULL && strstr(ctx.halt_reason, "236B") != NULL,
          "236B from an ND-500 program: stops by name, not error -1 (M215)");

}

static void segment_overlay_order(void)
{
    printf("== 323B: the order of SPLRE's steps (L07 carve) ==\n");
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    rt->w[MON_RT_RSEGM] = 0;
    prog->subsystem_whole = false;
    s_swap_writes = 0;
    check(overlay_call(1, 0, 0201, 1, 0, 0) == MON_ERROR && s_swap_writes == 1u,
          "323B SegmentNo 0, RSEGM 0, first page 201B: swap copy written (WSEGX 071134B), then ERROR 15 (CCHLIMS)");
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.nd100_segment_in_memory = fake_in_memory;
    ctx.nd100_pit_write = fake_pit_write;
    ctx.nd100_swap_write = fake_swap_write;
    ctx.nd100_page_back = fake_page_back;
    ctx.nd100_pit_read = fake_pit_read;
    MonArgs_323B a;
    memset(&a, 0, sizeof a);
    a.SegmentNo = 1; a.Page1A1 = 0; a.NoPageA1 = 1;
    (void)mon_work_323B_SegmentOverlay(&ctx, &a);
    check(ctx.halt_requested && ctx.halt_reason != NULL && strstr(ctx.halt_reason, "ERROR 15") != NULL,
          "323B SegmentNo 1: ERROR 15 ILLEGAL SEGMENT NUMBER (LEGSEG 066721B: A = 1)");
    rt->w[MON_RT_RSEGM] = 0;
    mon_set_escape_enabled(1, true);
}

static void segment_overlay(void)
{
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(0, 0132, 0, 070, 0100, 0) == MON_ERROR, "323B with a segment on a host without page tables stops");
    /* A host without one of the hooks a step needs: the call stops by name, it does not answer P+1 with the step left
     * out (BUGS M214). SegmentNo 0 with RSEGM 0 writes the swap copy (WSEGX 071134B); with no swap-write hook it was
     * P+1 with nothing written. */
    rt->w[MON_RT_RSEGM] = 0;
    check(overlay_call(0, 0, 0, 077, 0101, 5) == MON_ERROR,
          "323B SegmentNo 0, RSEGM 0, a host with no swap-write hook: stops by name (M214)");
    /* an area page past the segment's pages goes back from the swap copy (M2SP); with no page-back hook it was left */
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = true;
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(3, 0132, 0, 071, 0100, 0) == MON_ERROR,
          "323B: an area page to give back from the swap copy, a host with no page-back hook: stops by name (M214)");
    /* the program's own copy of a page is read in the page table (WPM); with no page-table read it was not looked at */
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(4, 0132, 0, 070, 0100, 0) == MON_ERROR,
          "323B with a segment, a host with no page-table read: stops by name (M214)");
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    memset(s_pit, 0, sizeof s_pit);
    /* nd-lang probe MONST run as the file PMONST (docs/measurements/reentrant-subsystem-start-2026-12-09.md
     * section 6): its one-page segment over pages 0-77B left 140000B and 100000B reading what they read before. */
    check(overlay_call(1, 0132, 0, 071, 0100, 0) == MON_SUCCESS && pit_only(1, 0, 070, 0200),
          "323B: area page 70B, past DS1D's 70B pages, stays the program's page (MONST as a file)");
    /* nd-lang probe M2SP on lane 2 (lane2-commands/M2SP.cmds, 2026-12-22): 111 written into page 72B, 323B (0, 0, 100B,
     * 0, 0, 1) wrote the swap copy, 222 written there, then DS1D (pages 0-67B) over pages 60B-77B: page 72B, in the area
     * past DS1D's last page, read 111, the swap copy, not 222; no page fault; after 323B 0 again it read 111. */
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    memset(prog->overlay_area, 0, sizeof prog->overlay_area);
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(1, 0, 0, 0100, 0, 0) == MON_SUCCESS && prog->swap_written,
          "M2SP 1: 323B 0, the swap copy written");
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    check(overlay_call(1, 0132, 060, 020, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132,
          "M2SP 4: DS1D over pages 60B-77B: P+1, RSEGM 132B");
    {
        int ok = s_page_backs == 010;
        for (unsigned k = 060; k < 0100; k++)
            ok = ok && s_back[1][k] == (k >= 070 ? 1u : 0u);
        check(ok && pit_only(1, 060, 070, 0200),
              "M2SP 4: pages 70B-77B, in the area past DS1D's pages, get the swap copy back; "
              "60B-67B are DS1D's");
    }
    check(overlay_call(1, 0, 060, 020, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0,
          "M2SP 5: back to 0");
    s_swap_writes = 0;
    prog->swap_written = false;
    memset(s_pit, 0, sizeof s_pit);
    rt->w[MON_RT_RSEGM] = 0;
    s_place_calls = 0;
    memset(s_pit, 0, sizeof s_pit);
    memset(prog->overlay_area, 0, sizeof prog->overlay_area);
    /* nd-lang probe MONSO2 on lane 2: 323B (0, 0, 100B, 0, 0, 1), W 140000B := 222, then DS1D over
     * pages 60B-67B: W reads the DS1D word; page 54B and the code page keep the program's words;
     * then 323B 0 again: W reads 111, the value before the first call. */
    check(overlay_call(1, 0, 0, 0100, 0, 0) == MON_SUCCESS && s_swap_writes == 1 && prog->swap_written,
          "323B 0 with RSEGM 0: the swap copy is written (SPLRE WSEGX 071134B)");
    check(overlay_call(1, 0132, 060, 010, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132,
          "323B 132B over pages 60B-67B: done, RSEGM 132B (SPLRE 071512B)");
    check(s_place_calls == 1 && s_placed_segment == 0132 && s_placed_pages == 56, "DS1D's 56 pages put in memory once");
    check(pit_only(1, 060, 070, 0200),
          "only page table 1 entries 60B-67B: protect 060000B (SGSTA AND 073777B, REPT), DS1D page k at physical 200B+k (MONSO2)");
    /* A segment over another one: nd-lang probes MONSO5 and MONSO7 on lane 2
     * (docs/measurements/reentrant-segments-over-another-2026-12-09.md). DS1D over pages 60B-67B, 140000B := 222
     * (the program's own copy, WREENT); DSD over the same pages: 140000B reads DSD's own 135007B, the copy is gone;
     * DS1D again: DS1D's own 144151B; DSD over pages 40B-47B: page 60B reads the swap copy (111), page 40B DSD. */
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    s_place_calls = 0;
    memset(s_pit[1] + 060, 0, 010 * sizeof s_pit[1][0]);
    check(overlay_call(1, 0134, 060, 010, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0134,
          "323B DSD over DS1D's pages 60B-67B: done, RSEGM 134B (MONSO5 case 6)");
    check(s_place_calls == 1 && s_placed_segment == 0134 && pit_only(1, 060, 070, 0200) && s_page_backs == 0,
          "the area pages are DSD's own pages (the copy DS1D's page got is not kept); no page back from the swap copy");
    check(overlay_call(1, 0132, 060, 010, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132
              && s_placed_segment == 0132 && pit_only(1, 060, 070, 0200) && s_page_backs == 0,
          "DS1D over pages 60B-67B again: DS1D's own pages (MONSO5 case 8)");
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(1, 0134, 040, 010, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0134
              && s_placed_segment == 0134 && pit_only(1, 040, 050, 0200),
          "DSD over pages 40B-47B: those pages are DSD's (MONSO5 case 9)");
    check(s_page_backs == 010 && s_back[1][060] == 1 && s_back[1][067] == 1 && s_back[1][057] == 0
              && s_back[1][040] == 0 && s_swap_writes == 1,
          "pages 60B-67B, no longer in an area, get the swap copy back (MONSO5 case 9: 111); nothing written again");
    /* nd-lang probe MONSO9 on lane 2 (docs/measurements/core-round38-2026-12-17.md section 1): DSD over pages
     * 60B-77B, then DS1D (call pages 0-67B only) over the same area: pages 70B-77B, in the area but past DS1D's
     * last page, read the program's swap copy (111 written before the first 323B; 133002B as before any segment),
     * not DSD's words, and a write there was kept. Pages 60B-67B are DS1D's. */
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(1, 0134, 060, 020, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0134,
          "MONSO9 case 4: DSD over pages 60B-77B");
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    check(overlay_call(1, 0132, 060, 020, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132
              && s_pit[1][060] == (((uint32_t)060000u << 16) | (0200u + 060u))
              && s_pit[1][067] == (((uint32_t)060000u << 16) | (0200u + 067u)),
          "MONSO9 case 5: DS1D over pages 60B-77B: pages 60B-67B are DS1D's");
    check(s_page_backs == 010 && s_back[1][070] == 1 && s_back[1][077] == 1 && s_back[1][067] == 0
              && s_back[1][060] == 0,
          "MONSO9 case 5: pages 70B-77B, past DS1D's last page, get the swap copy back, not DSD's pages");
    check(overlay_call(1, 0132, 060, 010, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132,
          "DS1D over pages 60B-67B for the steps below");
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    check(overlay_call(1, 0, 0, 0100, 0101, 055) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0 && s_page_backs == 010
              && s_back[1][060] == 1 && s_back[1][067] == 1 && s_back[1][057] == 0 && s_swap_writes == 1,
          "323B 0 with RSEGM 132B: pages 60B-67B get the swap copy back, nothing written again (MONSO2 case 5)");
    /* NOTIS-DS-NO-D04 (sintranx MON-LOG): 323B 0 (0, 100B, 101B, 55B, flag 1), 132B over 0-67B, 0 */
    memset(s_pit, 0, sizeof s_pit);
    check(overlay_call(1, 0132, 0, 070, 0100, 0) == MON_SUCCESS && pit_only(1, 0, 070, 0200),
          "NOTIS-DS: DS1D over pages 0-67B");
    prog->swap_written = false;
    rt->w[MON_RT_RSEGM] = 0132;
    s_page_backs = 0;
    /* nd-lang probes MONSW case 4 and MONSX case 5 (docs/measurements/reentrant-subsystem-start-2026-12-09.md
     * section 7): back to 0 with no swap copy written, the area pages read words no one wrote: unwritten pages here */
    s_unwritten = 0;
    check(overlay_call(1, 0, 0, 0100, 0101, 055) == MON_SUCCESS && s_page_backs == 0 && s_unwritten == 070 &&
              s_pit[1][0] == UNW && s_pit[1][067] == UNW && s_pit[1][070] == 0u,
          "323B 0 back with no swap copy written: the area pages the program's own, from a swap area never written");
    rt->w[MON_RT_RSEGM] = 0;
    memset(s_pit, 0, sizeof s_pit);
    /* DSD (two banks): segment page k at the call's page k; page 100B on is page table 2 */
    check(overlay_call(1, 0134, 0, 0100, 0100, 056) == MON_SUCCESS, "323B 134B over both banks: done");
    check(s_pit[1][077] == (((uint32_t)060000u << 16) | (0200u + 077u))
              && s_pit[2][0] == (((uint32_t)060000u << 16) | (0200u + 0100u))
              && s_pit[2][055] == (((uint32_t)060000u << 16) | (0200u + 0155u)) && s_pit[2][056] == 0u,
          "DSD: call page p = LOGPA - 100B: page table 1 for p < 100B, page table 2 from 100B");
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
}

/* A write into a reentrant segment's page (mon_nd100_protect_violation; IIC02 MP-P2-2.NPL 072140B,
 * then WREENT). Lane 2, nd-lang probes MONSO3 and MONSO4: DS1D over pages 60B-67B, 140000B := 222
 * goes through and reads 222, 140001B still reads DS1D's 050077B, and the next program reads DS1D's
 * own 144151B at 140000B: the program got its own copy of the page. */
static unsigned s_copies, s_copy_pit, s_copy_page, s_copy_protect;
static int s_copy_fails;
static uint32_t fake_pit_read(void *cpu, unsigned pit, unsigned page)
{
    (void)cpu;
    return s_pit[pit & 15u][page & 63u];
}
static int fake_own_copy(void *cpu, unsigned pit, unsigned page, uint16_t protect, char *why, size_t why_max)
{
    (void)cpu;
    if (s_copy_fails) {
        snprintf(why, why_max, "no own page");
        return -1;
    }
    s_copies++;
    s_copy_pit = pit; s_copy_page = page; s_copy_protect = protect;
    s_pit[pit & 15u][page & 63u] = ((uint32_t)protect << 16) | (0100u + page);
    return 0;
}
static int violation(uint16_t pgs)
{
    MonContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.nd100_pit_read = fake_pit_read;
    ctx.nd100_page_own_copy = fake_own_copy;
    char why[200] = "";
    return mon_nd100_protect_violation(&ctx, pgs, why, sizeof why);
}

static void reentrant_write(void)
{
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    /* the program's own pages, as the :PROG loader enters them: WPM RPM FPM, ring 0 */
    for (unsigned k = 0; k < 64u; k++) {
        s_pit[1][k] = ((uint32_t)0160000u << 16) | k;
        s_pit[2][k] = ((uint32_t)0160000u << 16) | (0100u + k);
    }
    check(overlay_call(1, 0, 0, 0100, 0, 0) == MON_SUCCESS && overlay_call(1, 0132, 060, 010, 0100, 0) == MON_SUCCESS,
          "MONSO3: 323B 0, then DS1D over pages 60B-67B");
    s_copies = 0;
    s_copy_fails = 0;
    check(violation(0040000u | 0100u | 060u) == 1 && s_copies == 1 && s_copy_pit == 1 && s_copy_page == 060,
          "MONSO3: a write to 140000B (page table 1 page 60B, no WPM, DS1D's SGSTA has WPM): the program gets its own "
          "copy of the page (WREENT) and the instruction is done again");
    check(s_copy_protect == 0160000u, "the copy's entry: the REPT entry 060000B with WPM set again");
    check(violation(0040000u | 0100u | 060u) == 0 && s_copies == 1,
          "the copy has WPM: a violation there is not WREENT's (9ERR #31, ABOR)");
    check(violation(0100u | 061u) == 0 && s_copies == 1, "PGS bit 14 not set: not a permit violation (T NBIT 16)");
    check(violation(0040000u | 0100u | 057u) == 0 && s_copies == 1,
          "page 57B is the program's own page with WPM: not WREENT's");
    s_pit[2][0] = (uint32_t)060000u << 16;
    check(violation(0040000u | 0200u) == 0 && s_copies == 1,
          "page table 2 page 0 (LOGPA 200B) is past DS1D (LOGAD 100B + 70B pages): not WREENT's");
    check(violation(0040000u | 0300u | 061u) == 0 && s_copies == 1, "page table 3 is not the program's: not WREENT's");
    s_copy_fails = 1;
    check(violation(0040000u | 0100u | 061u) == -1 && s_copies == 1, "WREENT's case and the host cannot copy: -1");
    s_copy_fails = 0;
    rt->w[MON_RT_RSEGM] = 0;
    check(violation(0040000u | 0100u | 061u) == 0 && s_copies == 1, "no reentrant segment (SEGMC 0): not WREENT's");
    /* Lane 2, nd-lang probe MONSO8 (docs/measurements/reentrant-segments-over-another-2026-12-09.md section 4):
     * 323B 0, DS1D over pages 60B-67B, 140000B := 222 (the program's own copy of page 60B), then DSD over pages
     * 40B-47B: 140000B reads 222 and 140001B DS1D's 050077B - the copy is kept, not the swap copy (111); back to 0
     * (pages 40B-47B): 140000B still reads 222. Pages 61B-67B, never written, get the swap copy back. */
    for (unsigned k = 0; k < 64u; k++)
        s_pit[1][k] = ((uint32_t)0160000u << 16) | k;
    prog->swap_written = false;
    memset(prog->own_copy_of, 0, sizeof prog->own_copy_of); /* a new program, as mon_program_load clears it */
    check(overlay_call(1, 0, 0, 0100, 0, 0) == MON_SUCCESS && overlay_call(1, 0132, 060, 010, 0100, 0) == MON_SUCCESS
              && violation(0040000u | 0100u | 060u) == 1,
          "MONSO8: 323B 0, DS1D over pages 60B-67B, a write to 140000B: the program's own copy of page 60B");
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    check(overlay_call(1, 0134, 040, 010, 0100, 0) == MON_SUCCESS && s_back[1][060] == 0 && s_back[1][061] == 1
              && s_back[1][067] == 1 && s_page_backs == 7 && s_pit[1][060] == (((uint32_t)0160000u << 16) | 0160u),
          "MONSO8 case 9: DSD over pages 40B-47B: page 60B keeps the program's own copy (222, 050077B), pages "
          "61B-67B get the swap copy back");
    memset(s_back, 0, sizeof s_back);
    s_page_backs = 0;
    check(overlay_call(1, 0, 040, 010, 0100, 0) == MON_SUCCESS && s_back[1][060] == 0 && s_back[1][040] == 1
              && s_page_backs == 010 && s_pit[1][060] == (((uint32_t)0160000u << 16) | 0160u),
          "MONSO8 case A: back to 0: pages 40B-47B get the swap copy back, page 60B still the own copy (222)");
    rt->w[MON_RT_RSEGM] = 0;
    prog->swap_written = false;
    memset(s_pit, 0, sizeof s_pit);
}

/* 323B from a program started as a reentrant subsystem (DSD, segment 134B, 110 pages from LOGAD 100B), and the
 * same segment again over the same areas. Lane 2, nd-lang probes MONST and MONSU
 * (docs/measurements/reentrant-subsystem-start-2026-12-09.md section 6). */
static int subsystem_start(void)
{
    MonContext ctx;
    char why[300];
    memset(&ctx, 0, sizeof ctx);
    ctx.nd100_segment_in_memory = fake_in_memory;
    ctx.nd100_pit_write = fake_pit_write;
    memset(s_pit, 0, sizeof s_pit);
    memset(mon_program()->overlay_area, 0, sizeof mon_program()->overlay_area);
    mon_session_rt(mon_session())->w[MON_RT_RSEGM] = 0;
    return mon_nd100_reentrant_enter(&ctx, 0134u, why, sizeof why);
}

static void subsystem_overlay(void)
{
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    const uint32_t own0 = ((uint32_t)0160000u << 16) | 07u;  /* page 0: the program's own copy (WREENT) */
    const uint32_t seg0 = ((uint32_t)060000u << 16) | 0200u; /* page 0: the segment's own page */
    prog->swap_written = false;
    check(subsystem_start() == 0 && s_pit[1][0] == seg0 && s_pit[2][055] == (((uint32_t)060000u << 16) | 0355u),
          "NOTIS-DS started as subsystem: DSD's 110 pages entered");
    s_pit[1][0] = own0;
    check(overlay_call(1, 0134, 0, 0100, 0100, 056) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0134,
          "MONST case 3: its own segment over all its pages: P+1, RSEGM 134B");
    check(s_pit[1][0] == seg0, "MONST case 3: page 0, written before the call, is the segment's page again (111 -> 0)");
    s_pit[1][0] = own0;
    check(overlay_call(1, 0134, 0, 0100, 0100, 056) == MON_SUCCESS && s_pit[1][0] == own0,
          "MONST case 5: the same segment over the same areas again: page 0 keeps the copy written after (333)");
    /* nd-lang probe MONSQ case 4 (docs/measurements/reentrant-subsystem-other-segment-2026-12-11.md section 2), as a subsystem
     * and as a file: its own segment over pages 1-2 and 4, 222 written into page 2 (the program's own copy), then the
     * same segment over pages 2 and 4: page 2, in both areas, read the segment's word (the copy gone); page 1, leaving
     * the areas with no copy and no swap copy written, read a word no one wrote. */
    check(subsystem_start() == 0 && overlay_call(1, 0134, 1, 2, 4, 1) == MON_SUCCESS, "MONSQ case 2: (1, 2), (4, 1)");
    s_pit[1][2] = ((uint32_t)0160000u << 16) | 02u;
    prog->own_copy_of[2] = 0134u;
    check(overlay_call(1, 0134, 2, 1, 4, 1) == MON_SUCCESS && s_pit[1][2] == (((uint32_t)060000u << 16) | 0202u) &&
              s_pit[1][1] == UNW && s_pit[1][4] == (((uint32_t)060000u << 16) | 0204u) && rt->w[MON_RT_RSEGM] == 0134,
          "MONSQ case 4: the same segment over (2, 1), (4, 1): page 2 in both, the own copy dropped for the segment's "
          "page; page 1 unwritten");
    prog->own_copy_of[2] = 0;
    check(subsystem_start() == 0, "started again");
    for (unsigned k = 0; k < 64u; k++)
        s_pit[1][k] = ((uint32_t)0160000u << 16) | k;
    for (unsigned k = 0; k < 056u; k++)
        s_pit[2][k] = ((uint32_t)0160000u << 16) | (0100u + k);
    check(overlay_call(1, 0134, 1, 1, 0, 0) == MON_SUCCESS && s_pit[1][0] == (((uint32_t)0160000u << 16) | 0u) &&
              s_pit[1][1] == (((uint32_t)060000u << 16) | 0201u),
          "MONSU: its own segment over page 1 only: page 0, the program's own copy, kept; page 1 the segment's");
    /* nd-lang probe MONSV case 2 (docs/measurements/reentrant-subsystem-start-2026-12-09.md section 7): a segment page
     * outside the areas that the program has not written read words no one wrote after the call: the page is given
     * back to the program from a swap copy that was never written: its own page, the words of a swap area never
     * written (nd100_page_unwritten; the page is usable, MONSV case 3). */
    check(subsystem_start() == 0 && overlay_call(1, 0134, 0, 0100, 0101, 055) == MON_SUCCESS && s_pit[2][0] == UNW &&
              s_pit[2][1] == (((uint32_t)060000u << 16) | 0301u),
          "the products' call (0, 100B), (101B, 55B): page 100B, still the segment's and not written, unwritten");
    /* nd-lang probe MONSZ case 2 (docs/measurements/reentrant-subsystem-other-segment-2026-12-11.md section 1): the subsystem's first 323B names DS1D (2, 2), (100B, 0): the area pages
     * read DS1D's words (the 333 written into page 3 gone), a page of its own segment outside the areas that it had
     * written kept its copy (page 1: 444), one it had not written read a word no one wrote (page 4: 050055B). */
    check(subsystem_start() == 0, "MONSZ: started as subsystem 134B");
    s_pit[1][1] = ((uint32_t)0160000u << 16) | 07u;
    s_pit[1][3] = ((uint32_t)0160000u << 16) | 010u;
    check(overlay_call(1, 0132, 2, 2, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132 &&
              s_pit[1][2] == (((uint32_t)060000u << 16) | 0202u) && s_pit[1][3] == (((uint32_t)060000u << 16) | 0203u) &&
              s_pit[1][1] == (((uint32_t)0160000u << 16) | 07u) && s_pit[1][4] == UNW,
          "MONSZ case 2: another segment in the first call: its area pages DS1D's, page 1 keeps the own copy, page 4 "
          "from a swap area never written");
    /* MONST as a subsystem: area pages past its one-page segment read 0 before the call and words no one wrote
     * after it (section 6): a page from a swap copy never written. */
    check(subsystem_start() == 0 && overlay_call(1, 0134, 0, 0100, 0100, 060) == MON_SUCCESS && s_pit[2][057] == UNW,
          "an area page past the segment's 110 pages: unwritten (lane 2 read words no one wrote)");
    rt->w[MON_RT_RSEGM] = 0;
    prog->subsystem_segment = 0;
    prog->subsystem_whole = false;
    prog->swap_written = false;
    memset(prog->overlay_area, 0, sizeof prog->overlay_area);
    memset(s_pit, 0, sizeof s_pit);
}

/* 323B from a program started as a reentrant subsystem when pages go back to the program and no swap copy was ever
 * written: lane 2, nd-lang five-page probes MONSV, MONSW and MONSX, each run as a subsystem and as a file
 * (docs/measurements/reentrant-subsystem-start-2026-12-09.md section 7). Such a page read words no one in the run
 * wrote (011546B, 044602B, 172761B, 050055B) and was usable; here its entry goes back to the program's own page
 * with the words of a swap area never written (nd100_page_unwritten, UNW). A page the program has its own copy of (WPM) keeps it when it leaves the areas; a
 * page that comes into new areas gets the segment's page, its own copy dropped. */
static void subsystem_swap_unwritten(void)
{
    MonRtDescription *rt = mon_session_rt(mon_session());
    MonProgram *prog = mon_program();
    const uint32_t P = (uint32_t)0160000u << 16;  /* the program's own copy of a page (WREENT) */
    const uint32_t S = (uint32_t)060000u << 16;   /* a segment's page: DSD or DS1D page k at 200B+k */
    const unsigned backs = s_page_backs, swaps = s_swap_writes;
    prog->swap_written = false;
    /* MONSV: Q in page 0 and 333 in page 3 written first */
    check(subsystem_start() == 0, "MONSV started as subsystem");
    s_pit[1][0] = P | 0u;
    s_pit[1][3] = P | 3u;
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS && s_pit[1][1] == (S | 0201u) && s_pit[1][4] == (S | 0204u),
          "MONSV case 2: its own segment over pages 1 and 4: P+1, the segment's words there");
    check(s_pit[1][0] == (P | 0u) && s_pit[1][3] == (P | 3u),
          "MONSV case 2: pages 0 and 3, written, keep their copies");
    check(s_pit[1][2] == UNW && s_pit[1][5] == UNW && s_pit[2][055] == UNW,
          "MONSV case 2: segment pages outside the areas, not written (page 2 read 044602B): unwritten");
    s_pit[1][2] = P | 2u;  /* case 3: 222 written into page 2 */
    check(overlay_call(1, 0134, 2, 1, 4, 1) == MON_SUCCESS && s_pit[1][1] == UNW && s_pit[1][2] == (S | 0202u) &&
              s_pit[1][4] == (S | 0204u) && s_pit[1][3] == (P | 3u),
          "MONSV case 4: the same segment over pages 2 and 4: page 1 unwritten (011546B), page 2 the segment's "
          "(222 gone, 051002B)");
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS && s_pit[1][1] == (S | 0201u) && s_pit[1][2] == UNW,
          "MONSV case 5: over pages 1 and 4 again: page 1 the segment's, page 2 unwritten (044602B)");
    /* MONSW: back to 0 with no swap copy written */
    check(subsystem_start() == 0, "MONSW started as subsystem");
    s_pit[1][0] = P | 0u;
    s_pit[1][3] = P | 3u;
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS, "MONSW case 2");
    s_pit[1][1] = P | 1u;  /* case 3: 111 written into page 1 */
    check(overlay_call(1, 0, 1, 1, 4, 1) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0u && s_pit[1][1] == (P | 1u) &&
              s_pit[1][4] == UNW && s_page_backs == backs && s_swap_writes == swaps,
          "MONSW case 4: back to 0, no swap copy written: page 1 keeps 111, page 4 unwritten (050055B)");
    s_pit[1][4] = P | 4u;  /* case 5: 555 written into page 4 (a page fault here: not measured in the shells) */
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS && s_pit[1][1] == (S | 0201u) && s_pit[1][4] == (S | 0204u),
          "MONSW case 6: its segment again: pages 1 and 4 the segment's (111 and 555 gone)");
    /* MONSX: another segment (DS1D, 132B) over pages 2 and 3 after its own */
    check(subsystem_start() == 0, "MONSX started as subsystem");
    s_pit[1][0] = P | 0u;
    s_pit[1][3] = P | 3u;
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS, "MONSX case 2");
    s_pit[1][1] = P | 1u;
    check(overlay_call(1, 0132, 2, 2, 0100, 0) == MON_SUCCESS && rt->w[MON_RT_RSEGM] == 0132u &&
              s_pit[1][2] == (S | 0202u) && s_pit[1][3] == (S | 0203u) && s_pit[1][1] == (P | 1u) && s_pit[1][4] == UNW,
          "MONSX case 4: DS1D over pages 2 and 3: DS1D's words there (333 gone), page 1 keeps 111, "
          "page 4 unwritten");
    check(overlay_call(1, 0, 2, 2, 0100, 0) == MON_SUCCESS && s_pit[1][2] == UNW && s_pit[1][3] == UNW &&
              s_pit[1][1] == (P | 1u),
          "MONSX case 5: back to 0: pages 2 and 3 unwritten (044602B, 172761B), page 1 keeps 111");
    /* MONSY (nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md section 8): its own segment back after
     * another one, FILE-RESTORE-A's order (FIRMAI, FIRSUB, FIRMAI with clear flag 0). As subsystem and as file, 111
     * written into page 1 under its own segment still read 111 after DS1D over pages 2-3 and its own segment again. */
    check(subsystem_start() == 0, "MONSY started as subsystem");
    s_pit[1][0] = P | 0u;
    s_pit[1][3] = P | 3u;
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS, "MONSY case 2");
    check(violation(040101u) == 1 && s_pit[1][1] == (((uint32_t)0160000u << 16) | 0101u),
          "MONSY case 3: 111 written into page 1: the program's own copy of the segment's page");
    check(overlay_call(1, 0132, 2, 2, 0100, 0) == MON_SUCCESS && s_pit[1][1] == (((uint32_t)0160000u << 16) | 0101u) &&
              s_pit[1][4] == UNW,
          "MONSY case 4: DS1D over pages 2 and 3: page 1 keeps 111, page 4 unwritten (050055B)");
    check(overlay_call(1, 0134, 1, 1, 4, 1) == MON_SUCCESS && s_pit[1][1] == (((uint32_t)0160000u << 16) | 0101u) &&
              s_pit[1][4] == (S | 0204u) && s_pit[1][2] == UNW && s_pit[1][3] == UNW,
          "MONSY case 5: its own segment again: page 1 keeps 111, page 4 the segment's 051004B, pages 2 and 3 "
          "unwritten (044602B, 172761B)");
    /* NOTIS-BG (BUGS M139; nd-lang docs/measurements/notis-bg-start-lane2-2026-12-14.md): its first 323B is its own
     * segment over (0, 77B) and (110B, 60B), clear flag 1; it then reads a file into 002000B (call page 101B, in
     * neither area). SINTRAN III L drew its menu; the page must be usable. */
    check(subsystem_start() == 0, "NOTIS-BG started as subsystem");
    check(overlay_call(1, 0134, 0, 077, 0110, 060) == MON_SUCCESS && s_pit[2][1] == UNW && s_pit[2][0] == UNW &&
              s_pit[2][010] == (S | 0310u) && s_pit[2][056] == UNW && s_pit[1][076] == (S | 0276u),
          "NOTIS-BG's first 323B: page 101B (002000B) the program's own, usable, from a swap area never written; "
          "area pages past the segment's 110 pages the same");
    check(subsystem_start() == 0 && overlay_call(2, 0134, 0, 077, 0110, 060) == MON_ERROR,
          "a host with no nd100_page_unwritten: 323B stops by name, no page made up");
    rt->w[MON_RT_RSEGM] = 0;
    prog->subsystem_segment = 0;
    prog->subsystem_whole = false;
    memset(prog->overlay_area, 0, sizeof prog->overlay_area);
    memset(s_pit, 0, sizeof s_pit);
}

/* DUMP-PROGRAM-REENTRANT with two parameters, no segment name, as TCP-IP-LO-D02:MODE types it for TELNET-CLIEN-D
 * (lane 2, nd-lang tools/image/lane2-commands/DP2.cmds, test-system-layout-2026-12-13.md round 25): nothing printed;
 * LIST-REENTRANT listed TELNET-CLIEN-D with the :PROG's start and restart (6310B 6310B) on a new segment (132B);
 * SVTWO from (SYSTEM)PMONSV was listed on 133B, and its 322B of the name SVG found no segment (the segment has no
 * name). */
static void dump_program_no_segment_name(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    prog_file("SYSTEM/TWOPAR.PROG", 0, 0177777, 0, 0x5151, 0);
    told("DUMP-PROGRAM-REENTRANT TWOPAR (SYSTEM)TWOPAR", NULL, NULL, "");
    {
        const MonReentrant* r = NULL;
        for (size_t i = 0; mon_reentrant_at(i); i++)
            if (strcmp(mon_reentrant_at(i)->name, "TWOPAR") == 0) r = mon_reentrant_at(i);
        check(r != NULL, "DUMP-PROGRAM-REENTRANT with no segment name: TWOPAR in the list");
        const MonSegment* sg = NULL;
        uint16_t* w = NULL;
        check(r && mon_segment_pages(r->segment, &w, &sg, NULL, 0) == 0 && sg->name[0] == '\0',
              "its segment is there and has no name");
        free(w);
    }
}

/* An ambiguous and a missing :PROG at the @ prompt (lane 2, the NOTIS lane's run nwp9, as SYSTEM, nd-lang
 * docs/measurements/notis-lane-2026-12-23.md): DUMP-PROGRAM-REENTRANT NTEST-X (NOTIS)NOTIS-D and LOAD-REENTRANT-SEGMENT
 * (NOTIS)NOTIS-D NTSEGX printed an empty line, AMBIGUOUS FILE NAME, an empty line, then @; DUMP-PROGRAM-REENTRANT
 * NTEST-Y (NOTIS)NOSUCHPROG the same with NO SUCH FILE NAME. No segment and no subsystem were made. */
static void reentrant_ambiguous_and_missing_file(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    prog_file("SYSTEM/AMBQ-ONE.PROG", 0, 0177777, 0, 0x5151, 0);
    prog_file("SYSTEM/AMBQ-TWO.PROG", 0, 0177777, 0, 0x5151, 0);
    told("DUMP-PROGRAM-REENTRANT NTEST-X (SYSTEM)AMBQ", NULL, NULL, NL "AMBIGUOUS FILE NAME" NL NL);
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)AMBQ NTSEGX", NULL, NULL, NL "AMBIGUOUS FILE NAME" NL NL);
    check(mon_segment_number("NTSEGX", 6) == -1, "AMBIGUOUS FILE NAME: no segment NTSEGX");
    told("DUMP-PROGRAM-REENTRANT NTEST-Y (SYSTEM)NOSUCHPROG", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    /* In a MODE job (lane 2, MON lane low, WSL ~/mlow-m210, as SYSTEM, MODE (SYSTEM)AMBQJ:MODE,,): the same CR LF,
     * AMBIGUOUS FILE NAME, CR LF CR LF, and the job went on with its next line (LIST-REENTRANT, then DATCL). */
    file_with("SYSTEM/AMBJ.MODE", "@DUMP-PROGRAM-REENTRANT NTEST-Z (SYSTEM)AMBQ\r@CC AMBJ END\r");
    job("MODE AMBJ,\"OAMBJ\"", "");
    holds("SYSTEM/OAMBJ.SYMB", NL "@DUMP-PROGRAM-REENTRANT NTEST-Z (SYSTEM)AMBQ\r" NL NL "AMBIGUOUS FILE NAME" NL NL
                               "@CC AMBJ END\r" NL NL NL);
    bool listed = false;
    for (size_t i = 0; mon_reentrant_at(i); i++)
        if (strncmp(mon_reentrant_at(i)->name, "NTEST-", 6) == 0) listed = true;
    check(!listed, "no subsystem NTEST-X or NTEST-Y in the list");
}

/* Named reentrant segments, as SINTRAN III VSX/500 L did them on lane 2 (nd-lang
 * docs/measurements/reentrant-segments-2026-12-04.md): as SYSTEM, LOAD-REENTRANT-SEGMENT
 * (SYSTEM)DS-SEG1-D04 DS1D and DS2D, then DUMP-PROGRAM-REENTRANT NOTIS-DS
 * (SYSTEM)NOTIS-DS-NO-D04 DSD printed nothing; the segments were 132B, 133B and 134B (the lowest
 * free numbers from 132B on that pack); LIST-REENTRANT then listed NOTIS-DS with start 0B, restart
 * 1B, segment 134B; the names were there after a new start (probe MONSG3). */
/* CLEAR-REENTRANT-SEGMENT as SYSTEM (lane 2, nd-lang lane2-commands/CRS1.cmds): LOAD-REENTRANT-SEGMENT
 * (SYSTEM)DS-SEG1-D04 M2C1 took 132B; CLEAR-REENTRANT-SEGMENT M2C1 printed nothing, LIST-FREE-SEGMENTS listed 132B
 * free again and LIST-REENTRANT was as before; the same name again, a name no segment has (ZZNOSEG) and the short
 * CLEAR-REENTRANT M2: CR LF ILLEGAL SEGMENT NAME CR LF CR LF; the number 3777, which no segment had: CR LF NO SUCH
 * REENTRANT SEGMENT CR LF. NOTIS-ID's load file types CLEAR-REENTRANT IDSW2B and ID2B. */
static void clear_reentrant_segment(void)
{
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 M2C1", NULL, NULL, "");
    const int n = mon_segment_number("M2C1", 4);
    check(n >= 0, "M2C1 made");
    told("CLEAR-REENTRANT-SEGMENT M2C1", NULL, NULL, "");
    check(mon_segment_number("M2C1", 4) == -1 && mon_segment_by_number((unsigned)n) == NULL,
          "CLEAR-REENTRANT-SEGMENT M2C1: the name gone and the number free again");
    told("CLEAR-REENTRANT-SEGMENT M2C1", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    told("CLEAR-REENTRANT-SEGMENT ZZNOSEG", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    told("CLEAR-REENTRANT M2", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    told("CLEAR-REENTRANT-SEGMENT 3777", NULL, NULL, NL "NO SUCH REENTRANT SEGMENT" NL);
    stops("CLEAR-REENTRANT-SEGMENT DSD", NULL); /* a subsystem on it (NOTIS-DS): not measured */
    stops("CLEAR-REENTRANT-SEGMENT 134", NULL); /* the number of a segment there: not measured */
    stops("CLEAR-REENTRANT-SEGMENT", NULL);     /* no parameter: not measured */
}

static void segments(void)
{
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    /* the command class (BUGS.md M61): a SYSTEM command for another user */
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 DS1D", NULL, NULL, NL "PROTECTED COMMAND" NL NL);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    prog_file("SYSTEM/DS-SEG1-D04.PROG", 0156013, 0177777, 0, 0x1111, 0);
    prog_file("SYSTEM/DS-SEG2-D04.PROG", 0123265, 0177777, 0, 0x2222, 0);
    prog_file("SYSTEM/NOTIS-DS-NO-D04.PROG", 0177300, 02000, 0133661, 0x3333, 0x4444);
    check(mon_segment_number("DS1D", 4) == -1, "no DS1D before the command");
    told("LIST-REENTRANT", NULL, NULL, "           START RESTART SEGMENT   NAME" NL);
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 DS1D", NULL, NULL, "");
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG2-D04 DS2D", NULL, NULL, "");
    told("DUMP-PROGRAM-REENTRANT NOTIS-DS (SYSTEM)NOTIS-DS-NO-D04 DSD", NULL, NULL, "");
    check(mon_segment_number("DS1D", 4) == 0132, "DS1D is segment 132B");
    check(mon_segment_number("DS2D", 4) == 0133, "DS2D is segment 133B");
    check(mon_segment_number("DSD", 3) == 0134, "DSD is segment 134B");
    segment_pages();
    short_bank1_segments();
    check(mon_segment_number("ds1d", 4) == -1, "'ds1d' in small letters: no segment (MONSG3 case 4)");
    check(mon_segment_number("DS1D ", 5) == -1, "a blank after the name: no segment (MONSG2 case 4)");
    told("LIST-REENTRANT", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL);
    /* With a name (MON lane low boot 4, lane 2, SYSTEM, ~/mlow-b4/run transcript lines 447-461): BACKUP-SYSTEM and
     * the start BACKUP gave the heading and BACKUP-SYSTEM-I's line only; ZZNOSUB, a name no subsystem has, printed
     * nothing of its own (the empty line before @ is the prompt's). */
    told("LIST-REENTRANT NOTIS-DS", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL);
    told("LIST-REENTRANT NOTIS", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL);
    told("LIST-REENTRANT ZZNOSUB", NULL, NULL, "");
    /* ND-500 standard domains (MON lane low boots 17 and 22, FORTRAN500 pack, SYSTEM): LIST-REENTRANT LINKAGE-LOADER and
     * LIST-REENTRANT LINK gave the heading and "        ND-500 STANDARD DOMAIN:    LINKAGE-LOADER"; with no name the
     * domains came mixed with the subsystems in the table's order, which is not kept here, so that stops by name. */
    list_reentrant_domains();
    copy_file_to_terminal();
    indexed_pages_kept();
    mon_segments_forget();
    check(mon_segment_number("DSD", 3) == 0134, "after a new start DSD is still segment 134B (SEGMENTS.JSON)");
    told("LIST-REENTRANT", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL);
    /* As SYSTEM at @ (MON lane low boot 189, lane 2, base8, ~/mlow-keep/b189-session.log): a segment name a segment has,
     * a :PROG that is not there, a segment name of 17 characters. */
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 DS1D", NULL, NULL,
         NL "SEGMENT NAME ALREADY DEFINED" NL NL "ERROR DETECTED BY RT-LOADER IN BUILDING SEGMENT" NL);
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)NO-SUCH-PROG XX1", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 ABCDEFGHIJKLMNOPQ", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    check(mon_segment_number("XX1", 3) == -1, "no segment XX1 after NO SUCH FILE NAME");
    /* The questions (MON lane low boot 209, lane 2, base8, as SYSTEM at @, ~/mlow-keep/b209-session.log): the file and
     * no segment name asked "SEGMENT NAME: ", the answer LRSI made the segment and printed nothing more; the bare
     * command asked "FILE NAME:" (no blank after the colon), then "SEGMENT NAME: ", and LRSJ was made the same way. */
    told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04", "LRSI", NULL, "SEGMENT NAME: LRSI" NL);
    check(mon_segment_number("LRSI", 4) > 0, "LRSI made after the SEGMENT NAME question");
    told("LOAD-REENTRANT-SEGMENT", "(SYSTEM)DS-SEG1-D04", "LRSJ", "FILE NAME:(SYSTEM)DS-SEG1-D04" NL "SEGMENT NAME: LRSJ" NL);
    check(mon_segment_number("LRSJ", 4) > 0, "LRSJ made after both questions");
    stops("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 LRSF X", NULL); /* a third parameter: what it does is not known */
    segment_pages();   /* the pages are there after a new start (SEGMENTS/<n>.SEG) */
    segment_overlay();
    segment_overlay_escape();
    segment_overlay_order();
    set_permanent_open_stops();
    create_file_few_args_stops();
    reentrant_write();
    subsystem_overlay();
    subsystem_swap_unwritten();
    /* a first load after a start: the buffer words no load has set are 0 (lane 2, WPPRMM and WPNOM first after the
     * boot: nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md section 4) */
    mon_segments_forget();
    /* the install opens its :PROG once: open count 1 up and a last-read date (lane 2, nd-lang
     * docs/measurements/domain-load-object-entry-2026-12-09.md: LOAD-REENTRANT-SEGMENT (SYSTEM)PRSB,XRSBG took
     * PRSB:PROG from 0 to 1 time, DUMP-PROGRAM-REENTRANT XRSA (SYSTEM)PRSA XRSAG PRSA:PROG from 0 to 1; starting
     * XRSA then left PRSA:PROG as it was) */
    {
        MonFileInfo fi;
        char why[300];
        uint32_t before = 0u;
        const int ok = mon_file_info("SYSTEM", "DS-SEG2-D04:PROG", &fi, why, sizeof why) == 0 &&
                       fi.times_opened.state == MON_FACT_KNOWN;
        before = fi.times_opened.value;
        told("LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG2-D04 DS2X", NULL, NULL, "");
        check(ok && mon_file_info("SYSTEM", "DS-SEG2-D04:PROG", &fi, why, sizeof why) == 0 &&
                  fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == before + 1u &&
                  fi.last_read.state == MON_FACT_KNOWN,
              "LOAD-REENTRANT-SEGMENT: its :PROG opened 1 time more, a last-read date");
    }
    {
        uint16_t* w = NULL;
        const MonSegment* sg = NULL;
        const int n = mon_segment_number("DS2X", 4);
        int ok = n >= 0 && mon_segment_pages((unsigned)n, &w, &sg, NULL, 0) == 0 && sg->pages == 052u;
        for (unsigned k = 0123266u; ok && k < 0124000u; k++) ok = w[k] == 0u;
        check(ok, "a first load after a start: the words after the bank to its page end are 0");
        free(w);
    }
    /* DUMP-PROGRAM-REENTRANT takes START and RESTART from the :PROG header (lane 2, nd-lang
     * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5: REGSUB from PREGSA, header 0B 0B,
     * listed 0B 0B) */
    s_prog_restart = 0u;
    prog_file("SYSTEM/PREGSA.PROG", 0130, 0177777, 0, 0x5555, 0);
    s_prog_restart = 1u;
    told("DUMP-PROGRAM-REENTRANT REGSUB (SYSTEM)PREGSA REGSG", NULL, NULL, "");
    {
        MonFileInfo fi;
        char why[300];
        check(mon_file_info("SYSTEM", "PREGSA:PROG", &fi, why, sizeof why) == 0 &&
                  fi.times_opened.state == MON_FACT_KNOWN && fi.times_opened.value == 1u &&
                  fi.last_read.state == MON_FACT_KNOWN,
              "DUMP-PROGRAM-REENTRANT: its :PROG opened 1 time, a last-read date");
    }
    {
        const MonReentrant* r = NULL;
        for (size_t i = 0; mon_reentrant_at(i) != NULL; i++)
            if (strcmp(mon_reentrant_at(i)->name, "REGSUB") == 0) r = mon_reentrant_at(i);
        check(r != NULL && r->start == 0u && r->restart == 0u, "REGSUB: START 0B and RESTART 0B from PREGSA's header");
        r = mon_reentrant_at(0);
        check(r != NULL && strcmp(r->name, "NOTIS-DS") == 0 && r->start == 0u && r->restart == 1u,
              "NOTIS-DS: START 0B and RESTART 1B from its header");
    }
    clear_reentrant_segment();
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

/* A file of another user, typed by SYSTEM, and DEFINE-REENTRANT-PROGRAM (lane 2, nd-lang
 * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, runs S99A and S99B):
 * DUMP-PROGRAM-REENTRANT CONNECT-TO (UTILITY)COS-CONN-TO-E:PROG CCT printed nothing and listed CONNECT-TO with the
 * header's START and RESTART; the same from a file of UTILITY with no public or friend access gave NOT READ ACCESS and
 * made no segment; DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT printed nothing and listed LIST-SYSTEMS 2B 3B on
 * CCT's segment; a name in the list: NAME ALREADY USED ON REENTRANT SUBSYSTEM; a segment name not there: ILLEGAL
 * SEGMENT NAME; commas as separators the same as blanks. DELETE-REENTRANT LIST-SYSTEMS then took both names and the
 * segment name CCT off. */
static void write_text(const char *host, const char *text)
{
    char path[256];
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "wb");
    if (f == NULL) exit(2);
    (void)fputs(text, f);
    (void)fclose(f);
}

static void list_reentrant_domains(void)
{
    write_text("SINTRANX/STANDARD-DOMAINS.json",
               "{\"domains\": [{\"name\": \"LINKAGE-LOADER\", \"file\": \"(DOMAIN-USER)LINKAGE-LOAD-H02\", "
               "\"p\": 0, \"tha\": 0}]}");
    told("LIST-REENTRANT LINKAGE-LOADER", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "        ND-500 STANDARD DOMAIN:    LINKAGE-LOADER" NL);
    told("LIST-REENTRANT LINK", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "        ND-500 STANDARD DOMAIN:    LINKAGE-LOADER" NL);
    told("LIST-REENTRANT NOTIS-DS", NULL, NULL,
         "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL);
    told("LIST-REENTRANT ZZNOSUB", NULL, NULL, "");
    stops("LIST-REENTRANT", NULL);
    char path[600];
    snprintf(path, sizeof path, "%s/SINTRANX/STANDARD-DOMAINS.json", s_root);
    check(remove(path) == 0, "the standard domains file is gone again");
}

static void reentrant_other_user(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    s_prog_restart = 05314u;
    prog_file("UTILITY/CTPUB-E02.PROG", 0177, 0177777, 0, 0x6666, 0);
    prog_file("UTILITY/CTPRIV.PROG", 0177, 0177777, 0, 0x7777, 0);
    s_prog_restart = 1u;
    /* public R, friend R, own RWACD; and own RWACD only */
    write_text("UTILITY/CTPUB-E02.PROG.xat", "{\"rights\": 1087, \"rights.owner\": \"UTILITY\"}");
    write_text("UTILITY/CTPRIV.PROG.xat", "{\"rights\": 31, \"rights.owner\": \"UTILITY\"}");
    told("DUMP-PROGRAM-REENTRANT CTPRIV (UTILITY)CTPRIV:PROG CTP", NULL, NULL, NL "NOT READ ACCESS" NL NL);
    check(mon_segment_number("CTP", 3) == -1, "NOT READ ACCESS: no segment CTP");
    told("DUMP-PROGRAM-REENTRANT CONNECT-TO (UTILITY)CTPUB-E:PROG CCT", NULL, NULL, "");
    const int cct = mon_segment_number("CCT", 3);
    const MonReentrant *ct = NULL, *ls = NULL;
    for (size_t i = 0; mon_reentrant_at(i) != NULL; i++)
        if (strcmp(mon_reentrant_at(i)->name, "CONNECT-TO") == 0) ct = mon_reentrant_at(i);
    check(cct >= 0 && ct != NULL && ct->segment == (unsigned)cct && ct->restart == 05314u,
          "DUMP-PROGRAM-REENTRANT of a file of UTILITY that SYSTEM may read: CONNECT-TO on CCT");
    told("DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT", NULL, NULL, "");
    for (size_t i = 0; mon_reentrant_at(i) != NULL; i++)
        if (strcmp(mon_reentrant_at(i)->name, "LIST-SYSTEMS") == 0) ls = mon_reentrant_at(i);
    check(ls != NULL && ls->start == 2u && ls->restart == 3u && ls->segment == (unsigned)cct,
          "DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT: start 2B, restart 3B, CCT's segment");
    /* A name more than one subsystem fits (MON lane low boot 524, lane 2, row MLB-LREA1, a copy of the NOTIS pack
     * wp1w-ds, SYSTEM, ~/mlow-keep/b524-transcript.txt): every subsystem the name fits is listed under the one heading,
     * in the table's order, and a name that is ALL of one subsystem's name lists the others it abbreviates as well
     * (UE-ME-C listed UE-MENU-C and UE-ME-C; U-M the same two; UE- six; NOTIS three). Here: NOTIS is all of the
     * subsystem NOTIS and the start of NOTIS-DS; C-T fits CONNECT-TO part by part, and no other. */
    told("DEFINE-REENTRANT-PROGRAM NOTIS 2 3 CCT", NULL, NULL, "");
    {
        char want[400];
        (void)snprintf(want, sizeof want,
                       "           START RESTART SEGMENT   NAME" NL "              0B      1B    134B   NOTIS-DS" NL
                       "              2B      3B%7oB   NOTIS" NL, (unsigned)cct);
        told("LIST-REENTRANT NOTIS", NULL, NULL, want);
        (void)snprintf(want, sizeof want,
                       "           START RESTART SEGMENT   NAME" NL "              0B%7oB%7oB   CONNECT-TO" NL,
                       05314u, (unsigned)cct);
        told("LIST-REENTRANT C-T", NULL, NULL, want);
    }
    told("DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT", NULL, NULL, "NAME ALREADY USED ON REENTRANT SUBSYSTEM" NL);
    told("DUMP-PROGRAM-REENTRANT CONNECT-TO (UTILITY)CTPUB-E:PROG CCU", NULL, NULL,
         "NAME ALREADY USED ON REENTRANT SUBSYSTEM" NL);
    check(mon_segment_number("CCU", 3) == -1, "a name in the list: no segment CCU");
    told("DEFINE-REENTRANT-PROGRAM DRPX 2 3 NOSUCHS", NULL, NULL, NL "ILLEGAL SEGMENT NAME" NL NL);
    stops("DEFINE-REENTRANT-PROGRAM DRPZ", NULL);   /* asks START ADDRESS (OCT): on lane 2; the rest not measured */
    told("DELETE-REENTRANT LIST-SYSTEMS", NULL, NULL, "");
    ct = ls = NULL;
    for (size_t i = 0; mon_reentrant_at(i) != NULL; i++) {
        if (strcmp(mon_reentrant_at(i)->name, "CONNECT-TO") == 0) ct = mon_reentrant_at(i);
        if (strcmp(mon_reentrant_at(i)->name, "LIST-SYSTEMS") == 0) ls = mon_reentrant_at(i);
    }
    check(ct == NULL && ls == NULL && mon_segment_number("CCT", 3) == -1,
          "DELETE-REENTRANT LIST-SYSTEMS: both names and the segment name CCT gone");
    told("DELETE-REENTRANT CONNECT-TO", NULL, NULL, "NO SUCH NAME" NL);
    told("DUMP-PROGRAM-REENTRANT CONNECT-TO (UTILITY)CTPUB-E:PROG CCT", NULL, NULL, "");
    check(mon_segment_number("CCT", 3) == cct, "CCT made again: the same segment number");
    told("DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS,2,3,CCT", NULL, NULL, "");
    told("DELETE-REENTRANT LIST-SYSTEMS", NULL, NULL, "");
    check(mon_segment_number("CCT", 3) == -1, "taken off again");
}

/* A :BPUN as S3CP and the RT LOADER read it: a preamble ending 125001B and the start, '!', address, count, the words,
 * their sum and an action word 0 (the probes of nd-lang tools/image/nd100-probes/make-dump-reentrant-bpun.py). */
static void bpun_block(const char *host, uint16_t address, const uint16_t *w, unsigned n)
{
    char path[256];
    uint16_t sum = 0;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "wb");
    if (f == NULL) exit(2);
    (void)fprintf(f, NL "001000/" NL "000000" NL "125001" NL "%06o" NL "001000!", (unsigned)address);
    const uint16_t head[2] = {address, (uint16_t)n};
    for (int i = 0; i < 2; i++)
    {
        (void)fputc(head[i] >> 8, f);
        (void)fputc(head[i] & 0377, f);
    }
    for (unsigned i = 0; i < n; i++)
    {
        (void)fputc(w[i] >> 8, f);
        (void)fputc(w[i] & 0377, f);
        sum = (uint16_t)(sum + w[i]);
    }
    const uint16_t tail[2] = {sum, 0u};
    for (int i = 0; i < 2; i++)
    {
        (void)fputc(tail[i] >> 8, f);
        (void)fputc(tail[i] & 0377, f);
    }
    (void)fclose(f);
}

static const MonReentrant *subsystem(const char *name)
{
    for (size_t i = 0; mon_reentrant_at(i) != NULL; i++)
        if (strcmp(mon_reentrant_at(i)->name, name) == 0) return mon_reentrant_at(i);
    return NULL;
}

/* DUMP-REENTRANT from a :BPUN, lane 2 runs DRB, NTS and SHB (nd-lang docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md):
 * the pages from the block's first page to its last (LOGAD 100B + that page), the block through the loader's buffer
 * from word (address AND 1777B), so the rest of the page is what the load before left; no segment name typed: none;
 * start and restart as typed, -1 kept as 177777B. */
static void dump_reentrant_bpun(void)
{
    uint16_t dra[10], drh[3], drc[16], *w = NULL;
    const MonSegment *s = NULL;
    char why[200];
    int ok;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    for (unsigned i = 0; i < 10u; i++) dra[i] = (uint16_t)(0111000u + i);
    for (unsigned i = 0; i < 3u; i++) drh[i] = (uint16_t)(0122000u + i);
    for (unsigned i = 0; i < 16u; i++) drc[i] = (uint16_t)(0133000u + i);
    bpun_block("SYSTEM/DRA.BPUN", 02100u, dra, 10u);
    bpun_block("SYSTEM/DRH.BPUN", 012345u, drh, 3u);
    bpun_block("SYSTEM/DRC.BPUN", 03770u, drc, 16u);

    told("DUMP-REENTRANT DR2 5 6 (SYSTEM)DRA DRS2", NULL, NULL, "");
    const MonReentrant *r = subsystem("DR2");
    const int n2 = mon_segment_number("DRS2", 4);
    check(r != NULL && n2 >= 0 && r->segment == (unsigned)n2 && r->start == 5u && r->restart == 6u,
          "DUMP-REENTRANT DR2 5 6 (SYSTEM)DRA DRS2: listed 5B 6B on segment DRS2 (lane 2 DRB)");
    ok = n2 >= 0 && mon_segment_pages((unsigned)n2, &w, &s, why, sizeof why) == 0 && s->pages == 1u &&
         s->logad == 0101u && s->sgsta == 0160000u;
    for (unsigned i = 0; ok && i < 10u; i++) ok = w[0100u + i] == dra[i];
    check(ok, "DRS2: one page, LOGAD 101B (the block's page 1), the block at word 100B of it");
    free(w);
    w = NULL;

    told("DUMP-REENTRANT DR4 0 1 (SYSTEM)DRH", NULL, NULL, "");
    r = subsystem("DR4");
    ok = r != NULL && mon_segment_pages(r->segment, &w, &s, why, sizeof why) == 0 && s->pages == 1u &&
         s->logad == 0105u && s->name[0] == '\0';
    for (unsigned i = 0; ok && i < 10u; i++) ok = w[0100u + i] == dra[i];   /* the buffer from DR2's load */
    for (unsigned i = 0; ok && i < 3u; i++) ok = w[0345u + i] == drh[i];
    check(ok, "DR4: page 5 (LOGAD 105B), no segment name, DRA's words still at 100B-111B, DRH's at 345B-347B");
    free(w);
    w = NULL;

    told("DUMP-REENTRANT,DR3,-1,-1,(SYSTEM)DRA:BPUN", NULL, NULL, "");
    r = subsystem("DR3");
    check(r != NULL && r->start == 0177777u && r->restart == 0177777u, "DR3 -1 -1: listed 177777B 177777B");
    told("DUMP-REENTRANT DR7 0 0 (SYSTEM)DRC DRS7", NULL, NULL, "");
    const int n7 = mon_segment_number("DRS7", 4);
    ok = n7 >= 0 && mon_segment_pages((unsigned)n7, &w, &s, why, sizeof why) == 0 && s->pages == 2u && s->logad == 0101u;
    for (unsigned i = 0; ok && i < 16u; i++) ok = w[01770u + i] == drc[i];
    check(ok, "DRC across a page end (003770B-004007B): two pages from page 1");
    free(w);
    w = NULL;
    stops("DUMP-REENTRANT DRQ", NULL);                                  /* its questions are not built */
    stops("DUMP-REENTRANT DR9 0 0 (SYSTEM)DRA DRS2", NULL);             /* a segment name there: not measured */
    {
        /* start -1: where SINTRAN starts it was not measured, so the start stops by name */
        char path[256];
        const char *args = NULL;
        check(mon_command_program("DR3", path, sizeof path, &args, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED &&
                  strstr(why, "-1") != NULL,
              "starting a subsystem with start -1 stops by name");
    }
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    /* the command class (BUGS.md M61): a SYSTEM command for another user */
    told("DUMP-REENTRANT DR8 0 0 (SYSTEM)DRA", NULL, NULL, NL "PROTECTED COMMAND" NL NL);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
}

/* A two-bank :PROG whose Bank 2 starts inside a page and needs two pieces of the loader's buffer, shaped as
 * IR-UPDATE-SW-G03 (Bank 1 0-122436B, Bank 2 005000B-176573B): on lane 2 (run NTS) its first piece was the 47640 words
 * from buffer word 1000B, the second the rest from buffer word 0, so the words after Bank 2's end on its last page are
 * the first piece's, Bank 2 word v - 140000B. A subsystem name of 17 characters was taken, 18 gave TOO LONG
 * SUBSYSTEM NAME. */
static void two_piece_bank(void)
{
    uint16_t *w = NULL;
    int ok;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    prog_file("SYSTEM/IR-UPD.PROG", 0122436, 05000, 0176573, 0x2525, 0x5252);
    told("DUMP-PROGRAM-REENTRANT NOTIS-CALC-SW-D03 (SYSTEM)IR-UPD IRUPSWG", NULL, NULL, "");
    check(subsystem("NOTIS-CALC-SW-D03") != NULL, "a subsystem name of 17 characters is taken (lane 2 NTS)");
    {
        /* lane 2 boot 585: the table look-up comes before the 16-character check */
        char path[256], why[256];
        const char* args = NULL;
        check(mon_command_program("NOTIS-CALC-SW-D03", path, sizeof path, &args, why, sizeof why) ==
                  MON_COMMAND_START_REENTRANT,
              "a 17-character name in the reentrant table starts (lane 2 boot 585)");
        s_n = 0;
        s_out[0] = '\0';
        check(mon_command_program("QQQQQ-CALC-SW-D03", path, sizeof path, &args, why, sizeof why) ==
                      MON_COMMAND_DONE &&
                  strcmp(s_out, "\"QQQQQ-CALC-SW-D03\"" NL "TOO LONG PARAMETER" NL NL) == 0,
              "a 17-character name not in the table: TOO LONG PARAMETER (lane 2 boot 585)");
    }
    ok = seg_words((unsigned)mon_segment_number("IRUPSWG", 7), 128, &w);
    for (unsigned v = 05000u; ok && v <= 0176573u; v++) ok = w[0100u * 1024u + v] == prog_word(v, 0x5252);
    for (unsigned v = 0176574u; ok && v <= 0177777u; v++) ok = w[0100u * 1024u + v] == prog_word(v - 0140000u, 0x5252);
    check(ok, "IR-UPDATE shape: Bank 2 in two pieces, the first from buffer word 1000B, the second from word 0");
    free(w);
    told("DUMP-PROGRAM-REENTRANT NOTIS-CALC-SW-D03X (SYSTEM)IR-UPD IRUPSWX", NULL, NULL,
         NL "TOO LONG SUBSYSTEM NAME" NL NL);
    check(mon_segment_number("IRUPSWX", 7) == -1, "TOO LONG SUBSYSTEM NAME: no segment made");
    told("DELETE-REENTRANT NOTIS-CALC-SW-D03", NULL, NULL, "");
}

/* The NOTIS load mode files' banner lines and the RT LOADER's Y comment lines inside a job (lane 2, runs MDA and NTS,
 * nd-lang docs/measurements/notis-load-lines-lane2-2026-12-13.md): "@@..." prints the line and an empty line and runs
 * nothing; "Y <text>" at the loader's * prompt is ignored. */
static void notis_load_lines(void)
{
    char was[sizeof mon_session()->user];
    (void)snprintf(was, sizeof was, "%s", mon_session()->user);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    file_with("LANE2/NLA.MODE", "@@@@@@@@\r\n@@  Install NOTIS-DRAW graphic editor\r\n"
                                "@@        DUMP NOTIS-BG DEFINITION PROGRAM      @@\r\n@CC NLA END\r\n");
    s_n = 0;
    s_out[0] = '\0';
    int r = job_line("MODE (LANE2)NLA,,");
    check(r == MON_COMMAND_DONE && strstr(s_out, "@@  Install NOTIS-DRAW graphic editor\r" NL NL) != NULL &&
              strstr(s_out, "PROGRAM      @@\r" NL NL "@CC NLA END") != NULL && strstr(s_out, "NO SUCH") == NULL,
          "@@ banner lines in a mode file: echoed, an empty line, nothing run (lane 2 MDA)");
    if (r != MON_COMMAND_DONE) printf("got %d [%s] %s\n", r, s_out, s_step.why);
    file_with("LANE2/NLB.MODE", "@RT-LOADER\r\nY  The message \"Segment Name Not Defined\" can be ignored\r\n"
                                "Y Removing old server\r\nY ----------\r\nEXIT\r\n@CC NLB END\r\n");
    s_n = 0;
    s_out[0] = '\0';
    r = job_line("MODE (LANE2)NLB,,");
    check(r == MON_COMMAND_DONE && strstr(s_out, "*Y Removing old server" NL "*Y ----------" NL "*EXIT") != NULL,
          "Y <text> at the RT LOADER's prompt: ignored (lane 2 NTS)");
    if (r != MON_COMMAND_DONE) printf("got %d [%s] %s\n", r, s_out, s_step.why);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was);
}

/* LIST-FILES ,,,, from an ND-100 program after 241B NewUser: the empty user part is the user 241B set, and after
 * 242B OldUser the logged-in user again. The L07 carve (NDInsight re/command-processor
 * LIST-FILES-DEFAULT-USER-2026-12-25.md): SEPOB takes CUSER/USDI/USNO for an empty user part, 241B writes them and
 * 242B puts them back; lane 2 showed it, the UE installer's LIST-FILE,,,, after its 241B USER-ENVIRONMENT listed
 * USER-ENVIRONMENT's files. That 241B's path reaches those words (MRENU/ENUSE 114600-114606) is the silent lane's
 * inference. 241B and 242B change the user with mon_session_switch_user and mon_session_back_user (mon_241B
 * NewUser.c, mon_242B_OldUser.c); this test calls those two. */
static void list_files_after_new_user(void)
{
    char why[200] = "";
    file("SYSTEM/ZQNUS.DATA");
    file("UTILITY/ZQNUU.DATA");
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    const MonCommandFn fn = mon_command_at_door("LIST-FILES", MON_DOOR_70B_ND100);
    check(fn != NULL && mon_session_switch_user(mon_session(), "UTILITY") == MON_PASSWORD_OK,
          "241B's switch to UTILITY");
    s_n = 0;
    s_out[0] = '\0';
    int r = fn ? fn(",,,,", why, sizeof why) : -99;
    if (r != MON_COMMAND_DONE) printf("got %d [%s] %s\n", r, s_out, why);
    check(r == MON_COMMAND_DONE && strstr(s_out, "(PACK-ONE:UTILITY)ZQNUU:DATA;1") != NULL &&
              strstr(s_out, "ZQNUS") == NULL,
          "after 241B UTILITY: LIST-FILES,,,, lists UTILITY's files, not SYSTEM's");
    check(mon_session_back_user(mon_session(), "SYSTEM") == MON_PASSWORD_OK, "242B's way back to SYSTEM");
    s_n = 0;
    s_out[0] = '\0';
    r = fn ? fn(",,,,", why, sizeof why) : -99;
    check(r == MON_COMMAND_DONE && strstr(s_out, "(PACK-ONE:SYSTEM)ZQNUS:DATA;1") != NULL &&
              strstr(s_out, "ZQNUU") == NULL,
          "after 242B: LIST-FILES,,,, lists SYSTEM's files again");
}

/* DEFINE-ESCAPE-CHARACTER and LIST-FILES ,,,, from an ND-100 program, the cases the L07 carve answers
 * (NDInsight re/command-processor DEFES and LIFIL pages, 2026-12-25). DEFES 075506B: an empty first field is the
 * own terminal, an empty second field is 33B, nothing is printed. CLPAR: a parameter that starts at a comma is
 * empty and is not asked, so ",,,," lists the user's files to the terminal. The other forms wait for probes
 * MDEC and MLF1 on lane 2. */
static void program_forms_from_carve(void)
{
    char why[200] = "";
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    mon_set_escape_char(1u, 002u);
    {
        const MonCommandFn fn = mon_command_at_door("DEFINE-ESCAPE-CHARACTER", MON_DOOR_70B_ND100);
        s_n = 0;
        s_out[0] = '\0';
        const int r = fn ? fn(",,", why, sizeof why) : -99;
        if (r != MON_COMMAND_DONE) printf("got %d [%s] %s\n", r, s_out, why);
        check(r == MON_COMMAND_DONE && s_out[0] == '\0' && mon_get_escape_char(1u) == 033u,
              "from a program: DEFINE-ESCAPE-CHARACTER,, sets 33B, prints nothing (carve DEFES)");
    }
    mon_set_escape_char(1u, 033u);
    {
        const MonCommandFn fn = mon_command_at_door("LIST-FILES", MON_DOOR_70B_ND100);
        why[0] = '\0';
        s_n = 0;
        s_out[0] = '\0';
        const int r = fn ? fn(",,,,", why, sizeof why) : -99;
        if (r != MON_COMMAND_DONE) printf("got %d [%s] %s\n", r, s_out, why);
        check(r == MON_COMMAND_DONE, "from a program: LIST-FILES,,,, lists to the terminal, asks nothing (carve CLPAR)");
    }
}

/* DISABLE- and ENABLE-ESCAPE-FUNCTION, typed by SYSTEM on terminal 1 of lane 2 (nd-lang
 * create-user-entry-and-escape-function-2026-12-09.md section 3) */
static void escape_function(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    asked("DISABLE-ESCAPE-FUNCTION", NULL, NULL, "TERMINAL NUMBER: ");
    told("DISABLE-ESCAPE-FUNCTION", "", NULL, "TERMINAL NUMBER: " NL NL);
    check(!mon_get_escape_enabled(1u), "DISABLE-ESCAPE-FUNCTION: ESCAPE off");
    check(!mon_is_escape_break(1u, 033u), "DISABLE-ESCAPE-FUNCTION: ESCAPE does not break");
    told("ENABLE-ESCAPE-FUNCTION", "1", NULL, "TERMINAL NUMBER: 1" NL NL);
    check(mon_get_escape_enabled(1u), "ENABLE-ESCAPE-FUNCTION 1 (answered): ESCAPE on");
    told("DISABLE-ESCAPE-FUNCTION,", NULL, NULL, NL);
    check(!mon_get_escape_enabled(1u), "DISABLE-ESCAPE-FUNCTION,: ESCAPE off");
    told("ENABLE-ESCAPE-FUNCTION,", NULL, NULL, NL);
    check(mon_get_escape_enabled(1u), "ENABLE-ESCAPE-FUNCTION,: ESCAPE on");
    told("DIS-ESC-FUN,", NULL, NULL, NL);
    check(!mon_get_escape_enabled(1u), "DIS-ESC-FUN,: ESCAPE off");
    told("ENABLE-ESCAPE-FUNCTION 1", NULL, NULL, NL);
    check(mon_get_escape_enabled(1u), "ENABLE-ESCAPE-FUNCTION 1: ESCAPE on");
    told("DISABLE-ESCAPE-FUNCTION", "ENABLE-ESCAPE-FUNCTION", NULL,
         "TERMINAL NUMBER: ENABLE-ESCAPE-FUNCTION" NL NL "ILLEGAL PARAMETER" NL NL);
    check(mon_get_escape_enabled(1u), "ILLEGAL PARAMETER leaves ESCAPE as it was");
    /* nd-lang docs/measurements/escape-function-2026-12-10.md (command files DEF1 and DEF2, probes DEFA to DEFE):
     * the S3CP routine CDESC/CEESC (075671B) at the @ prompt and from an ND-100 program */
    told("DISABLE-ESCAPE-FUNC,,,", NULL, NULL, NL);
    check(!mon_get_escape_enabled(1u), "DISABLE-ESCAPE-FUNC,,,: ESCAPE off");
    told("ENABLE-ESCAPE-FUNCTION 1,2", NULL, NULL, NL);
    check(mon_get_escape_enabled(1u), "ENABLE-ESCAPE-FUNCTION 1,2: ESCAPE on, the second number not read");
    told("DISABLE-ESCAPE-FUNCTION 0", NULL, NULL, "ILLEGAL PARAMETER" NL);
    told("DISABLE-ESCAPE-FUNCTION 5", NULL, NULL, "ILLEGAL PARAMETER" NL);   /* no terminal (2, 670 on lane 2) */
    told("DISABLE-ESCAPE-FUNCTION X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    check(mon_get_escape_enabled(1u), "refusals leave ESCAPE on");
    stops("DISABLE-ESCAPE-FUNCTION 36", NULL);   /* a terminal of the system nobody uses: not measured */
    {
        /* SYSTEM on terminal 39 turned terminal 1's ESCAPE off and on again; LANE2 was refused for terminal 39 */
        MonSession other;
        memset(&other, 0, sizeof other);
        mon_session_init(&other);
        other.console = &s_io;
        const uint16_t no = mon_session_add(&other, 0u);
        check(no != 0u, "a second terminal");
        char line[48];
        (void)snprintf(line, sizeof line, "DISABLE-ESCAPE-FUNCTION %u", (unsigned)no);
        told(line, NULL, NULL, NL);
        check(!mon_escape_enabled_in(&other, 1u) && mon_get_escape_enabled(1u),
              "SYSTEM: the other terminal's ESCAPE off, the own kept");
        (void)snprintf(line, sizeof line, "ENABLE-ESCAPE-FUNCTION %u", (unsigned)no);
        told(line, NULL, NULL, NL);
        check(mon_escape_enabled_in(&other, 1u), "SYSTEM: the other terminal's ESCAPE on again");
        check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
        (void)snprintf(line, sizeof line, "DISABLE-ESCAPE-FUNCTION %u", (unsigned)no);
        told(line, NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL NL);
        check(mon_escape_enabled_in(&other, 1u), "LANE2: the other terminal kept");
        {
            /* from a program: another terminal by another user than SYSTEM was not measured */
            const MonCommandFn fn = mon_command_at_door("DISABLE-ESCAPE-FUNCTION", MON_DOOR_70B_ND100);
            char why[200] = "";
            (void)snprintf(line, sizeof line, ",%u", (unsigned)no);
            check(fn != NULL && fn(line, why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
                  "from a program, LANE2, another terminal: stops by name");
        }
        mon_session_end(&other);
        mon_session_remove(&other);   /* off the list before the record goes out of scope */
        check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
    }
    {
        /* From an ND-100 program (70B and 317B, one routine): nothing printed when carried out, ILLEGAL PARAMETER
         * with no CR LF for no terminal, with CR LF on both sides for no number (probes DEFA, DEFC, DEFD, DEFE) */
        static const struct { const char* name; const char* params; const char* out; int off; } prog[] = {
            {"DISABLE-ESCAPE-FUNCTION", ",,,", "", 1},
            {"ENABLE-ESCAPE-FUNCTION", ",,,", "", 0},
            {"DISABLE-ESCAPE-FUNCTION", ",1", "", 1},
            {"ENABLE-ESCAPE-FUNCTION", ",", "", 0},
            {"DISABLE-ESCAPE-FUNCTION", ",1,2", "", 1},
            {"ENABLE-ESCAPE-FUNCTION", ",2", "ILLEGAL PARAMETER", 1},
            {"DISABLE-ESCAPE-FUNCTION", ",0", "ILLEGAL PARAMETER", 1},
            {"DISABLE-ESCAPE-FUNCTION", ",X", NL "ILLEGAL PARAMETER" NL, 1},
            {"ENABLE-ESCAPE-FUNCTION", ",", "", 0},
        };
        for (size_t q = 0; q < sizeof prog / sizeof prog[0]; q++) {
            const MonCommandFn fn = mon_command_at_door(prog[q].name, MON_DOOR_70B_ND100);
            char why[200] = "";
            char msg[120];
            s_n = 0;
            s_out[0] = '\0';
            const int r = fn ? fn(prog[q].params, why, sizeof why) : -99;
            (void)snprintf(msg, sizeof msg, "from a program: %s%s", prog[q].name, prog[q].params);
            if (r != MON_COMMAND_DONE || strcmp(s_out, prog[q].out) != 0) printf("got %d [%s] %s\n", r, s_out, why);
            check(r == MON_COMMAND_DONE && strcmp(s_out, prog[q].out) == 0 &&
                  mon_get_escape_enabled(1u) == !prog[q].off, msg);
        }
        const MonCommandFn fn = mon_command_at_door("DISABLE-ESCAPE-FUNCTION", MON_DOOR_70B_ND100);
        char why[200] = "";
        check(fn != NULL && fn(" 1", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
              "from a program, NAME 1: not measured, stops by name");
    }
    /* ESCAPE turned off lasts until the log-out (DEF1: off for the next programs, on after LOGOUT and a log-in) */
    told("DISABLE-ESCAPE-FUNCTION,", NULL, NULL, NL);
    mon_session_logout();
    check(mon_get_escape_enabled(1u), "after the log-out ESCAPE is on");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
    told("DISABLE-ESCAPE-FUNCTION 1", NULL, NULL, NL);   /* the own terminal: any user (DEF1) */
    check(!mon_get_escape_enabled(1u), "LANE2, own terminal: ESCAPE off");
    told("ENABLE-ESCAPE-FUNCTION,", NULL, NULL, NL);
    check(mon_get_escape_enabled(1u), "ESCAPE on at the end");
}

/* LIST-RTOPEN-FILES (Ronny's answer to question 31, 2026-12-22: each open is flagged RT or not when made, and the
 * command lists the RT ones). Lane 2 as SYSTEM (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md
 * sections 1, 2 and 4.5): none open, CR LF CR LF; one open by an RT program, CR LF, its FILE NUMBER line, CR LF CR LF;
 * to a file the same bytes. The terminal's own opens are not on it. */
static void rt_open_files(void)
{
    char want[200];
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    file("SYSTEM/RTO1.DATA");
    file("SYSTEM/RTO2.DATA");
    file("SYSTEM/RTOL.DATA");   /* the output file is there first, as MUE1R:DATA was */
    told("LIST-RTOPEN-FILES TERMINAL", NULL, NULL, NL NL);
    told("CONNECT-FILE RTO2:DATA,104,R", NULL, NULL, "");   /* the terminal's open: not an RT one */
    told("LIST-RTOPEN-FILES TERMINAL", NULL, NULL, NL NL);
    MonSession rt;
    MonRtProgram prog;
    memset(&prog, 0, sizeof prog);
    mon_session_init(&rt);
    strcpy(rt.user, "SYSTEM");
    rt.console = &s_io;
    rt.rt_program = &prog;
    int no;
    {
        MonSession *before = mon_session_serve(&rt);
        no = mon_file_open("RTO1", "DATA", ACCESS_SEQ_READ);
        (void)mon_session_serve(before);
    }
    check(no >= 0100, "an RT program opens RTO1:DATA");
    (void)snprintf(want, sizeof want, NL "FILE NUMBER %06o : (PACK-ONE:SYSTEM)RTO1:DATA;1" NL NL, (unsigned)no);
    told("LIST-RTOPEN-FILES TERMINAL", NULL, NULL, want);
    told("LIST-RTOPEN-FILES RTOL:DATA", NULL, NULL, "");
    holds("SYSTEM/RTOL.DATA", want);
    {
        MonSession *before = mon_session_serve(&rt);
        (void)mon_file_open("RTO2", "DATA", ACCESS_SEQ_READ);
        (void)mon_session_serve(before);
    }
    stops("LIST-RTOPEN-FILES TERMINAL", NULL);   /* two RT files: not measured */
    stops("LIST-RTOPEN-FILES", NULL);            /* no output file: what SINTRAN asks was not measured */
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    stops("LIST-RTOPEN-FILES TERMINAL",
          NULL); /* the manual permits only RT and SYSTEM; the answer not measured */
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM again");
    mon_session_end(&rt);                        /* its files are closed */
    told("LIST-RTOPEN-FILES TERMINAL", NULL, NULL, NL NL);
    told("CLOSE-FILE 104", NULL, NULL, "");
    /* Through 70B from an ND-100 program (probe MUE1 cases 16 and 17), and 317B from one, which runs 70B's work part
     * (probe M2RO, 2026-12-22): the same bytes as typed, then P+1. From an ND-500 program not measured: no door. */
    {
        const MonCommandFn fn = mon_command_at_door("LIST-RTOPEN-FILES", MON_DOOR_70B_ND100);
        char why[200] = "";
        s_n = 0;
        s_out[0] = '\0';
        const int r = fn ? fn("TERMINAL", why, sizeof why) : -1;
        check(r == MON_COMMAND_DONE && strcmp(s_out, NL NL) == 0,
              "LIST-RTOPEN-FILES TERMINAL from an ND-100 program: CR LF CR LF (MUE1, M2RO)");
        check(mon_command_at_door("LIST-RTOPEN-FILES", MON_DOOR_317B) == NULL,
              "LIST-RTOPEN-FILES from an ND-500 program: not measured, no door");
    }
}

/* LIST-BATCH-PROCESS, ABORT-BATCH, LIST-OPEN-FILES, CONNECT-FILE, CLOSE-FILE, DELETE-REENTRANT and HOLD,
 * typed by SYSTEM on terminal 1 of lane 2 (nd-lang docs/measurements/commands-hold-files-batch-2026-12-09.md) */
static void hold_files_batch(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    (void)mon_batch_abort(1u);   /* the batch processes the tests above started */
    (void)mon_batch_abort(2u);
    told("LIST-BATCH-PROCESS", NULL, NULL,
         NL "      1 PASSIVE" NL "      2 PASSIVE" NL "      3 PASSIVE" NL "      4 PASSIVE" NL "      5 PASSIVE" NL NL);
    told("BATCH", NULL, NULL, NL "BATCH NUMBER =      1" NL);
    told("LIST-BATCH-PROCESS X", NULL, NULL,
         NL "      1 IDLE,    NO USER LOGGED IN" NL "      2 PASSIVE" NL "      3 PASSIVE" NL "      4 PASSIVE" NL
         "      5 PASSIVE" NL NL);
    told("ABORT-BATCH 3", NULL, NULL, NL " BATCH PROCESS PASSIVE" NL);
    told("ABORT-BATCH 9", NULL, NULL, NL " NO SUCH BATCH" NL);
    told("ABORT-BATCH X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    asked("ABORT-BATCH", NULL, NULL, "BATCH NUMBER: ");
    told("ABORT-BATCH", "1", NULL, "BATCH NUMBER: 1" NL NL);
    check(!mon_batch_running(1u), "ABORT-BATCH 1: process 1 passive");
    told("BATCH", NULL, NULL, NL "BATCH NUMBER =      1" NL);   /* process 1 again, as on lane 2 */
    told("ABORT-BATCH 1", NULL, NULL, NL);
    stops("ABORT-BATCH 7", NULL);

    file("SYSTEM/CF1.DATA");
    file("SYSTEM/CF2.DATA");
    /* UE-RUN-C03's line, the user's own file missing (lane 2, MON lane low 2026-12-22, ~/laneB-keep/qdel2, as
     * USER-ENVIRONMENT: CONNECT-FILE (USER-ENVIRONMENT)NEW-MENU-SW:NDPF  90D RX gave CR LF NO SUCH FILE NAME CR LF) */
    told("CONNECT-FILE (SYSTEM)QQNEW-MENU-SW:NDPF  90D RX", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    /* Another user's file, typed by SYSTEM (lane 2, MON lane low 2026-12-23, ~/laneB-keep/qcf70): a missing one
     * NO SUCH FILE NAME, one SYSTEM may not read NOT READ ACCESS for RX, a user not there NO SUCH USER NAME */
    told("CONNECT-FILE (LANE2)QQNOSUCH:NDPF 90D RX", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("CONNECT-FILE (LANE2)SFA3:DATA 105 RX", NULL, NULL, NL "NOT READ ACCESS" NL);
    told("CONNECT-FILE (LANE2)SFA3:DATA 105 W", NULL, NULL, NL "NOT WRITE ACCESS" NL);
    told("CONNECT-FILE (QQNOUSER)A:DATA 105 RX", NULL, NULL, NL "NO SUCH USER NAME IN MAIN DIRECTORY" NL);
    /* A line that starts with @ runs nothing: lane 2 as SYSTEM printed only the next @ for "@(QQNOUSER)ABC" (nd-lang
     * probe M2CU, lane2-commands/M2CU.cmds, 2026-12-22; BUGS M149). S3CP's empty-name record 255 (054073B). */
    {
        /* the same as an empty line: nothing run, the output an empty line gives (the M2CU transcript was not kept, so
         * its bytes before the @ are not compared) */
        char empty[64];
        const int re = type("", NULL, NULL, NULL);
        snprintf(empty, sizeof empty, "%.63s", s_out);
        const int ra = type("@(QQNOUSER)ABC", NULL, NULL, NULL);
        if (ra != MON_COMMAND_EMPTY || re != MON_COMMAND_EMPTY || strcmp(s_out, empty) != 0)
            printf("got %d [%s], an empty line %d [%s]\n", ra, s_out, re, empty);
        check(ra == MON_COMMAND_EMPTY && re == MON_COMMAND_EMPTY && strcmp(s_out, empty) == 0,
              "@(QQNOUSER)ABC at @ runs nothing, as an empty line (M2CU, BUGS M149)");
    }
    told("CONNECT-FILE (LANE2)SFA3:DATA 105 R", NULL, NULL, NL "NOT READ ACCESS" NL);
    /* qcf71 (lane 2, MON lane low and lane B 2026-12-23, ~/laneB-keep/qcf71): SYSTEM on another user's files whose
     * public and friend tiers are the same, R,R (X), W,W (Y) and N,N (Z), own RWACD. Each mode needs a set of rights;
     * when one of them is missing the refusal names the whole set (WX on W,W: NOT READ AND WRITE ACCESS). With all of
     * them the file opens and LIST-OPEN-FILES names it under its owner. Here LANE2 stands for the owner RONNY. */
    file("LANE2/CX.DATA");
    file("LANE2/CY.DATA");
    file("LANE2/CZ.DATA");
    write_text("LANE2/CX.DATA.xat", "{\"rights\": 1087, \"rights.owner\": \"LANE2\"}");   /* R,R,RWACD */
    write_text("LANE2/CY.DATA.xat", "{\"rights\": 2143, \"rights.owner\": \"LANE2\"}");   /* W,W,RWACD */
    write_text("LANE2/CZ.DATA.xat", "{\"rights\": 31, \"rights.owner\": \"LANE2\"}");     /* N,N,RWACD */
    {
        static const char* const modes[8] = {"R", "RX", "RC", "W", "WX", "RW", "WA", "WC"};
        static const char* const texts[8] = {"NOT READ ACCESS", "NOT READ ACCESS", "NOT READ AND COMMON ACCESS",
                                             "NOT WRITE ACCESS", "NOT READ AND WRITE ACCESS", "NOT READ AND WRITE ACCESS",
                                             "NOT WRITE AND APPEND ACCESS", "NOT READ, WRITE AND COMMON ACCESS"};
        static const char* const files[3] = {"CX", "CY", "CZ"};
        static const unsigned opens[3] = {0x03u, 0x08u, 0u};   /* bit i: modes[i] opens (X: R RX, Y: W, Z: none) */
        for (int fi = 0; fi < 3; fi++) {
            for (int mi = 0; mi < 8; mi++) {
                char line[96], want[96];
                (void)snprintf(line, sizeof line, "CONNECT-FILE (LANE2)%s:DATA 145 %s", files[fi], modes[mi]);
                if (opens[fi] & (1u << mi)) {
                    (void)snprintf(want, sizeof want, NL "FILE NUMBER 000145 : (PACK-ONE:LANE2)%s:DATA;1" NL NL, files[fi]);
                    told(line, NULL, NULL, "");
                    told("LIST-OPEN-FILES TERMINAL", NULL, NULL, want);
                    told("CLOSE-FILE 145", NULL, NULL, "");
                } else {
                    (void)snprintf(want, sizeof want, NL "%s" NL, texts[mi]);
                    told(line, NULL, NULL, want);
                }
            }
        }
    }
    asked("LIST-OPEN-FILES", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-OPEN-FILES TERMINAL", NULL, NULL, NL NL);
    asked("CONNECT-FILE", NULL, NULL, "FILE NAME: ");
    asked("CONNECT-FILE CF1:DATA,104", NULL, NULL, "ACCESS MODE (R,W,RW,RX,WX,WA,RC,WC): ");
    told("CONNECT-FILE CF1:DATA,101,W", NULL, NULL, "");
    told("CONNECT-FILE CF2:DATA,102,R", NULL, NULL, "");
    told("LIST-OPEN-FILES TERMINAL", NULL, NULL,
         NL "FILE NUMBER 000101 : (PACK-ONE:SYSTEM)CF1:DATA;1" NL "FILE NUMBER 000102 : (PACK-ONE:SYSTEM)CF2:DATA;1" NL NL);
    told("LIST-OPEN-FILES,,", NULL, NULL,
         NL "FILE NUMBER 000101 : (PACK-ONE:SYSTEM)CF1:DATA;1" NL "FILE NUMBER 000102 : (PACK-ONE:SYSTEM)CF2:DATA;1" NL NL);
    {
        /* On Windows the part of the host path after the root has backslashes (sintranx CI, windows:
         * "...\\tmp/sxrun0d34be1bd0d1\\SCRATCH\\SCRATCH01.DATA" was listed as "(PACK-ONE:tmp)sxrun0d34be1bd0d1\\SCRATCH\\..."):
         * the name is the same as with slashes. */
        OpenFileEntry* e = mon_file_table_get(0101);
        check(e != NULL && e->in_use, "CF1:DATA is file 101B");
        if (e != NULL) {
            char kept[sizeof e->host_path];
            memcpy(kept, e->host_path, sizeof kept);
            char* last = strrchr(e->host_path, '/');
            char* user = NULL;
            if (last != NULL) {
                *last = '\\';
                user = strrchr(e->host_path, '/');
                if (user != NULL) *user = '\\';
            }
            check(last != NULL && user != NULL, "CF1's host path made Windows-like");
            told("LIST-OPEN-FILES,,", NULL, NULL,
                 NL "FILE NUMBER 000101 : (PACK-ONE:SYSTEM)CF1:DATA;1" NL "FILE NUMBER 000102 : (PACK-ONE:SYSTEM)CF2:DATA;1" NL NL);
            memcpy(e->host_path, kept, sizeof kept);
        }
    }
    told("CONNECT-FILE CF1:DATA,103,R", NULL, NULL, NL "FILE ALREADY OPENED FOR WRITE BY YOU" NL);
    told("CONNECT-FILE CF1:DATA,,R", NULL, NULL, NL "FILE ALREADY OPENED FOR WRITE BY YOU" NL);
    told("CONNECT-FILE CF2:DATA,103,RW", NULL, NULL, NL "FILE ALREADY OPEN" NL);
    told("CONNECT-FILE CF1:DATA,103,Q", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("CONNECT-FILE NOSUCH:DATA,103,R", NULL, NULL, NL "NO SUCH FILE NAME" NL);
    told("CLOSE-FILE 101", NULL, NULL, "");
    told("CLOSE-FILE 101", NULL, NULL, "");   /* not open: nothing */
    told("CLOSE-FILE 105", NULL, NULL, "");
    told("CLOSE-FILE X", NULL, NULL, NL "NOT OCTAL NUMBER" NL);
    told("CONNECT-FILE CF1:DATA,102,R", NULL, NULL, NL "FILE NUMBER ALREADY USED" NL);
    told("CONNECT-FILE CF1:DATA,,R", NULL, NULL, NL "FILE NUMBER OUT OF RANGE" NL);
    told("CONNECT-FILE CF1:DATA,1,R", NULL, NULL, NL "FILE NUMBER OUT OF RANGE" NL);
    told("LIST-OPEN-FILES", "", NULL, "OUTPUT FILE: " NL NL "FILE NUMBER 000102 : (PACK-ONE:SYSTEM)CF2:DATA;1" NL NL);
    {
        const int r = type("CONNECT-FILE", "CF1:DATA", "101", NULL);
        check(r == MON_COMMAND_ASK && strcmp(s_out, "FILE NAME: CF1:DATA" NL "FILE NUMBER (OCT): 101" NL
                                             "ACCESS MODE (R,W,RW,RX,WX,WA,RC,WC): ") == 0, "CONNECT-FILE: the three questions");
        mon_command_cancel();
    }
    told("CLOSE-FILE -1", NULL, NULL, "");
    told("LIST-OPEN-FILES TERMINAL", NULL, NULL, NL NL);
    {
        /* SET-PERMANENT-OPEN typed at the prompt, CLOSE-FILE -1 with the scratch file open, CLOSE-FILE -2 (the
         * application lane, lane 2, SYSTEM on terminal 1, WSL ~/app-keep/spt) */
        check(mon_open_terminal_scratch_file() == 0100, "SET-PERMANENT-OPEN: the scratch file open as 100B");
        told("CONNECT-FILE CF1:DATA,101,R", NULL, NULL, "");
        told("CONNECT-FILE CF2:DATA,102,R", NULL, NULL, "");
        told("SET-PERMANENT-OPEN 101", NULL, NULL, "");   /* spt: nothing printed */
        check(mon_file_table_get(0101)->permanent, "SET-PERMANENT-OPEN 101: the file is marked");
        told("SET-PERMANENT-OPEN 150", NULL, NULL, NL "NO FILE OPEN WITH THIS NUMBER" NL);
        told("SET-PERMANENT-OPEN 150B", NULL, NULL, NL "NO FILE OPEN WITH THIS NUMBER" NL);
        told("CLOSE-FILE 102", NULL, NULL, "");   /* spt: 102 was closed (by a program's end) before 66D */
        told("SET-PERMANENT-OPEN 66D", NULL, NULL, NL "NO FILE OPEN WITH THIS NUMBER" NL);
        asked("SET-PERMANENT-OPEN", NULL, NULL, "FILE NUMBER (OCT): ");
        told("SET-PERMANENT-OPEN", "", NULL, "FILE NUMBER (OCT): " NL);   /* an empty answer: back at @ */
        told("SET-PERMANENT-OPEN 102B", NULL, NULL, NL "NO FILE OPEN WITH THIS NUMBER" NL);
        stops("SET-PERMANENT-OPEN 101B", NULL);   /* B on an open file: not measured */
        stops("SET-PERMANENT-OPEN 100", NULL);    /* the scratch file: not measured */
        told("CONNECT-FILE CF2:DATA,102,R", NULL, NULL, "");
        told("CLOSE-FILE -1", NULL, NULL, "");    /* spt: 100B and the marked 101B stay */
        check(mon_session()->open_files[0].in_use && mon_session()->open_files[1].in_use &&
                  !mon_session()->open_files[2].in_use,
              "CLOSE-FILE -1 with 100B open: 100B and the marked 101B stay open, 102B closed");
        told("CLOSE-FILE -2", NULL, NULL, "");    /* spt: everything closed */
        bool any = false;
        for (int i = 0; i < FILE_TABLE_SIZE; i++) any = any || mon_session()->open_files[i].in_use;
        check(!any, "CLOSE-FILE -2: every file closed, the scratch file and the marked file too");
    }
    {
        /* DATCL through 70B from an ND-100 program (nd-lang probe MPBJ case 01, lane 2, SYSTEM; the line NEW-SYSTEM
         * gives): the date line " 09.34.24     16 DECEMBER   1988" with no CR LF before or after it, back at P+1 */
        const MonCommandFn fn = mon_command_at_door("DATCL", MON_DOOR_70B_ND100);
        char why[200] = "";
        s_n = 0;
        s_out[0] = '\0';
        const int r = fn ? fn("", why, sizeof why) : -99;
        check(r == MON_COMMAND_DONE && s_out[0] == ' ' && strlen(s_out) > 20u && !strchr(s_out, '\r') &&
                  !strchr(s_out, '\n'),
              "DATCL from a program: the date line with no CR LF (MPBJ 01)");
    }
    {
        /* CONNECT-FILE through 70B from an ND-100 program (nd-lang probes MPBJ 03 to 05 and MPBK, lane 2, SYSTEM):
         * 90D is the file number 132B; nothing printed when opened; the same again FILE NUMBER ALREADY USED; another
         * file asking for 132 FILE NUMBER ALREADY USED, for 133 opened; no such file NO SUCH FILE NAME */
        static const struct { const char* params; const char* out; int r; } prog[] = {
            {"CF1:DATA  90D RX", "", MON_COMMAND_DONE},
            {"CF1:DATA  90D RX", NL "FILE NUMBER ALREADY USED" NL, MON_COMMAND_DONE},
            {"CF2:DATA 132 RX", NL "FILE NUMBER ALREADY USED" NL, MON_COMMAND_DONE},
            {"CF2:DATA 133 RX", "", MON_COMMAND_DONE},
            {"QQJZZ:DATA 91D RX", "", MON_COMMAND_NOT_SUPPORTED},   /* 91D: not measured */
            {"QQJZZ:DATA 134 RX", NL "NO SUCH FILE NAME" NL, MON_COMMAND_DONE},
            {"CF1:DATA", "", MON_COMMAND_NOT_SUPPORTED},            /* a parameter left out: not measured */
        };
        const MonCommandFn fn = mon_command_at_door("CONNECT-FILE", MON_DOOR_70B_ND100);
        for (size_t q = 0; q < sizeof prog / sizeof prog[0]; q++) {
            char why[200] = "", msg[120];
            s_n = 0;
            s_out[0] = '\0';
            const int r = fn ? fn(prog[q].params, why, sizeof why) : -99;
            (void)snprintf(msg, sizeof msg, "CONNECT-FILE %s from a program (MPBJ, MPBK)", prog[q].params);
            if (r != prog[q].r || strcmp(s_out, prog[q].out) != 0) printf("got %d [%s] %s\n", r, s_out, why);
            check(r == prog[q].r && strcmp(s_out, prog[q].out) == 0, msg);
        }
        check(mon_session()->open_files[0132 - FILE_NUMBER_MIN].in_use &&
                  mon_session()->open_files[0133 - FILE_NUMBER_MIN].in_use,
              "CONNECT-FILE from a program: 132B and 133B open");
        told("CLOSE-FILE -1", NULL, NULL, "");
    }

    told("DELETE-REENTRANT NOSUCH", NULL, NULL, "NO SUCH NAME" NL);
    asked("DELETE-REENTRANT", NULL, NULL, "NAME: ");
    told("DELETE-REENTRANT", "NOSUCH", NULL, "NAME: NOSUCH" NL "NO SUCH NAME" NL);

    told("HOLD X,2", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    told("HOLD ,2", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    asked("HOLD", NULL, NULL, "NO. OF UNITS: ");
    asked("HOLD 2", NULL, NULL, "TIME UNIT: ");
    told("HOLD 0,2", NULL, NULL, NL);
    told("HOLD 0,4", NULL, NULL, NL);
    told("HOLD 0,0", NULL, NULL, NL);             /* a count of 0: no unit check (hold-2026-12-09.md) */
    told("HOLD 2X,2", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    waits("HOLD 2,2", 2000, NL, false, "");
    waits("HOLD 3,2", 3000, NL, false, "");
    waits("HOLD 100,1", 2000, NL, false, "");
    waits("HOLD 1,3", 60000, NL, false, "");
    waits("HOLD 1,4", 3600000, NL, true, NL);      /* ESCAPE: one more empty line */
    waits("HOLD 40,2", 40000, NL, true, NL);
    waits("HOLD 1,2,X", 1000, NL, false, "");      /* a third parameter is not read */
    waits("HOLD 1,2,", 1000, NL, false, "");
    waits("HOLD 2 2", 2000, NL, false, "");
    waits("HOLD 1B,2", 1000, NL, false, "");
    stops("HOLD 10B,2", NULL);  /* only 1B measured */
    stops("HOLD 1,0", NULL);    /* a run-time error on lane 2 */
    stops("HOLD 2,", NULL);     /* unit 0: the same run-time error */
    stops("HOLD -1,2", NULL);   /* waited until ESCAPE on lane 2; how long it waits is not known */
    stops("HOLD 40000,2", NULL); /* how long it waits is not known */
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

/* What the host's console window got from another terminal (mon_set_terminal_output). */
static char s_op_out[400];
static size_t s_op_len;
static uint16_t s_op_terminal;

static void op_console(void *host, uint16_t terminal_no, const uint8_t *bytes, size_t count)
{
    (void)host;
    s_op_terminal = terminal_no;
    for (size_t i = 0; i < count && s_op_len + 1u < sizeof s_op_out; i++)
    {
        s_op_out[s_op_len++] = (char)bytes[i];
    }
    s_op_out[s_op_len] = '\0';
}

/* OPERATOR from terminal 39 (lane 2 boots 30 and 32, SYSTEM): the block goes to the console with one CR LF after
 * the text, the typed form gives the caller an empty line (the 70B form gave the caller nothing: not tested here). */
static void operator_other_terminal(void)
{
    static MonSession s39;
    MonSession *before = mon_session();
    const MonCommandFn op = mon_command_at_door("OPERATOR", MON_DOOR_70B_ND100);
    char why[160] = "";
    mon_session_init(&s39);
    s39.console = mon_file_table_get_console(); /* the test's own window is 47B's too */
    check(mon_session_add(&s39, 39) == 39, "OPERATOR: terminal 47B");
    s39.logged_in = true;
    (void)mon_session_serve(&s39);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM at 47B");
    mon_set_terminal_output(op_console, NULL);
    s_op_len = 0;
    s_op_out[0] = '\0';
    told("OPERATOR ZQ TYPED ON TERMINAL 2", NULL, NULL, NL);
    check(s_op_terminal == 1u && strcmp(s_op_out, NL "***12.00.00 TERMINAL     39:" NL "ZQ TYPED ON TERMINAL 2" NL) == 0,
          "boot 32: OPERATOR typed at 47B: the block at the console, one CR LF after the text");
    s_op_len = 0;
    s_op_out[0] = '\0';
    check(op != NULL && op("ZQ FROM 70B", why, sizeof why) == MON_COMMAND_DONE &&
              strcmp(s_op_out, NL "***12.00.00 TERMINAL     39:" NL "ZQ FROM 70B" NL) == 0,
          "boot 32: OPERATOR through 70B at 47B: the block at the console, one CR LF after the text");
    mon_set_terminal_output(NULL, NULL);
    (void)mon_session_serve(before);
    mon_session_remove(&s39);
}

/* OPERATOR, SET-AVAILABLE, SET-UNAVAILABLE, typed by SYSTEM on terminal 1 of lane 2 (nd-lang
 * docs/measurements/operator-available-schedule-2026-12-09.md); the clock is pinned at 12.00.00 */
static void operator_available(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("OPERATOR HELLO THERE", NULL, NULL, NL "***12.00.00 TERMINAL      1:" NL "HELLO THERE" NL NL);
    told("OPERATOR  two  spaces ", NULL, NULL, NL "***12.00.00 TERMINAL      1:" NL "TWO  SPACES " NL NL);
    asked("OPERATOR", NULL, NULL, "MESSAGE: ");
    told("OPERATOR", "SET-AVAILABLE", NULL,
         "MESSAGE: SET-AVAILABLE" NL NL "***12.00.00 TERMINAL      1:" NL "SET-AVAILABLE" NL NL);
    told("SET-AVAILABLE", NULL, NULL, NL);
    told("SET-AVAILABLE X", NULL, NULL, NL);
    check(!mon_system()->unavailable, "available");
    asked("SET-UNAVAILABLE", NULL, NULL, "EXTRA TEXT: ");
    told("SET-UNAVAILABLE DOWN FOR MAINT.$AT 11:30$", NULL, NULL, NL);
    check(mon_system()->unavailable && strcmp(mon_system()->unavailable_text, "DOWN FOR MAINT.$AT 11:30$") == 0,
          "SET-UNAVAILABLE: unavailable, the text kept");
    stops("SET-UNAVAILABLE TEMPORARILY CLOSED", NULL);   /* the log-in's text for it: not measured */
    told("SET-AVAILABLE", NULL, NULL, NL);
    check(!mon_system()->unavailable, "SET-AVAILABLE: available again");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
    told("SET-AVAILABLE", NULL, NULL, NL "PROTECTED COMMAND" NL NL);
}

/* CLEAR-DEVICE typed on terminal 1 of lane 2 (nd-lang command files M31A as LANE2 and M31B as SYSTEM,
 * docs/measurements/round31-lane2-2026-12-14.md) */
static void clear_device(void)
{
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    told("CLEAR-DEVICE 3", NULL, NULL, NL "PROTECTED COMMAND" NL NL);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    asked("CLEAR-DEVICE", NULL, NULL, "LOGICAL UNIT NUMBER (OCT): ");
    told("CLEAR-DEVICE", "", NULL, "LOGICAL UNIT NUMBER (OCT): " NL NL "ILLEGAL DEVICE" NL);
    told("CLEAR-DEVICE 3", NULL, NULL, NL "ILLEGAL DEVICE" NL);
    told("CLEAR-DEVICE 3B", NULL, NULL, NL "ILLEGAL DEVICE" NL);
    told("CLEAR-DEVICE 5", NULL, NULL, NL "ILLEGAL DEVICE" NL);
    told("CLEAR-DEVICE 77", NULL, NULL, NL "ILLEGAL DEVICE" NL);
    told("CLEAR-DEVICE 9999", NULL, NULL, NL "NOT OCTAL NUMBER" NL NL);
    told("CLEAR-DEVICE X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    /* HELP as the answer to the question (lane 2, the instruction lane's run ~/insn-lane/pn/S1, session.log
     * 2026-12-23): CR LF, ILLEGAL PARAMETER, CR LF, CR LF, as X. */
    told("CLEAR-DEVICE", "HELP", NULL, "LOGICAL UNIT NUMBER (OCT): HELP" NL NL "ILLEGAL PARAMETER" NL NL);
    stops("CLEAR-DEVICE 22", NULL);   /* a device it clears: not found on lane 2 */
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

/* SCHEDULE typed by SYSTEM on terminal 1 of lane 2 (nd-lang docs/measurements/operator-available-schedule-2026-12-09.md
 * sections 5 and 10, runs OPA2 and OPA3) */
static void schedule(void)
{
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("SCHEDULE", NULL, NULL, NL);
    told("SCHEDULE 503", NULL, NULL, NL);
    told("SCHEDULE 503", NULL, NULL, NL);
    told("SCHEDULE 503B", NULL, NULL, NL);
    told("SCHEDULE 503b", NULL, NULL, NL);
    told("SCHEDULE 77", NULL, NULL, NL);
    told("SCHEDULE 1205", NULL, NULL, NL);
    told("SCHEDULE 767B", NULL, NULL, NL "DEVICE NUMBER OUT OF RANGE" NL);
    told("SCHEDULE 5", NULL, NULL, NL "DEVICE NUMBER OUT OF RANGE" NL);
    told("SCHEDULE 5,503", NULL, NULL, NL "DEVICE NUMBER OUT OF RANGE" NL);
    told("SCHEDULE 503,5", NULL, NULL, NL "DEVICES MUST BE SCHEDULED IN ASCENDING ORDER" NL);
    /* LIST-DEVICE 1205,0 after SCHEDULE 1205: NOT RESERVED */
    check(!mon_system()->reservations[01205].reserved_input, "SCHEDULE 1205 leaves 1205B not reserved");
    stops("SCHEDULE 9999", NULL);   /* not an octal number: ANOTHER DEVICE ALREADY RESERVED once, not understood */
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

/* RTON, RTOFF, ABORT of a passive program (COSPO on lane 2, operator-available-schedule-2026-12-09.md) */
static void rt_on_off(void)
{
    MonRtProgram *p = NULL;
    char why[256] = "";
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    check(mon_rt_declare("COSPO", &p, why, sizeof why) == 0 && p != NULL, "COSPO declared");
    if (p == NULL)
    {
        return;
    }
    told("RTOFF COSPO", NULL, NULL, NL);
    check(p->rt_off, "RTOFF: off");
    told("RTOFF COSPO", NULL, NULL, NL);
    (void)type("LIST-RT-DESCRIPTION COSPO", NULL, NULL, NULL);
    check(strstr(s_out, NL "PASSIVE    ........  ......  ....  ....  .....  .....  RTOFF  ....." NL) == s_out,
          "LIST-RT-DESCRIPTION shows RTOFF");
    told("RTON COSPO", NULL, NULL, NL);
    check(!p->rt_off, "RTON: on");
    told("RTON COSPO", NULL, NULL, NL);
    (void)type("LIST-RT-DESCRIPTION COSPO", NULL, NULL, NULL);
    check(strstr(s_out, NL "PASSIVE    ........  ......  ....  ....  .....  .....  .....  ....." NL) == s_out,
          "LIST-RT-DESCRIPTION without RTOFF");
    asked("RTON", NULL, NULL, "RT-PROGRAM (NAME OR ADDRESS (OCT)): ");
    told("RTON XYZZY", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    told("RTOFF XYZZY", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    stops("RTON 23365", NULL);   /* an address: not measured */
    stops("RTOFF", NULL);        /* RTOFF alone: not measured */
    told("ABORT COSPO", NULL, NULL, NL);
    (void)mon_rt_free("COSPO");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

#define FRIEND_READ(slot, name) NL "FRIEND " #slot " : " name NL "              ACCESS : READ" NL

/* A friend name of 16 characters, as SINTRAN III VSX/500 L took it on lane 2 (MON lane low boot 343, SYSTEM on base8u,
 * WSL ~/mlow-keep/b343-transcript.txt lines 54-125): DELETE-FRIEND USER-ENVIRONMENT with no such friend printed
 * NO SUCH FRIEND; CREATE-FRIEND USER-ENVIRONMENT made friend 1 with READ; DELETE-FRIEND USER-ENVIRONMENT deleted it
 * with nothing printed; CREATE-FRIEND USER-ENVIRONMENT,RW gave READ as for a short name; DELETE-FRIEND USER-ENV (the
 * start of the name) deleted it and the slot stayed free. */
static void friends_long_name(void)
{
    char why[200];
    (void)mon_config_create_user("USER-ENVIRONMENT", why, sizeof why);   /* 051B when an earlier test made it */
    (void)mon_config_create_user("GAMES", why, sizeof why);
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM for the long friend name");
    {
        MonFriendSlot none[MON_FRIEND_SLOTS];
        memset(none, 0, sizeof none);
        check(mon_config_write_friend_slots("SYSTEM", none, why, sizeof why) == 0, "SYSTEM with no friends");
    }
    told("DELETE-FRIEND USER-ENVIRONMENT", NULL, NULL, NL "NO SUCH FRIEND" NL);
    told("CREATE-FRIEND USER-ENVIRONMENT", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL, FRIEND_READ(0, "USER-ENVIRONMENT"));
    told("DELETE-FRIEND USER-ENVIRONMENT", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL, "");
    told("CREATE-FRIEND USER-ENVIRONMENT,RW", NULL, NULL, "");
    told("CREATE-FRIEND GAMES", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL, FRIEND_READ(0, "USER-ENVIRONMENT") FRIEND_READ(1, "GAMES"));
    told("DELETE-FRIEND USER-ENV", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL, FRIEND_READ(1, "GAMES"));
    told("DELETE-FRIEND GAMES", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL, "");
}

/* CREATE-FRIEND, DELETE-FRIEND, SET-FRIEND-ACCESS, LIST-FRIENDS, SET-INITIAL-FRIEND-ACCESS, each case as SINTRAN III
 * VSX/500 L printed it on lane 2 (nd-lang docs/measurements/friends-2026-12-09.md, command files FRA1 as LANE2 and
 * RONNY, FRA2 as SYSTEM and FRX). */
static void friends(void)
{
    static const char *const more[] = {"RONNY", "TEST", "SCRATCH", "BPUN-FILES", "RT", "DOMAIN-USER"};
    char why[200];
    char path[256];
    unsigned tier = 99;
    for (size_t i = 0; i < sizeof more / sizeof more[0]; i++)
    {
        (void)mon_config_create_user(more[i], why, sizeof why);   /* 051B when an earlier test made it */
    }
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 for the friends");
    told("LIST-FRIENDS ,,", NULL, NULL, "");   /* no friends: nothing at all */
    told("LIST-FRIENDS", "", "", "FRIEND NAME: " NL "OUTPUT FILE: " NL);
    asked("CREATE-FRIEND", NULL, NULL, "FRIEND NAME: ");
    told("CREATE-FRIEND", "RONNY", NULL, "FRIEND NAME: RONNY" NL);
    told("CREATE-FRIEND NOSUCH", NULL, NULL, NL "NO SUCH USER NAME IN MAIN DIRECTORY" NL);
    told("CREATE-FRIEND LANE2", NULL, NULL, NL "ATTEMPT TO CREATE YOURSELF AS FRIEND" NL);
    told("CREATE-FRIEND S", NULL, NULL, NL "AMBIGUOUS USER NAME" NL);
    told("CREATE-FRIEND TE", NULL, NULL, "");
    told("CREATE-FRIEND UTILITY,X", NULL, NULL, "");
    told("CREATE-FRIEND SCRATCH", NULL, NULL, "");
    told("CREATE-FRIEND BPUN-FILES", NULL, NULL, "");
    told("CREATE-FRIEND RT", NULL, NULL, "");
    told("CREATE-FRIEND DOMAIN-USER", NULL, NULL, "");
    told("CREATE-FRIEND FLOPPY-USER", NULL, NULL, "");
    told("CREATE-FRIEND RONNY", NULL, NULL, NL "FRIEND ALREADY EXISTS" NL);
    told("CREATE-FRIEND rt", NULL, NULL, NL "FRIEND ALREADY EXISTS" NL);
    told("CREATE-FRIEND SYSTEM", NULL, NULL, NL "ATTEMPT TO CREATE TOO MANY FRIENDS" NL);
    told("LIST-FRIENDS ,,", NULL, NULL,
         FRIEND_READ(0, "RONNY") FRIEND_READ(1, "TEST") FRIEND_READ(2, "UTILITY") FRIEND_READ(3, "SCRATCH")
         FRIEND_READ(4, "BPUN-FILES") FRIEND_READ(5, "RT") FRIEND_READ(6, "DOMAIN-USER") FRIEND_READ(7, "FLOPPY-USER"));
    told("LIST-FRIENDS R,,", NULL, NULL, FRIEND_READ(0, "RONNY") FRIEND_READ(5, "RT"));
    told("LIST-FRIENDS r,TERMINAL", NULL, NULL, FRIEND_READ(0, "RONNY") FRIEND_READ(5, "RT"));
    asked("LIST-FRIENDS R,", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-FRIENDS NOSUCH,,", NULL, NULL, "");
    told("LIST-FRIENDS SYSTEM,,", NULL, NULL, "");
    told("LIST-FRIENDS ,FRL:SYMB", NULL, NULL, NL "NO SUCH FILE NAME" NL);

    told("SET-FRIEND-ACCESS", "TEST", "W",
         "FRIEND NAME: TEST" NL "ACCESS (R,W,A,C,D IN COMBINATIONS OR N): W" NL);
    told("SET-FRIEND-ACCESS TEST,RWACD", NULL, NULL, "");
    told("LIST-FRIENDS TEST,,", NULL, NULL,
         NL "FRIEND 1 : TEST" NL "              ACCESS : READ, WRITE, APPEND, COMMON, DIRECTORY" NL);
    told("SET-FRIEND-ACCESS TEST,", "", NULL, "ACCESS (R,W,A,C,D IN COMBINATIONS OR N): " NL);
    told("LIST-FRIENDS TEST,,", NULL, NULL, NL "FRIEND 1 : TEST" NL "              ACCESS : NONE" NL);
    told("SET-FRIEND-ACCESS TEST,DCA", NULL, NULL, "");
    told("LIST-FRIENDS TEST,,", NULL, NULL,
         NL "FRIEND 1 : TEST" NL "              ACCESS : APPEND, COMMON, DIRECTORY" NL);
    told("SET-FRIEND-ACCESS TEST,X", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("SET-FRIEND-ACCESS TEST,rwa", NULL, NULL, "");
    told("LIST-FRIENDS TEST,,", NULL, NULL,
         NL "FRIEND 1 : TEST" NL "              ACCESS : READ, WRITE, APPEND" NL);
    told("SET-FRIEND-ACCESS TEST,NR", NULL, NULL, "");
    told("LIST-FRIENDS TEST,,", NULL, NULL, NL "FRIEND 1 : TEST" NL "              ACCESS : NONE" NL);
    told("SET-FRIEND-ACCESS TEST,RWAX", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("LIST-FRIENDS TEST,,", NULL, NULL, NL "FRIEND 1 : TEST" NL "              ACCESS : NONE" NL);
    told("SET-FRIEND-ACCESS NOSUCH,R", NULL, NULL, NL "NO SUCH USER NAME" NL);
    told("SET-FRIEND-ACCESS SYSTEM,R", NULL, NULL, NL "NO SUCH FRIEND" NL);
    told("SET-FRIEND-ACCESS R,R", NULL, NULL, NL "AMBIGUOUS USER NAME" NL);
    told("SET-FRIEND-ACCESS SET-FRIEND-ACCESS,R", NULL, NULL, NL "TOO LONG PARAMETER" NL);
    stops("SET-FRIEND-ACCESS TEST,RN", NULL);   /* N after another letter: not measured */

    told("DELETE-FRIEND", "TEST", NULL, "FRIEND NAME: TEST" NL);
    told("DELETE-FRIEND TEST", NULL, NULL, NL "NO SUCH FRIEND" NL);
    told("DELETE-FRIEND NOSUCH", NULL, NULL, NL "NO SUCH USER NAME" NL);
    told("DELETE-FRIEND SYSTEM", NULL, NULL, NL "NO SUCH FRIEND" NL);
    told("DELETE-FRIEND R", NULL, NULL, NL "AMBIGUOUS USER NAME" NL);
    /* the slot stays free; the next friend takes the first free slot */
    told("LIST-FRIENDS ,,", NULL, NULL,
         FRIEND_READ(0, "RONNY") FRIEND_READ(2, "UTILITY") FRIEND_READ(3, "SCRATCH") FRIEND_READ(4, "BPUN-FILES")
         FRIEND_READ(5, "RT") FRIEND_READ(6, "DOMAIN-USER") FRIEND_READ(7, "FLOPPY-USER"));
    told("DELETE-FRIEND RONNY", NULL, NULL, "");
    told("CREATE-FRIEND SYSTEM", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL,
         FRIEND_READ(0, "SYSTEM") FRIEND_READ(2, "UTILITY") FRIEND_READ(3, "SCRATCH") FRIEND_READ(4, "BPUN-FILES")
         FRIEND_READ(5, "RT") FRIEND_READ(6, "DOMAIN-USER") FRIEND_READ(7, "FLOPPY-USER"));
    told("CREATE-FRIEND TEST", NULL, NULL, "");
    told("DELETE-FRIEND SYSTEM", NULL, NULL, "");
    told("CREATE-FRIEND RONNY", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL,
         FRIEND_READ(0, "RONNY") FRIEND_READ(1, "TEST") FRIEND_READ(2, "UTILITY") FRIEND_READ(3, "SCRATCH")
         FRIEND_READ(4, "BPUN-FILES") FRIEND_READ(5, "RT") FRIEND_READ(6, "DOMAIN-USER") FRIEND_READ(7, "FLOPPY-USER"));
    {
        /* the user entry (44B) keeps the free slot as 0: RONNY (made by CREATE-USER, every key of the entry there)
         * with TEST and UTILITY, then TEST deleted */
        uint8_t e[64];
        char list[128];
        check(mon_config_get_friends("LANE2", list, sizeof list) == 1 &&
                  strcmp(list, "RONNY=R,TEST=R,UTILITY=R,SCRATCH=R,BPUN-FILES=R,RT=R,DOMAIN-USER=R,FLOPPY-USER=R") == 0,
              "ndfs.friends in slot order");
        check(mon_session_set_user(NULL, "RONNY") == MON_PASSWORD_OK, "RONNY");
        told("CREATE-FRIEND TEST", NULL, NULL, "");
        told("CREATE-FRIEND UTILITY", NULL, NULL, "");
        check(mon_config_user_entry("RONNY", e, why, sizeof why) == 0 && e[48] == 0201u && e[50] == 0201u &&
                  e[52] == 0u,
              "44B: friend slots 0 and 1 in use, READ");
        told("DELETE-FRIEND TEST", NULL, NULL, "");
        check(mon_config_get_friends("RONNY", list, sizeof list) == 1 && strcmp(list, ",UTILITY=R") == 0,
              "ndfs.friends: an empty item for the free slot");
        check(mon_config_user_entry("RONNY", e, why, sizeof why) == 0 && e[48] == 0u && e[49] == 0u &&
                  e[50] == 0201u && e[51] == 2u,
              "44B: a deleted friend's slot is 0, the next one keeps its place");
        told("DELETE-FRIEND UTILITY", NULL, NULL, "");
        check(mon_config_get_friends("RONNY", list, sizeof list) == 0, "no friends: no ndfs.friends");
        check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2");
    }
    told("SET-INITIAL-FRIEND-ACCESS", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);
    told("SET-INITIAL-FRIEND-ACCESS RW", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL);

    /* RONNY opens LANE2's FA1:DATA (50B access code 1 read, 0 write) (public N, friend RW, own RWACD): friend R reads only, W writes only, N with
     * public R reads nothing (the friend's letters replace public), not a friend public R */
    (void)snprintf(path, sizeof path, "%s/LANE2/FA1.DATA", s_root);
    file("LANE2/FA1.DATA");
    check(mon_rights_set(path, MON_RIGHTS_WORD(0u, 3u, 31u), why, sizeof why) == 0, "FA1:DATA N,RW,RWACD");
    told("SET-FRIEND-ACCESS RONNY,R", NULL, NULL, "");
    told("LIST-FRIENDS RONNY,,", NULL, NULL, FRIEND_READ(0, "RONNY"));
    check(mon_rights_for_user(path, "RONNY", &tier, why, sizeof why) == 0 && tier == MON_RIGHT_R &&
              mon_rights_open_error(1u, tier, -1) == 0 && mon_rights_open_error(0u, tier, -1) == MON_ERR_NOT_WRITE_ACCESS,
          "friend R: read open, write NOT WRITE ACCESS");
    told("SET-FRIEND-ACCESS RONNY,W", NULL, NULL, "");
    check(mon_rights_for_user(path, "RONNY", &tier, why, sizeof why) == 0 && tier == MON_RIGHT_W &&
              mon_rights_open_error(1u, tier, -1) == MON_ERR_NOT_READ_ACCESS && mon_rights_open_error(0u, tier, -1) == 0,
          "friend W: read NOT READ ACCESS, write open");
    told("SET-FRIEND-ACCESS RONNY,N", NULL, NULL, "");
    check(mon_rights_set(path, MON_RIGHTS_WORD(1u, 3u, 31u), why, sizeof why) == 0, "FA1:DATA R,RW,RWACD");
    check(mon_rights_for_user(path, "RONNY", &tier, why, sizeof why) == 0 && tier == 0u &&
              mon_rights_open_error(1u, tier, -1) == MON_ERR_NOT_READ_ACCESS,
          "friend N over public R: NOT READ ACCESS");
    told("DELETE-FRIEND RONNY", NULL, NULL, "");
    check(mon_rights_for_user(path, "RONNY", &tier, why, sizeof why) == 0 && tier == MON_RIGHT_R &&
              mon_rights_open_error(0u, tier, -1) == MON_ERR_NOT_WRITE_ACCESS,
          "no longer a friend: public R");
    (void)remove(path);

    /* SYSTEM: SET-INITIAL-FRIEND-ACCESS sets what the next CREATE-FRIEND of any user gives */
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM for the friends");
    told("CREATE-FRIEND SYSTEM", NULL, NULL, NL "ATTEMPT TO CREATE YOURSELF AS FRIEND" NL);
    told("SET-INITIAL-FRIEND-ACCESS", "RW", NULL, "ACCESS (R,W,A,C,D IN COMBINATIONS OR N): RW" NL);
    told("CREATE-FRIEND RONNY", NULL, NULL, "");
    told("LIST-FRIENDS RONNY,,", NULL, NULL, NL "FRIEND 0 : RONNY" NL "              ACCESS : READ, WRITE" NL);
    told("SET-INITIAL-FRIEND-ACCESS RWACD", NULL, NULL, "");
    {
        /* SINTRAN III keeps the value in memory only: after SET-INITIAL-FRIEND-ACCESS RWACD and a new start of the
         * lane-2 pack, CREATE-FRIEND gave READ again, while the friends, the file access and the default file
         * access were still there (nd-lang docs/measurements/per-user-settings-2026-12-09.md). So it is kept in
         * the system record, which a new start makes again, and never in USERS.JSON. */
        char upath[256], text[8192];
        size_t n;
        FILE* uf;
        (void)snprintf(upath, sizeof upath, "%s/USERS.JSON", s_root);
        uf = fopen(upath, "r");
        n = uf ? fread(text, 1, sizeof text - 1, uf) : 0;
        if (uf) (void)fclose(uf);
        text[n] = 0;
        check(n > 0 && strstr(text, "initial_friend_access") == NULL, "initial friend access not written to USERS.JSON");
        check(mon_system()->initial_friend_access == 31u, "initial friend access RWACD in the system record");
    }
    told("CREATE-FRIEND UTILITY", NULL, NULL, "");
    told("SET-INITIAL-FRIEND-ACCESS", "", NULL, "ACCESS (R,W,A,C,D IN COMBINATIONS OR N): " NL);
    told("CREATE-FRIEND SCRATCH", NULL, NULL, "");
    told("SET-INITIAL-FRIEND-ACCESS X", NULL, NULL, NL "ILLEGAL CHARACTER IN PARAMETER" NL);
    told("SET-INITIAL-FRIEND-ACCESS rwa", NULL, NULL, "");
    told("CREATE-FRIEND BPUN-FILES", NULL, NULL, "");
    told("LIST-FRIENDS ,,", NULL, NULL,
         NL "FRIEND 0 : RONNY" NL "              ACCESS : READ, WRITE" NL
         NL "FRIEND 1 : UTILITY" NL "              ACCESS : READ, WRITE, APPEND, COMMON, DIRECTORY" NL
         NL "FRIEND 2 : SCRATCH" NL "              ACCESS : NONE" NL
         NL "FRIEND 3 : BPUN-FILES" NL "              ACCESS : READ, WRITE, APPEND" NL);
    check(mon_session_set_user(NULL, "ZZ1") == MON_PASSWORD_OK, "ZZ1");
    told("CREATE-FRIEND RONNY", NULL, NULL, "");   /* FRX after SET-INITIAL-FRIEND-ACCESS RWA */
    told("LIST-FRIENDS ,,", NULL, NULL, NL "FRIEND 0 : RONNY" NL "              ACCESS : READ, WRITE, APPEND" NL);
    told("DELETE-FRIEND RONNY", NULL, NULL, "");
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("DELETE-FRIEND RONNY", NULL, NULL, "");
    told("DELETE-FRIEND UTILITY", NULL, NULL, "");
    told("DELETE-FRIEND SCRATCH", NULL, NULL, "");
    told("DELETE-FRIEND BPUN-FILES", NULL, NULL, "");
    mon_system()->initial_friend_access = MON_INITIAL_FRIEND_ACCESS_DEFAULT;   /* as a new start leaves it */
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 after the friends");
}

/* LIST-RT-PROGRAMS, LIST-SERVERS and LIST-RT-ACCOUNT as SYSTEM: the layout of SINTRAN III VSX/500 L (nd-lang
 * docs/measurements/list-rt-commands-2026-12-09.md, command file LRT1 on lane 2), the contents this system's own
 * (owner 2026-12-09); what ndmonlib does not keep stops by name (BUGS.md M106). */
#define LRT_HEAD "  NAME  RT-DESC  PRIOR STATUS    P-REG  T.LEFT  INTERV   ACTUAL SEGM" NL NL
#define LSV_HEAD "    INDEX   START-CODE    PROGRAM    VERSION" NL
static void list_rt_commands(void)
{
    char why[200];
    MonRtProgram *p = NULL;
    MonSystem *sys = mon_system();
    const size_t background = sys->background_rt_count;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM for the RT lists");
    /* the background programs from their time-slicer records (mon_slicer.h): BAK01 is SYSTEM's, it runs the command
     * (READY) at the priority its log-in's start gave (100B = 64; the slicer has not run), no ND-100 program runs so
     * P and the segments are 0; every other BAKnn was never logged in: 64 PASSIVE 0B 0B 0B, as lane 2 printed them
     * (bak corpus fourth 03.out lines 76-99) */
    check(background > 0u, "the background programs are there");
    {
        static char want[160u * (MON_BACKGROUND_MAX + 4u)];
        size_t at = (size_t)snprintf(want, sizeof want, "%s", LRT_HEAD);
        for (size_t i = 0; i < background; i++) {
            const MonRtDescription *rt = &sys->background_rt[i];
            at += (size_t)snprintf(want + at, sizeof want - at, "%8s%7oB     64 %s      0B                    0B      0B" NL,
                                   rt->name, (unsigned)rt->address, i == 0u ? "READY  " : "PASSIVE");
        }
        (void)snprintf(want + at, sizeof want - at, NL);
        told("LIST-RT-PROGRAMS TERMINAL", NULL, NULL, want);
        check(strstr(s_out, "   BAK01  23337B     64 READY        0B                    0B      0B" NL) != NULL,
              "BAK01's line");
        check(strstr(s_out, "   BAK02  23365B     64 PASSIVE      0B                    0B      0B" NL) != NULL,
              "BAK02's line, as lane 2's");
    }
    /* LIST-RT-DESCRIPTION of a background program LIST-RT-PROGRAMS lists: lane 2 boot 191 (~/mlow-keep/b191-session.log,
     * BAK01, BCH01) printed BACKGROUND PROGRAM, the wait state, TIMESLICED and CLASS, LAST STARTED, the registers and
     * the reserved datafields, which are not kept here: it stops by name, never ILLEGAL PARAMETER (BUGS.md M240) */
    stops("LIST-RT-DESCRIPTION BAK01", NULL);
    check(s_n == 0u, "LIST-RT-DESCRIPTION BAK01: nothing printed before the stop");
    stops("LIST-RT-DESCRIPTION BAK02", NULL);
    /* the RT-LOADER's programs alone: the background programs taken away for the test, put back below */
    sys->background_rt_count = 0u;
    told("LIST-RT-PROGRAMS TERMINAL", NULL, NULL, LRT_HEAD NL);
    check(mon_rt_declare("LRTP1", &p, why, sizeof why) == 0, "LRTP1 declared");
    p->actual.priority = 36u;
    p->actual.segment1 = 03u;
    p->actual.segment2 = 01072u;
    p->regs[0] = 042022u;
    p->rt_off = 1;
    told("LIST-RT-PROGRAMS TERMINAL", NULL, NULL,
         LRT_HEAD "   LRTP1 100000B     36 PASSIVE  42022B                 1072B      3B RTOFF" NL NL);
    p->rt_off = 0;
    told("LIST-RT-PROGRAMS TERMINAL", NULL, NULL,
         LRT_HEAD "   LRTP1 100000B     36 PASSIVE  42022B                 1072B      3B" NL NL);
    told("LIST-RT-PROGRAMS TERMINAL,X", NULL, NULL,
         LRT_HEAD "   LRTP1 100000B     36 PASSIVE  42022B                 1072B      3B" NL NL);
    told("LIST-RT-PRO TERMINAL", NULL, NULL,
         LRT_HEAD "   LRTP1 100000B     36 PASSIVE  42022B                 1072B      3B" NL NL);
    asked("LIST-RT-PROGRAMS", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-RT-PROGRAMS", "", NULL,
         "OUTPUT FILE: " NL LRT_HEAD "   LRTP1 100000B     36 PASSIVE  42022B                 1072B      3B" NL NL);
    told("LIST-RT-PROGRAMS NOSUCHFILE", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    told("LIST-RT-PROGRAMS \"LRTX\"", NULL, NULL, NL);
    p->running = 1;
    stops("LIST-RT-PROGRAMS TERMINAL", NULL);   /* READY or W-QUEUE: the queues are not kept */
    check(s_n == 0u, "LIST-RT-PROGRAMS: nothing printed before the stop");
    p->running = 0;
    check(mon_rt_free("LRTP1") == 0, "LRTP1 freed");
    sys->background_rt_count = background;
    /* LIST-SERVERS walks S3CP's server table (106660B), not XMSG's names; this system's table is empty, so the
     * heading and the line end, with or without an XMSG name registered */
    told("LIST-SERVERS TERMINAL", NULL, NULL, LSV_HEAD NL);
    {
        const bool had_kernel = sys->xmsg != NULL;
        if (!had_kernel) mon_xmsg_system_start();
        check(sys->xmsg != NULL, "XMSG kernel for LIST-SERVERS");
        if (sys->xmsg) {
            MonXroutName *n = &mon_xmsg_xrout_names(sys->xmsg)[0];
            const MonXroutName saved = *n;
            n->used = 1u;
            n->len = 6u;
            memcpy(n->name, "LSVSRV", 6u);
            told("LIST-SERVERS TERMINAL", NULL, NULL, LSV_HEAD NL);
            *n = saved;
        }
        if (!had_kernel) mon_xmsg_system_stop();
    }
    told("LIST-SERVERS TERMINAL,X", NULL, NULL, LSV_HEAD NL);
    told("LIST-SERV TERMINAL", NULL, NULL, LSV_HEAD NL);
    asked("LIST-SERVERS", NULL, NULL, "OUTPUT FILE: ");
    told("LIST-SERVERS", "", NULL, "OUTPUT FILE: " NL LSV_HEAD NL);
    told("LIST-SERVERS NOSUCHFILE", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    told("LIST-SERVERS \"LSVX\"", NULL, NULL, NL);
    /* LIST-RT-ACCOUNT opens RTPROJ:DATA (nd-lang list-rt-commands-2026-12-09.md section 3, LRA1 on lane 2): not there,
     * the accounting error framed; there and empty, an empty line; ACCOUNTS:DATA and PROJNAM:DATA change nothing */
    told("LIST-RT-ACCOUNT", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH FILE NAME" NL NL);
    told("LIST-RT-ACCOUNT X,Y", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH FILE NAME" NL NL);
    told("CREATE-FILE ACCOUNTS:DATA,0", NULL, NULL, "");
    told("LIST-RT-ACCOUNT", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH FILE NAME" NL NL);
    told("DELETE-FILE ACCOUNTS:DATA", NULL, NULL, "");
    /* START-RT-ACCOUNT and STOP-RT-ACCOUNT with no RTPROJ:DATA, an empty one (0 pages) and one whose count is 0
     * (nd-lang rt-accounting-2026-12-12.md section 5, ACC3 on lane 2) */
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH FILE NAME" NL NL);
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH FILE NAME" NL NL);
    told("CREATE-FILE RTPROJ:DATA,0", NULL, NULL, "");
    told("LIST-RT-ACCOUNT", NULL, NULL, NL);
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH PAGE" NL NL);
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH PAGE" NL NL);
    {
        static const char zero[24] = {0};
        char path[1024], fwhy[200];
        FILE *rf;
        check(mon_file_host_path("RTPROJ:DATA", "DATA", path, sizeof path, fwhy, sizeof fwhy) == 0,
              "RTPROJ:DATA's path (count 0)");
        rf = fopen(path, "wb");
        check(rf != NULL, "RTPROJ:DATA written (count 0)");
        if (rf != NULL) {
            (void)fwrite(zero, 1, sizeof zero, rf);
            (void)fclose(rf);
        }
    }
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL "NO RT PROJECTS DEFINED" NL);
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL "NO RT PROJECTS DEFINED" NL);
    /* START-RT-ACCOUNT, STOP-RT-ACCOUNT and LIST-RT-ACCOUNT with entries (nd-lang rt-accounting-2026-12-12.md,
     * ACC2 on lane 2): RTPROJ:DATA in the layout of ND-10315B table II, blocks of 12 words, block 0 word 1 the
     * number of the last block */
    {
        static const char blocks[] = "\0\005                      "
                                     "DMASRV  PROJA           "
                                     "DMAFR   PROJECTBBBBBBBBB"
                                     "DMATO   PC              "
                                     "XMFIDO  SYSP            "
                                     "DMALONGNPROJL           ";
        char path[1024], fwhy[200];
        FILE *rf;
        check(mon_file_host_path("RTPROJ:DATA", "DATA", path, sizeof path, fwhy, sizeof fwhy) == 0,
              "RTPROJ:DATA's path");
        rf = fopen(path, "wb");
        check(rf != NULL, "RTPROJ:DATA written");
        if (rf != NULL) {
            (void)fwrite(blocks, 1, 6u * 24u, rf);
            (void)fclose(rf);
        }
        check(sizeof blocks - 1u == 6u * 24u, "six blocks of 24 bytes");
    }
    {
        MonRtProgram *a1 = NULL;
        check(mon_rt_declare("DMASRV", &a1, why, sizeof why) == 0, "DMASRV declared");
        check(mon_rt_declare("DMAFR", &a1, why, sizeof why) == 0, "DMAFR declared");
        check(mon_rt_declare("DMATO", &a1, why, sizeof why) == 0, "DMATO declared");
        check(mon_rt_declare("DMASL", &a1, why, sizeof why) == 0, "DMASL declared");
        check(mon_rt_declare("DMALONGNAME", &a1, why, sizeof why) == 0, "DMALONGNAME declared");
        check(mon_rt_declare("DMASRVXYZ", &a1, why, sizeof why) == 0, "DMASRVXYZ declared");
    }
    /* a name over 8 letters: its first 8 are compared (S3CP 122226B-122243B, 4 words at 122256B) */
    told("START-RT-ACCOUNT DMALONGNAME", NULL, NULL, NL);
    told("STOP-RT-ACCOUNT DMALONGNAME", NULL, NULL, NL);
    told("START-RT-ACCOUNT DMASRVXYZ", NULL, NULL, NL "RT PROG NOT IN FILE" NL);
    told("LIST-RT-ACCOUNT", NULL, NULL, NL);   /* nothing started: only the empty line */
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL);
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL);   /* a second time: the same */
    told("START-RT-ACCOUNT DMAFR", NULL, NULL, NL);
    told("START-RT-ACCOUNT XMFIDO", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);   /* in the file, no RT program here */
    told("START-RT-ACCOUNT NOSUCH", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);
    told("START-RT-ACCOUNT BAK01", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);
    told("START-RT-ACCOUNT DMASL", NULL, NULL, NL "RT PROG NOT IN FILE" NL);
    asked("START-RT-ACCOUNT", NULL, NULL, "RT PROGRAM:");
    told("START-RT-ACCOUNT", "", NULL, "RT PROGRAM:" NL NL "ILLEGAL RT REFERENCE" NL);
    told("LIST-RT-ACCOUNT", NULL, NULL,
         NL "DMASRV     PROJA                DMASRV      0 SECS" NL
            "DMAFR      PROJECTBBBBBBBBB      DMAFR      0 SECS" NL);
    told("LIST-RT-ACCOUNT TERMINAL", NULL, NULL,
         NL "DMASRV     PROJA                DMASRV      0 SECS" NL
            "DMAFR      PROJECTBBBBBBBBB      DMAFR      0 SECS" NL);
    told("STOP-RT-ACCOUNT DMAFR", NULL, NULL, NL);
    told("STOP-RT-ACCOUNT DMAFR", NULL, NULL, NL);   /* again: no message */
    told("STOP-RT-ACCOUNT DMATO", NULL, NULL, NL);   /* never started: no message */
    told("LIST-RT-ACCOUNT", NULL, NULL, NL "DMASRV     PROJA                DMASRV      0 SECS" NL);
    /* STOP-RT-ACCOUNT's messages are START's (ACC3) */
    told("STOP-RT-ACCOUNT XMFIDO", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);
    told("STOP-RT-ACCOUNT NOSUCH", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);
    told("STOP-RT-ACCOUNT BAK01", NULL, NULL, NL "ILLEGAL RT REFERENCE" NL);
    told("STOP-RT-ACCOUNT DMASL", NULL, NULL, NL "RT PROG NOT IN FILE" NL);
    told("STOP-RT-ACCOUNT", "", NULL, "RT PROGRAM:" NL NL "ILLEGAL RT REFERENCE" NL);
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL);
    /* a second parameter is not read: DMASRV is started, DMAFR not (ACC3) */
    told("START-RT-ACCOUNT DMASRV,DMAFR", NULL, NULL, NL);
    told("LIST-RT-ACCOUNT", NULL, NULL, NL "DMASRV     PROJA                DMASRV      0 SECS" NL);
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL);
    /* a file shorter than its count: RFILE of a block inside the last page reads 0 (no name), one past the last
     * page NO SUCH PAGE on the path of a 0-page file (122363B; 117B as measured with MONPO) */
    {
        static const char shortf[] = "\0\120                      "
                                     "DMASRV  PROJA           ";
        char path[1024], fwhy[200];
        FILE *rf;
        check(mon_file_host_path("RTPROJ:DATA", "DATA", path, sizeof path, fwhy, sizeof fwhy) == 0, "path again");
        rf = fopen(path, "wb");
        if (rf != NULL) {
            (void)fwrite(shortf, 1, 2u * 24u, rf);
            (void)fclose(rf);
        }
    }
    told("START-RT-ACCOUNT DMASRV", NULL, NULL, NL);   /* block 1, found before the end */
    told("STOP-RT-ACCOUNT DMASRV", NULL, NULL, NL);
    told("START-RT-ACCOUNT DMAFR", NULL, NULL, NL "RT PROG NOT IN FILE" NL);   /* blocks 2-80 in page 0: zeros */
    {
        /* 4200 bytes, 3 pages, count 300: blocks of 0 up to block 255; block 256 starts at byte 6144, the end of
         * the last page */
        static uint8_t big[4200];
        char path[1024], fwhy[200];
        FILE *rf;
        memset(big, 0, sizeof big);
        big[0] = 1u;
        big[1] = 054u;
        check(mon_file_host_path("RTPROJ:DATA", "DATA", path, sizeof path, fwhy, sizeof fwhy) == 0, "path again");
        rf = fopen(path, "wb");
        if (rf != NULL) {
            (void)fwrite(big, 1, sizeof big, rf);
            (void)fclose(rf);
        }
    }
    told("START-RT-ACCOUNT DMAFR", NULL, NULL, NL "ACCOUNTING ERROR: FILE SYSTEM ERROR:" NL "NO SUCH PAGE" NL NL);
    check(mon_rt_free("DMASRV") == 0 && mon_rt_free("DMAFR") == 0 && mon_rt_free("DMATO") == 0 &&
              mon_rt_free("DMASL") == 0 && mon_rt_free("DMALONGNAME") == 0 && mon_rt_free("DMASRVXYZ") == 0,
          "the accounted programs freed");
    told("DELETE-FILE RTPROJ:DATA", NULL, NULL, "");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 after the RT lists");
}

/* STOP-TERMINAL, each case as SINTRAN III VSX/500 L answered on lane 2 (nd-lang
 * docs/measurements/stop-terminal-2026-12-09.md, command file STT1, as LANE2, RT and SYSTEM on terminal 1; the
 * refusal for a terminal with a user on it: nd-lang docs/measurements/log-in-out-2026-12-02.md section 5, LANE3 and
 * RT). Terminal 36 is a terminal of this test system nobody uses; 5 and 4000 are no terminal. */
static void stop_terminal(void)
{
    static const char *const users[] = {"LANE2", "RT", "SYSTEM"};
    char was[sizeof mon_session()->user];
    char why[200];
    MonSession other;
    (void)snprintf(was, sizeof was, "%s", mon_session()->user);
    for (size_t i = 0; i < sizeof users / sizeof users[0]; i++)
    {
        (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", users[i]);
        told("STOP-TERMINAL 36", NULL, NULL, NL);
        told("STOP-TERMINAL 5", NULL, NULL, NL "NO TERMINAL" NL);
        told("STOP-TERMINAL 4000", NULL, NULL, NL "NO TERMINAL" NL);
        told("STOP-TERMINAL X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
        told("STOP-TERMINAL ,", NULL, NULL, NL "NO TERMINAL" NL);
        told("STOP-TERMINAL", "36", NULL, "TERMINAL NUMBER: 36" NL NL);
    }
    asked("STOP-TERMINAL", NULL, NULL, "TERMINAL NUMBER: ");
    stops("STOP-TERMINAL 1", NULL);   /* SYSTEM on its own terminal: the ESCOFF question, not built */
    stops("STOP-TERMINAL -1", NULL);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "RT");
    told("STOP-TERMINAL 1", NULL, NULL, NL);   /* the own terminal: nothing happens */
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "LANE2");
    told("STOP-TERMINAL 1", NULL, NULL, NL);
    /* a user logged in on terminal 36 */
    mon_session_init(&other);
    other.console = &s_io;
    check(mon_session_add_why(&other, 36u, why, sizeof why) == 36u, "a session on terminal 36");
    told("STOP-TERMINAL 36", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL NL);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "RT");
    told("STOP-TERMINAL 36", NULL, NULL, NL "YOU ARE NOT AUTHORIZED TO DO THIS" NL NL);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    stops("STOP-TERMINAL 36", NULL);   /* SYSTEM logs the user there out: not built */
    mon_session_remove(&other);
    mon_session_end(&other);
    (void)snprintf(mon_session()->user, sizeof mon_session()->user, "%s", was);
}

/* A name on another system in CREATE-FILE and DELETE-FILE (COSMOS User Guide ND-60.163.4 pages 30 and 117, items RF7
 * and RF11 of nd-lang docs/cosmos-coverage.md). On lane 2 every file command took SYSTEM(USER).NAME as a name on
 * another system: with the file-access segments not loaded, CREATE-FILE NOSUCH(SYSTEM)."ABC:SYMB",0 and DELETE-FILE
 * NOSUCH(SYSTEM).ABC:SYMB both printed FILE-ACCESS REENTRANT SEGMENTS NOT LOADED (nd-lang
 * docs/measurements/cosmos-user-commands-lane2-2026-12-09.md section 2). Neither command is built for another system
 * here, so each stops by name; a local refusal such as ILLEGAL CHARACTER IN PARAMETER would be a wrong answer, and no
 * local file may be made or deleted. */
static void remote_names(void)
{
    char path[512];
    struct stat st;
    stops("CREATE-FILE NOSUCH(SYSTEM).\"ABC:SYMB\",0", NULL);
    check(strstr(s_step.why, "another system") != NULL, "CREATE-FILE: the stop names another system");
    (void)snprintf(path, sizeof path, "%s/LANE2/ABC.SYMB", s_root);
    check(stat(path, &st) != 0, "CREATE-FILE of a remote name made no local file");
    stops("CREATE-FILE NOSUCH.\"ABC:SYMB\",0", NULL);
    check(strstr(s_step.why, "another system") != NULL, "CREATE-FILE SYS.NAME: the stop names another system");
    stops("DELETE-FILE NOSUCH(SYSTEM).ABC:SYMB", NULL);
    check(strstr(s_step.why, "another system") != NULL, "DELETE-FILE: the stop names another system");
}

/* A :BPUN as the probes of nd-lang docs/measurements/load-place-goto-2026-12-10.md: the preamble's numbers
 * (six digits each), '!', the block at address, the words, the checksum (the sum of the words, or cks when
 * bad is set) and the action word 0. Its program prints the letter ch (MON 2B) and ends (MON 0B). */
static void bpun(const char *host, const char *preamble, uint16_t address, char ch, bool bad)
{
    const uint16_t w[5] = {(uint16_t)(0170400u | (unsigned char)ch), 0171001u, 0153002u, 0153000u, 0153000u};
    uint16_t sum = 0;
    char path[256];
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs(preamble, f);
    (void)fputc('!', f);
    const uint16_t head[2] = {address, 5u};
    for (int i = 0; i < 2; i++)
    {
        (void)fputc(head[i] >> 8, f);
        (void)fputc(head[i] & 0377, f);
    }
    for (int i = 0; i < 5; i++)
    {
        (void)fputc(w[i] >> 8, f);
        (void)fputc(w[i] & 0377, f);
        sum = (uint16_t)(sum + w[i]);
    }
    if (bad)
    {
        sum = 1u;
    }
    const uint16_t tail[2] = {sum, 0u};
    for (int i = 0; i < 2; i++)
    {
        (void)fputc(tail[i] >> 8, f);
        (void)fputc(tail[i] & 0377, f);
    }
    (void)fclose(f);
}

/* What a MON_COMMAND_BINARY left: words placed at address, and start or not at start_address. */
static void binary(const char *line, const char *a, const char *text, bool place, uint16_t address, bool start,
                   uint16_t start_address)
{
    const int r = type(line, a, NULL, NULL);
    const MonBinary *b = mon_command_binary();
    int ok = r == MON_COMMAND_BINARY && strcmp(s_out, text) == 0 && b != NULL && b->place == place &&
             b->start == start;
    if (ok && place)
    {
        ok = b->address == address && b->count == 5u && b->words != NULL;
    }
    if (ok && start)
    {
        ok = b->start_address == start_address;
    }
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
}

/* LOAD-BINARY, PLACE-BINARY and GOTO-USER as SINTRAN III VSX/500 L answered on lane 2, LANE2 on terminal 1
 * (nd-lang docs/measurements/load-place-goto-2026-12-10.md, command files LBP1 and LBP2). */
static void binary_commands(void)
{
#define PRE(start) NL "001000/" NL "000000" NL "125001" NL start NL "001000"
    bpun("LANE2/LBA.BPUN", PRE("000100"), 0100u, 'A', false);
    bpun("LANE2/LBC.BPUN", PRE("000100"), 0100u, 'C', true);
    bpun("LANE2/LBS.BPUN", PRE("000300"), 0100u, 'S', false);
    bpun("LANE2/LBN.BPUN", NL "001000/" NL "000000" NL "001000", 0100u, 'N', false);
    bpun("LANE2/LB4.BPUN", NL "1000/" NL "000000" NL "125001" NL "100" NL "1000", 0100u, '4', false);
    asked("LOAD-BINARY", NULL, NULL, "FILE NAME: ");
    asked("PLACE-BINARY", NULL, NULL, "FILE NAME: ");
    asked("GOTO-USER", NULL, NULL, "NUMBER (OCT): ");
    told("LOAD-BINARY NOSUCH", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    told("LOAD-BINARY LBA:SYMB", NULL, NULL, NL "NO SUCH FILE NAME" NL NL);
    told("LOAD-BINARY", "", NULL, "FILE NAME: " NL NL "AMBIGUOUS FILE NAME" NL NL);
    told("LOAD-BINARY LBN", NULL, NULL, NL "END OF FILE" NL NL);
    told("LOAD-BINARY LB4", NULL, NULL, NL "END OF FILE" NL NL);   /* four-digit numbers run together */
    binary("LOAD-BINARY LBA", NULL, "", true, 0100u, true, 0100u);
    binary("LOAD-BINARY LBA:BPUN", NULL, "", true, 0100u, true, 0100u);
    binary("LOAD-BINARY LBA X", NULL, "", true, 0100u, true, 0100u);
    binary("LOAD-BINARY", "LBA", "FILE NAME: LBA" NL, true, 0100u, true, 0100u);
    binary("LOAD-BINARY LBS", NULL, "", true, 0100u, true, 0300u);
    binary("LOAD-BINARY LBC", NULL, "CHECKSUM ERROR" NL, true, 0100u, false, 0u);
    /* A name only SYSTEM has: LOAD-BINARY loads SYSTEM's file, as MON 50B's lookup finds it (lane 2: BPUN-FILES
     * typed LOAD-BINARY PED-ENG-J with PED-ENG-J:BPUN only under SYSTEM; the program started, nd-lang app lane
     * run bp53). PLACE-BINARY of such a name was not measured and stops by name. */
    bpun("SYSTEM/LBY.BPUN", PRE("000200"), 0100u, 'Y', false);
    binary("LOAD-BINARY LBY", NULL, "", true, 0100u, true, 0200u);
    /* Another user's file with no read right for the one who types it: NOT READ ACCESS, as MON 50B with access 1
     * refuses it (lane 2 base8, SYSTEM typed LOAD-BINARY (RONNY)FS with FS:BPUN public NONE and SYSTEM no friend:
     * CR LF CR LF NOT READ ACCESS CR LF CR LF @, MON lane low boot 19, 2026-12-25). */
    bpun("UTILITY/LBP.BPUN", PRE("000100"), 0100u, 'P', false);
    write_text("UTILITY/LBP.BPUN.xat", "{\"rights\": 31, \"rights.owner\": \"UTILITY\"}");
    told("LOAD-BINARY (UTILITY)LBP", NULL, NULL, NL "NOT READ ACCESS" NL NL);
    stops("PLACE-BINARY LBY", NULL);
    binary("PLACE-BINARY LBA", NULL, NL, true, 0100u, false, 0u);
    binary("PLACE-BINARY LBA,X", NULL, NL, true, 0100u, false, 0u);
    binary("PLACE-BINARY LBN", NULL, NL, true, 0100u, false, 0u);   /* PLACE reads no preamble */
    binary("PLACE-BINARY LBC", NULL, "CHECKSUM ERROR" NL, true, 0100u, false, 0u);
    binary("GOTO-USER 200", NULL, "", false, 0u, true, 0200u);
    binary("GOTO-USER", "", "NUMBER (OCT): " NL, false, 0u, true, 0200u);   /* the last number */
    binary("GOTO-USER ,", NULL, "", false, 0u, true, 0200u);
    binary("GOTO-USER 300,5", NULL, "", false, 0u, true, 0300u);
    binary("GOTO-USER 200000", NULL, "", false, 0u, true, 0u);
    binary("GOTO-USER -1", NULL, "", false, 0u, true, 0177777u);
    binary("LOAD-BINARY LBS", NULL, "", true, 0100u, true, 0300u);
    binary("GOTO-USER ,", NULL, "", false, 0u, true, 0300u);   /* LOAD-BINARY wrote its start */
    told("GOTO-USER X", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    told("GOTO-USER 8", NULL, NULL, NL "NOT OCTAL NUMBER" NL NL);
    /* Nothing of a log-in wrote the default yet: stops by name (not measured) */
    mon_session()->goto_known = false;
    stops("GOTO-USER ,", NULL);
#undef PRE
}

/* A host that keeps a file the host's own file system does not have (a file on a disc image, as sintranx serves an
 * entered floppy): LANE2's LBV.BPUN is served from the bytes of LBA.BPUN, and listed beside it. */
static const char* virtual_bpun(const char* path, char* real, size_t size) {
    const char* tail = "/LANE2/LBV.BPUN";
    const size_t n = strlen(path), t = strlen(tail);
    if (n < t || strcmp(path + n - t, tail) != 0) return path;
    (void)snprintf(real, size, "%.*s/LANE2/LBA.BPUN", (int)(n - t), path);
    return real;
}
static int vb_stat(void* ctx, const char* path, MonHostStat* out) {
    char real[512];
    return mon_host_files_builtin()->stat(ctx, virtual_bpun(path, real, sizeof real), out);
}
static int vb_open(void* ctx, const char* path, const char* mode, MonHostFile** out) {
    char real[512];
    return mon_host_files_builtin()->open(ctx, virtual_bpun(path, real, sizeof real), mode, out);
}
typedef struct { MonHostListFn fn; void* user; } VbList;
static int vb_name(void* user, const char* name) {
    VbList* l = (VbList*)user;
    const int r = l->fn(l->user, name);
    if (r == 0 && strcmp(name, "LBA.BPUN") == 0) return l->fn(l->user, "LBV.BPUN");
    return r;
}
static int vb_list(void* ctx, const char* dir, MonHostListFn fn, void* user) {
    VbList l = {fn, user};
    return mon_host_files_builtin()->list(ctx, dir, vb_name, &l);
}

/* LOAD-BINARY reads its :BPUN through the host's file entry, as every other read does: a file the host serves that
 * the host's file system has no copy of loads (the application lane, sintranx m10: LOAD-BINARY
 * (ND-10058O:SYSTEM)N10-SIMULA-O from an entered floppy said "not a plain file on the host"). */
static void binary_through_host(void)
{
    static MonDirectoryHost vb;
    vb = *mon_host_files_builtin();
    vb.stat = vb_stat;
    vb.open = vb_open;
    vb.list = vb_list;
    MonHostServices hs = {0};
    hs.directories = &vb;
    mon_host_services_set(&hs);
    binary("LOAD-BINARY LBV", NULL, "", true, 0100u, true, 0100u);
    mon_host_services_set(NULL);
}

/* A :BPUN whose file ends before its block does: the block head says count words, the file holds the first
 * n of the letter program (bpun above) and then, when odd is set, one byte more; no checksum, no action word. */
static void short_bpun(const char *host, const char *preamble, uint16_t address, uint16_t count, char ch, int n,
                       bool odd)
{
    const uint16_t w[5] = {(uint16_t)(0170400u | (unsigned char)ch), 0171001u, 0153002u, 0153000u, 0153000u};
    char path[256];
    (void)snprintf(path, sizeof path, "%s/%s", s_root, host);
    FILE *f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs(preamble, f);
    (void)fputc('!', f);
    const uint16_t head[2] = {address, count};
    for (int i = 0; i < 2; i++)
    {
        (void)fputc(head[i] >> 8, f);
        (void)fputc(head[i] & 0377, f);
    }
    for (int i = 0; i < n; i++)
    {
        (void)fputc(w[i] >> 8, f);
        (void)fputc(w[i] & 0377, f);
    }
    if (odd)
    {
        (void)fputc(1, f);
    }
    (void)fclose(f);
}

/* One short-block command: END OF FILE framed, the n words read placed at 100B, nothing started. */
static void short_block(const char *line, uint32_t n)
{
    const int r = type(line, NULL, NULL, NULL);
    const MonBinary *b = mon_command_binary();
    const int ok = r == MON_COMMAND_BINARY && strcmp(s_out, NL "END OF FILE" NL NL) == 0 && b != NULL && b->place &&
                   !b->start && b->address == 0100u && b->count == n && b->words != NULL &&
                   (b->words[0] & 0377u) != 0u;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, line);
}

/* A :BPUN that ends inside its block or before its checksum, on lane 2 (nd-lang
 * docs/measurements/bpun-short-block-2026-12-14.md, probes LBT LBO LBK LBW): END OF FILE, the words read so
 * far placed, no start; LOAD-BINARY LBT's preamble start 300B is not GOTO-USER's default afterwards (an empty
 * GOTO-USER ran from 100B, the GOTO-USER before it). */
static void binary_short_block(void)
{
#define PRE(start) NL "001000/" NL "000000" NL "125001" NL start NL "001000"
    short_bpun("LANE2/LBT.BPUN", PRE("000300"), 0100u, 020u, 'Y', 5, false);
    short_bpun("LANE2/LBO.BPUN", PRE("000100"), 0100u, 020u, 'O', 5, true);
    short_bpun("LANE2/LBK.BPUN", PRE("000100"), 0100u, 5u, 'K', 5, false);
    short_bpun("LANE2/LBW.BPUN", PRE("000100"), 0100u, 5u, 'W', 3, false);
    binary("GOTO-USER 100", NULL, "", false, 0u, true, 0100u);
    short_block("LOAD-BINARY LBT", 5u);
    binary("GOTO-USER ,", NULL, "", false, 0u, true, 0100u);   /* not LBT's 300B */
    short_block("LOAD-BINARY LBO", 5u);
    short_block("LOAD-BINARY LBK", 5u);
    short_block("LOAD-BINARY LBW", 3u);
    short_block("PLACE-BINARY LBT", 5u);
#undef PRE
}

/* A :BPUN the @ prompt's program look-up found is read as LOAD-BINARY reads it
 * (mon_command_load_binary_path; sintranx BUGS S98). LOAD-BINARY never reads the action word after
 * the checksum (S3CP 071001B-071106B; lane 2 started ACCOUNTS-2183A, DUMPFL-2327A, F32-EXTR-2232B,
 * whose action words are not 0: nd-lang docs/measurements/bpun-start-s98-2026-12-13.md), and a
 * file with no 125001B in its preamble gives END OF FILE (LBN on lane 2). */
static void binary_program(void)
{
#define PRE(start) NL "001000/" NL "000000" NL "125001" NL start NL "001000"
    char path[256];
    bpun("LANE2/LBX.BPUN", PRE("000100"), 0100u, 'X', false);
    (void)snprintf(path, sizeof path, "%s/LANE2/LBX.BPUN", s_root);
    FILE *f = fopen(path, "r+b");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fseek(f, -2L, SEEK_END);
    (void)fputc(046114 >> 8, f); /* DUMPFL-2327A's action word */
    (void)fputc(046114 & 0377, f);
    (void)fclose(f);
    char why[256] = "";
    s_n = 0;
    s_out[0] = '\0';
    int r = mon_command_load_binary_path(path, why, sizeof why);
    const MonBinary *b = mon_command_binary();
    int ok = r == MON_COMMAND_BINARY && s_out[0] == '\0' && b != NULL && b->place && b->address == 0100u &&
             b->count == 5u && b->start && b->start_address == 0100u;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, why);
    }
    check(ok, "a found :BPUN with action word 46114B starts at its preamble's address");
    (void)snprintf(path, sizeof path, "%s/LANE2/LBN.BPUN", s_root);
    s_n = 0;
    s_out[0] = '\0';
    r = mon_command_load_binary_path(path, why, sizeof why);
    ok = r == MON_COMMAND_DONE && strcmp(s_out, NL "END OF FILE" NL NL) == 0 && mon_command_binary() == NULL;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, why);
    }
    check(ok, "a found :BPUN with no 125001B in its preamble: END OF FILE");
    /* A block whose count word is 0 holds 65536 words: BACKUP-SYSTEM-B:BPUN (131096 bytes: 18 of
     * preamble with 125001B and start 0, '!', address 0, count 0, 65536 words, the checksum, no action
     * word) started on lane 2 with LOAD-BINARY (bpun-start-s98-2026-12-13.md). */
    (void)snprintf(path, sizeof path, "%s/LANE2/LBZ.BPUN", s_root);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        exit(2);
    }
    (void)fputs(NL "125001" NL "000000" NL, f);
    (void)fputc('!', f);
    for (int i = 0; i < 4; i++)
    {
        (void)fputc(0, f); /* address 0, count 0 */
    }
    uint16_t sum = 0;
    for (uint32_t i = 0; i < 65536u; i++)
    {
        const uint16_t w = (uint16_t)(i * 3u + 1u);
        (void)fputc(w >> 8, f);
        (void)fputc(w & 0377, f);
        sum = (uint16_t)(sum + w);
    }
    (void)fputc(sum >> 8, f);
    (void)fputc(sum & 0377, f);
    (void)fclose(f);
    s_n = 0;
    s_out[0] = '\0';
    r = mon_command_load_binary_path(path, why, sizeof why);
    b = mon_command_binary();
    ok = r == MON_COMMAND_BINARY && s_out[0] == '\0' && b != NULL && b->count == 65536u && b->words != NULL &&
         b->words[65535] == (uint16_t)(65535u * 3u + 1u) && b->start && b->start_address == 0u;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, why);
    }
    check(ok, "a block with count word 0 holds 65536 words");
    /* A host FIFO named as a :BPUN is refused by name; opened for reading it would wait for a writer
     * for ever (sintranx test_mcp_app.py, PIPE:BPUN). */
    (void)snprintf(path, sizeof path, "%s/LANE2/LBF.BPUN", s_root);
    check(mkfifo(path, 0600) == 0, "made the FIFO");
    s_n = 0;
    s_out[0] = '\0';
    r = mon_command_load_binary_path(path, why, sizeof why);
    ok = r == MON_COMMAND_NOT_SUPPORTED && strstr(why, "not a plain file") != NULL && s_out[0] == '\0';
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, why);
    }
    check(ok, "a FIFO named as a :BPUN is refused by name");
    r = type("LOAD-BINARY LBF", NULL, NULL, NULL);
    ok = r == MON_COMMAND_NOT_SUPPORTED && strstr(s_step.why, "not a plain file") != NULL;
    if (!ok)
    {
        printf("got %d [%s] %s\n", r, s_out, s_step.why);
    }
    check(ok, "LOAD-BINARY of a FIFO is refused by name");
    (void)unlink(path);
#undef PRE
}


/* Object blocks (nd-lang docs/measurements/user-file-limit-2026-12-18.md, lane 2 runs OBL1 and OBL2 as SYSTEM):
 * a user starts with one object block of 256 file entries (USER-STATISTICS: MAXIMUM NUMBER OF FILES : 256); the
 * 257th CREATE-FILE printed ATTEMPT TO CREATE TOO MANY FILES (077B) and made nothing; GIVE-OBJECT-BLOCKS user,1
 * printed nothing and raised the limit to 512; the next file took entry 0 of block 1 (object index 400B). 215B
 * (probe MONOB) then gave for X = 400B that file, with only the entry (0) in its index words 11, 12 and 17 and the
 * block (1) in bits 15-12 of word 14; 247B for 777B (a free entry of a block the user has); 305B for 1000B and
 * 7777B (blocks not given). */
static void count_index(void *arg, const char *name_type, unsigned object_index)
{
    (void)name_type;
    (void)object_index;
    (*(unsigned *)arg)++;
}

/* 216B SetObjectEntry (DWOBJ, L07 006-S3FS 104410B; nd-lang probe M2SOE, MON lane low's boot 41, as SYSTEM): the
 * entry as 215B gives it, back with some words changed. SINTRAN takes words 15B (access), 17B, 23B (times opened),
 * 24B-31B (the three dates) and 34B-35B (bytes less one), and of word 0 bit 020000B; the rest it keeps. A name or
 * type other than the file's: 056B. Kept here: the access, the open count and dates and word 17B (side file). Not
 * keepable, so stopped by name: the bytes, word 0's bit 020000B or 010000B, and a last write date that would turn
 * the header's modified bit (which ndmonlib takes from that date) other than SINTRAN keeps it. */
static uint16_t w16(const uint8_t* e, int w) { return (uint16_t)((e[2 * w] << 8) | e[2 * w + 1]); }
static void p16(uint8_t* e, int w, uint16_t v) { e[2 * w] = (uint8_t)(v >> 8); e[2 * w + 1] = (uint8_t)v; }
static uint16_t s_216_mem[0400];
static uint16_t m216_read(void* cpu, uint16_t addr) { (void)cpu; return s_216_mem[addr & 0377u]; }
static void m216_write(void* cpu, uint16_t addr, uint16_t v) { (void)cpu; s_216_mem[addr & 0377u] = v; }
static void set_object_entry(void)
{
    char why[400];
    uint8_t e[64], n[64], g[64];
    unsigned di = 0, ui = 0, oi = 0;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    told("CREATE-FILE Z216:DATA,0", NULL, NULL, "");
    check(mon_config_get_object_index("SYSTEM", "Z216:DATA", &di, &ui, &oi), "Z216:DATA has an object index");
    check(mon_file_object_entry_at(0, ui, oi, e, why, sizeof why) == 0, "215B of Z216:DATA");
    memcpy(n, e, 64);
    p16(n, 015, (uint16_t)(w16(e, 015) + 1u));   /* access, as M2SOE word 15B: 002367B to 002370B */
    p16(n, 023, (uint16_t)(w16(e, 023) + 1u));   /* times opened */
    p16(n, 025, (uint16_t)(w16(e, 025) + 1u));   /* created, low word */
    p16(n, 027, 1u);                              /* last read 0 0 to 0 1 */
    p16(n, 01, (uint16_t)(w16(e, 01)));           /* the name as it is */
    p16(n, 013, (uint16_t)(w16(e, 013) + 1u));   /* word 13B, not taken by SINTRAN (M2SOE) */
    check(mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) == 0, "M2SOE: 216B of the entry back, changed");
    check(mon_file_object_entry_at(0, ui, oi, g, why, sizeof why) == 0 && w16(g, 015) == w16(n, 015) &&
              w16(g, 023) == w16(n, 023) && w16(g, 024) == w16(n, 024) && w16(g, 025) == w16(n, 025) &&
              w16(g, 026) == 0u && w16(g, 027) == 1u && w16(g, 013) == w16(e, 013) && w16(g, 0) == w16(e, 0),
          "M2SOE: 215B after: access, times opened, created and last read as given; word 13B and word 0 kept");
    memcpy(n, g, 64);
    n[2] = (uint8_t)(n[2] + 1u);
    check(mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) == MON_ERR_NO_SUCH_FILE_NAME,
          "M2SOE 100: 216B with the name changed: 056B");
    memcpy(n, g, 64);
    p16(n, 035, (uint16_t)(w16(g, 035) + 1u));
    check(mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) == MON_FILE_DELETE_STOP && strstr(why, "216B"),
          "216B of another byte count: the host file holds the bytes, stops by name");
    memcpy(n, g, 64);
    p16(n, 031, 1u);
    check(mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) == MON_FILE_DELETE_STOP && strstr(why, "216B"),
          "216B giving a never-written file a write date: SINTRAN keeps the modified bit clear (M2SOE), stops by name");
    check(mon_file_object_entry_at(0, ui, oi, g, why, sizeof why) == 0 && w16(g, 031) == 0u,
          "216B: a stop leaves the entry as it was");
    /* Word 17B (nd-lang probe M2SOF case 17, MON lane low's boot 128, 2026-12-25, as SYSTEM, (SYSTEM)ZQOF:DATA closed):
     * word 17B plus one written back took the skip, and 215B then gave 000017=000001, the one word changed (0 to 1).
     * DWOBJ copies it from the caller (,X 45B). Kept in the side file (MON_XAT_OBJECT_WORD_17_KEY). */
    memcpy(n, g, 64);
    p16(n, 017, (uint16_t)(w16(g, 017) + 1u));
    check(w16(g, 017) == 0u && mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) == 0,
          "M2SOF 17: 216B with word 17B 0 to 1: taken");
    if (w16(g, 017) != 0u || mon_file_set_object_entry_at(0, ui, oi, n, why, sizeof why) != 0) printf("216B: %s\n", why);
    check(mon_file_object_entry_at(0, ui, oi, g, why, sizeof why) == 0 && w16(g, 017) == 1u &&
              memcmp(g, n, 64) == 0,
          "M2SOF 17: 215B after gives word 17B 1, every other word as before");
    /* Through the ND-100 form (M2SOE: A the buffer, T 0, X the object): the skip, and 215B shows the new access */
    {
        MonContext ctx;
        MonNd100 c;
        memcpy(n, g, 64);
        p16(n, 015, (uint16_t)(w16(g, 015) + 1u));
        for (int w = 0; w < 32; w++) s_216_mem[0100 + w] = w16(n, w);
        memset(&ctx, 0, sizeof ctx);
        memset(&c, 0, sizeof c);
        c.read_word = m216_read;
        c.write_word = m216_write;
        c.skip = -1;
        c.a = 0100;
        c.t = (uint16_t)ui;
        c.x = (uint16_t)oi;
        ctx.mon_number = 0216;
        (void)mon_nd100_dispatch(&ctx, &c);
        check(!ctx.halt_requested && c.skip == 1 && mon_file_object_entry_at(0, ui, oi, g, why, sizeof why) == 0 &&
                  w16(g, 015) == w16(n, 015),
              "M2SOE: ND-100 216B, A the buffer, T 0, X the object: skip, and 215B gives the new access");
        if (ctx.halt_requested) printf("216B stopped: %s\n", ctx.halt_reason);
    }
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

static void object_blocks(void)
{
    char line[64], why[300];
    uint8_t e[64];
    unsigned di = 9, ui = 99, oi = 0, blocks = 0;
    int all = 1;
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    check(mon_config_set_unreserved_pages(1000) == 1, "the directory: 1000 pages unreserved");
    told("CREATE-USER OBLK", NULL, NULL, "");
    told("GIVE-USER-SPACE OBLK,10", NULL, NULL, "");
    check(mon_config_get_object_blocks("OBLK", &blocks) == 1 && blocks == 1u,
          "a new user has 1 object block (CREATE-USER; SYSTEM and RONNY on the base pack: 1)");
    check(mon_config_get_object_blocks("LANE2", &blocks) == 1 && blocks == 1u, "a user with no count in USERS.JSON: 1");
    check(mon_session_set_user(NULL, "OBLK") == MON_PASSWORD_OK, "OBLK");
    for (int i = 0; i < 256; i++)
    {
        (void)snprintf(line, sizeof line, "CREATE-FILE F%03d:DATA,0", i);
        if (type(line, NULL, NULL, NULL) != MON_COMMAND_DONE || s_out[0] != '\0')
        {
            printf("got [%s] %s for %s\n", s_out, s_step.why, line);
            all = 0;
            break;
        }
    }
    check(all, "256 files in the one object block: each made, nothing printed (OBL1 F001-F161)");
    told("CREATE-FILE F256:DATA,0", NULL, NULL, NL "ATTEMPT TO CREATE TOO MANY FILES" NL);
    check(!there("OBLK/F256.DATA"), "the 257th file was not made");
    {
        unsigned held = 0;
        check(mon_config_object_index_table("OBLK", count_index, &held) == 1 && held == 256u,
              "the 257th file holds no object index: 256 in USERS.JSON");
    }
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    check(mon_config_get_user_index("OBLK", &di, &ui) && di == 0u, "OBLK's user index");
    check(mon_file_object_entry_at(0, ui, 0400u, e, why, sizeof why) == MON_ERR_OBJECT_INDEX_TOO_LARGE,
          "215B 400B of a user with one block: 305B (MONWH j)");
    told("GIVE-OBJECT-BLOCKS OBLK,1", NULL, NULL, "");
    check(mon_config_get_object_blocks("OBLK", &blocks) == 1 && blocks == 2u, "OBLK has 2 object blocks");
    check(mon_session_set_user(NULL, "OBLK") == MON_PASSWORD_OK, "OBLK");
    told("CREATE-FILE F256:DATA,0", NULL, NULL, "");
    check(mon_config_get_object_index("OBLK", "F256:DATA", &di, &ui, &oi) && oi == 0400u,
          "the file after the give takes entry 0 of block 1: object index 400B");
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    {
        uint8_t a[64];
        const int ra = mon_file_object_entry_at(0, ui, 0377u, a, why, sizeof why);
        const int rb = mon_file_object_entry_at(0, ui, 0400u, e, why, sizeof why);
        const unsigned w11 = (unsigned)((e[22] << 8) | e[23]), w12 = (unsigned)((e[24] << 8) | e[25]);
        const unsigned w17 = (unsigned)((e[34] << 8) | e[35]);
        const unsigned w14 = (unsigned)((e[28] << 8) | e[29]), a14 = (unsigned)((a[28] << 8) | a[29]);
        if (rb != 0) printf("215B 400B: %d %s\n", rb, why);
        check(ra == 0 && rb == 0 && memcmp(&e[2], "F256'", 5) == 0, "215B 400B: the first file of block 1 (MONOB b)");
        check(w11 == (ui << 8) && w12 == (ui << 8) && w17 == (ui << 8),
              "215B 400B: words 11, 12, 17 hold the user and entry 0, not the block (MONOB b)");
        check((w14 >> 12) == 1u && (w14 & 07777u) == (a14 & 07777u) && (a14 >> 12) == 0u,
              "215B 400B: the block (1) in bits 15-12 of word 14; a block-0 file has 0 there (MONOB a, b)");
    }
    check(mon_file_object_entry_at(0, ui, 0777u, e, why, sizeof why) == MON_ERR_OBJECT_ENTRY_NOT_USED,
          "215B 777B: a free entry of a given block, 247B (MONOB e)");
    check(mon_file_object_entry_at(0, ui, 01000u, e, why, sizeof why) == MON_ERR_OBJECT_INDEX_TOO_LARGE,
          "215B 1000B: a block not given, 305B (MONOB f)");
    check(mon_file_object_entry_at(0, ui, 07777u, e, why, sizeof why) == MON_ERR_OBJECT_INDEX_TOO_LARGE,
          "215B 7777B: 305B (MONOB g)");
    check(mon_session_set_user(NULL, "LANE2") == MON_PASSWORD_OK, "LANE2 again");
}

/* ---- mon_command_line: one typed line with its questions, as a host's shell carries it out (the loop
 * nd100x's command_steps and nd500x's run_command_line each had; nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md
 * step D). The host's ask prints the prompt and the echo itself. ---- */
static const char *s_answers[3];
static int s_answer_n;
static char *line_ask(const char *prompt, bool secret, void *ctx)
{
    (void)ctx;
    for (const char *p = prompt; *p; p++)
    {
        put(NULL, *p);
    }
    const char *a = s_answer_n < 3 ? s_answers[s_answer_n] : NULL;
    if (a == NULL)
    {
        return NULL;
    }
    s_answer_n++;
    for (const char *p = a; *p && !secret; p++)
    {
        put(NULL, *p);
    }
    put(NULL, '\r');
    put(NULL, '\n');
    return strdup(a);
}

static void command_line_loop(void)
{
    MonCommandStep step;
    ConsoleIO *const before = mon_file_table_get_console();
    /* the same line and answers through type() (this file's own loop) and through mon_command_line */
    static const char *const lines[][3] = {{"CREATE-FILE", "MCL1:DATA", "0"}, {"DELETE-FILE", "MCL1:DATA", NULL}};
    for (size_t k = 0; k < sizeof lines / sizeof lines[0]; k++)
    {
        const int r1 = type(lines[k][0], lines[k][1], lines[k][2], NULL);
        char want[sizeof s_out];
        (void)snprintf(want, sizeof want, "%s", s_out);
        if (k == 0)
        {
            (void)type("DELETE-FILE", "MCL1:DATA", NULL, NULL); /* the file away again for the second way */
        }
        s_n = 0;
        s_out[0] = '\0';
        s_answers[0] = lines[k][1];
        s_answers[1] = lines[k][2];
        s_answers[2] = NULL;
        s_answer_n = 0;
        if (k == 1)
        {
            (void)type("CREATE-FILE", "MCL1:DATA", "0", NULL);
            s_n = 0;
            s_out[0] = '\0';
        }
        const int r = mon_command_line(lines[k][0], own, OWN, &s_io, line_ask, NULL, stdout, &step);
        char what[160];
        (void)snprintf(what, sizeof what, "mon_command_line: %s with its answers, as this file's own loop gives it",
                       lines[k][0]);
        if (r != r1 || strcmp(s_out, want) != 0)
        {
            printf("got %d [%s]\nwant %d [%s]\n", r, s_out, r1, want);
        }
        check(r == r1 && strcmp(s_out, want) == 0 && want[0] != '\0', what);
    }
    check(mon_file_table_get_console() == before, "mon_command_line: the console before is put back");
    s_n = 0;
    s_out[0] = '\0';
    s_answers[0] = NULL;
    s_answer_n = 0;
    int r = mon_command_line("CREATE-FILE", own, OWN, &s_io, line_ask, NULL, stdout, &step);
    check(r == MON_COMMAND_DONE && step.command == NULL && mon_command_answer("X", &step) == MON_COMMAND_NOT_SUPPORTED,
          "mon_command_line: no answer (the input ended): the question is dropped, DONE, no command");
    r = mon_command_line("EXIT", own, OWN, &s_io, line_ask, NULL, stdout, &step);
    check(r == MON_COMMAND_HOST && step.own_index == 1u, "mon_command_line: the host's own command");
}

/* ---- mon_mode_shell_next: the lines of the MODE jobs one at a time, as a shell with a flat loop takes them
 * (nd100x's job loop; nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md step D). The same jobs give the same
 * output files as job_line, which runs a job inside a job by calling itself. ---- */
static void slurp(const char *rel, char *out, size_t max)
{
    char path[256];
    size_t n = 0;
    (void)snprintf(path, sizeof path, "%s/%s", s_root, rel);
    FILE *f = fopen(path, "rb");
    if (f != NULL)
    {
        n = fread(out, 1, max - 1u, f);
        (void)fclose(f);
    }
    out[n] = '\0';
}

static int flat_line(const char *line)
{
    int r = mon_command_begin(line, own, OWN, &s_step);
    while (r == MON_COMMAND_ASK && mon_mode_running())
    {
        char *answer = mon_mode_question(s_step.prompt);
        if (answer == NULL)
        {
            mon_command_cancel();
            return MON_COMMAND_NOT_SUPPORTED;
        }
        r = mon_command_answer(answer, &s_step);
        free(answer);
    }
    return r;
}

static void mode_shell_next(void)
{
    static const char *const jobs[][3] = {
        {"MMN", "SNR", "SNF"}, /* a job inside a job */
        {"MMB", "SBR", "SBF"}, /* a MODE in the job that is refused: the job is aborted */
        {"MMA", "SAR", "SAF"}, /* an illegal command: aborted */
    };
    for (size_t i = 0; i < sizeof jobs / sizeof jobs[0]; i++)
    {
        char line[128], ref[2048], got[2048], name[64];
        (void)snprintf(line, sizeof line, "MODE %s,\"%s\"", jobs[i][0], jobs[i][1]);
        (void)job_line(line); /* the reference; what reaches the terminal is not compared here */
        ConsoleIO *const before = mon_file_table_get_console();
        (void)snprintf(line, sizeof line, "MODE %s,\"%s\"", jobs[i][0], jobs[i][2]);
        int r = flat_line(line);
        char next[256];
        int lines = 0;
        while (r == MON_COMMAND_MODE && mon_mode_shell_next(next, sizeof next, before, stdout) == 1)
        {
            lines++;
            (void)flat_line(next);
        }
        (void)snprintf(name, sizeof name, "LANE2/%s.SYMB", jobs[i][1]);
        slurp(name, ref, sizeof ref);
        (void)snprintf(name, sizeof name, "LANE2/%s.SYMB", jobs[i][2]);
        slurp(name, got, sizeof got);
        (void)snprintf(line, sizeof line, "mon_mode_shell_next: MODE %s gives the output job_line gives", jobs[i][0]);
        if (strcmp(ref, got) != 0)
        {
            printf("want [%s]\ngot  [%s]\n", ref, got);
        }
        check(r == MON_COMMAND_MODE && lines > 0 && ref[0] != '\0' && strcmp(ref, got) == 0 && !mon_mode_running(), line);
        check(mon_file_table_get_console() == before, "mon_mode_shell_next: the console after the last job is the one given");
    }
}

/* DEFINE-, NEXT-, LIST-, ENABLE- and DISABLE-TERMINATION-HANDLING at the @ prompt as SYSTEM (nd-lang command files
 * TRM1 and TRM2, docs/measurements/termination-handling-lane2-2026-12-20.md, lane 2). */
static void termination(void)
{
    MonSystem *const sys = mon_system();
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    sys->term_count = 0;
    mon_session()->bg_term = 0;
    asked("DEFINE-TERMINATION-HANDLING", NULL, NULL, "RT OR BACKGROUND? ");
    told("DEFINE-TERMINATION-HANDLING", "DEFINE-TERMINATION-HANDLING B", NULL,
         "RT OR BACKGROUND? DEFINE-TERMINATION-HANDLING B" NL NL);
    told("DEFINE-TERMINATION-HANDLING B,", NULL, NULL, NL);
    told("DEFINE-TERMINATION-HANDLING XYZ,LIST-FILES HELLO", NULL, NULL, NL);
    check(sys->term_count == 0, "nothing defined by B, or XYZ");
    told("LIST-TERMINATION-HANDLING B", "", NULL, "OUTPUT FILE: " NL NL NL "NO TERMINATION DEFINED!" NL NL);
    /* Lane 2, MON lane low's boot 170 (row MLB170, SYSTEM, base8, nothing defined; ~/mlow-keep/b170-session.log):
     * ,B,, (the UE installer's form) and B,TERMINAL at @ printed CR LF CR LF NO TERMINATION DEFINED! CR LF CR LF after
     * the echo, asking nothing; no parameter asked "RT OR BACKGROUND? ". What an answer to that question does was
     * not measured (the row typed none), so it stops by name. */
    told("LIST-TERMINATION-HANDLING,B,,", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    told("LIST-TERMINATION-HANDLING B,TERMINAL", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    asked("LIST-TERMINATION-HANDLING", NULL, NULL, "RT OR BACKGROUND? ");
    stops("LIST-TERMINATION-HANDLING", "B");
    /* OUTPUT FILE: answered with a file (nd-lang command files mlu and mlt, lane 2, SYSTEM, 2026-12-23): a file there
     * and a new one in quotes got the 29 bytes of the list, and nothing more than an empty line was printed; a file
     * not there: NO SUCH FILE NAME and an empty line */
    file("SYSTEM/LTA1.DATA");
    told("LIST-TERMINATION-HANDLING BACKGROUND", "LTA1:DATA", NULL, "OUTPUT FILE: LTA1:DATA" NL NL);
    told("LIST-TERMINATION-HANDLING BACKGROUND", "\"LTA3:DATA\"", NULL, "OUTPUT FILE: \"LTA3:DATA\"" NL NL);
    told("LIST-TERMINATION-HANDLING BACKGROUND", "LTA2:DATA", NULL,
         "OUTPUT FILE: LTA2:DATA" NL NL "NO SUCH FILE NAME" NL NL);
    {
        struct stat st1, st3;
        char h1[256], h3[256];
        (void)snprintf(h1, sizeof h1, "%s/SYSTEM/LTA1.DATA", s_root);
        (void)snprintf(h3, sizeof h3, "%s/SYSTEM/LTA3.DATA", s_root);
        check(stat(h1, &st1) == 0 && st1.st_size == 29 && stat(h3, &st3) == 0 && st3.st_size == 29,
              "mlu, mlt: LTA1:DATA and LTA3:DATA hold the 29 bytes");
    }
    /* The file on the command line at @ (MON lane high's row MHR35, lane-2 boot 436, SYSTEM on base8, nothing
     * defined; WSL ~/mlow-keep/b436-transcript.txt and the files taken off the pack, b436-get): B,"ZQTH1:TEMP" made
     * the file and B,ZQTH2:TEMP, a file there holding 300 bytes, was cut to the same 29 bytes (CR LF CR LF NO
     * TERMINATION DEFINED! CR LF, even parity); each printed one empty line after the echo, asking nothing. */
    {
        char h2[256], h1[256];
        struct stat st1, st2;
        (void)snprintf(h2, sizeof h2, "%s/SYSTEM/ZQTH2.TEMP", s_root);
        (void)snprintf(h1, sizeof h1, "%s/SYSTEM/ZQTH1.TEMP", s_root);
        FILE* fp = fopen(h2, "wb");
        check(fp != NULL, "MHR35: ZQTH2:TEMP made with 300 bytes");
        if (fp) {
            for (int i = 0; i < 300; i++) (void)fputc('X', fp);
            (void)fclose(fp);
        }
        told("LIST-TERMINATION-HANDLING,B,\"ZQTH1:TEMP\"", NULL, NULL, NL);
        told("LIST-TERMINATION-HANDLING,B,ZQTH2:TEMP", NULL, NULL, NL);
        check(stat(h1, &st1) == 0 && st1.st_size == 29 && stat(h2, &st2) == 0 && st2.st_size == 29,
              "MHR35 (boot 436): ZQTH1:TEMP new and ZQTH2:TEMP (300 bytes) each hold the 29 bytes");
        (void)unlink(h1);
        (void)unlink(h2);
    }
    told("ENABLE-TERMINATION-HANDLING,B,,,", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    /* Five parameters, the fifth empty, with nothing defined: the same text (lane 2, lane B 2026-12-22, probe METH
     * through 70B and typed at @; MON lane high's stop in 210733C00-IN) */
    told("ENABLE-TERMINATION-HANDLING,B,,,,", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    /* The third parameter spelled out (lane 2 boot 627, row MHR-RTWS0, SYSTEM on terminal 1; the SIBAS E10 installer's
     * mode file has BACKGROUND,36D,USER-BREAK): with nothing defined, the same text as B,,U. */
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,USER-BREAK", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    /* Lane 2 boot 690 (row MHR-ETHN, SYSTEM on terminal 1, nobody on terminal 36): a terminal number with a D at the
     * end is decimal; with nothing defined, the own terminal (1D) and terminal 36D gave the same text. */
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,1D,USER-BREAK", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,36D,USER-BREAK", NULL, NULL, NL NL "NO TERMINATION DEFINED!" NL NL);
    told("DEFINE-TERMINATION-HANDLING,B,LIST-FILES HELLO", NULL, NULL, NL);
    /* Boot 627 with the termination defined: USER-BREAK and US as U, FATAL-ERROR as F (the L07 S3CP keyword table at
     * 037025B holds USER-BREAK and FATAL-ERROR). Other abbreviations were not measured and stop by name. */
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,USER-BREAK", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 1u, "boot 627: ENABLE BACKGROUND,,USER-BREAK: user break on");
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,FATAL-ERROR", NULL, NULL, NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 2u, "boot 627: ENABLE BACKGROUND,,FATAL-ERROR: fatal error on");
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,US", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 1u, "boot 627: ENABLE BACKGROUND,,US: user break on");
    mon_session()->bg_term = 0;
    stops("ENABLE-TERMINATION-HANDLING BACKGROUND,,FA", NULL);
    told("LIST-TERMINATION-HANDLING B", "", NULL, "OUTPUT FILE: " NL NL NL "LIST-FILES HELLO" NL);
    told("NEXT-TERMINATION-COMMAND LIST-FILES TEST", NULL, NULL, NL);
    told("LIST-TERMINATION-HANDLING B", "", NULL, "OUTPUT FILE: " NL NL NL "LIST-FILES HELLO" NL "LIST-FILES TEST" NL);
    told("ENABLE-TERMINATION-HANDLING,B,,,", NULL, NULL,
         NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 3u, "ENABLE ,B,,,: user break and fatal error on");
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING B,,", NULL, NULL,
         NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING B,,U", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 1u, "ENABLE B,,U: user break on");
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING B,,F", NULL, NULL, NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 2u, "ENABLE B,,F: fatal error on");
    /* With a termination defined, parameters after the third are not looked at: BACKGROUND,,,,, (the SIBAS MODE
     * job's line), ,B,,,, and BACKGROUND,,,,,U each printed both ENABLED lines (lane 2, nd-lang command file METF,
     * MON lane low 2026-12-23). */
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,,,,", NULL, NULL,
         NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 3u, "ENABLE BACKGROUND,,,,,: user break and fatal error on");
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING,B,,,,", NULL, NULL,
         NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,,,,,U", NULL, NULL,
         NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 3u, "ENABLE BACKGROUND,,,,,U: the U in the sixth place is not looked at");
    /* Boot 690 with the termination defined: 1D and 1 are the own terminal; 3777D, no terminal, NO BACKGROUND PROGRAM
     * DEFINED! with no empty line before; DISABLE of the own terminal printed a DISABLED line for each kind named,
     * both for BACKGROUND,, (whether or not it was on). Terminals 36 and 36D (no session there) printed USER-BREAK
     * TERMINATION ENABLED, but where that terminal's setting is kept is not modelled: they stop by name (BUGS M256). */
    mon_session()->bg_term = 0;
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,1D,USER-BREAK", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 1u, "boot 690: ENABLE BACKGROUND,1D,USER-BREAK: user break on");
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,1,USER-BREAK", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,1D,FATAL-ERROR", NULL, NULL, NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
    check(mon_session()->bg_term == 3u, "boot 690: ENABLE BACKGROUND,1D,FATAL-ERROR: fatal error on too");
    stops("ENABLE-TERMINATION-HANDLING BACKGROUND,36,USER-BREAK", NULL);
    stops("ENABLE-TERMINATION-HANDLING BACKGROUND,36D,USER-BREAK", NULL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,3777D,USER-BREAK", NULL, NULL, "NO BACKGROUND PROGRAM DEFINED!" NL NL);
    /* Boot 710 (row MHR-ETHB, the same set-up): a number with no ending or D is decimal, one with B octal. 1B is the
     * own terminal; 8, 17 (21B) and 15B (13B) are no terminal and printed NO BACKGROUND PROGRAM DEFINED!; 39, 47, 15
     * and 17B (terminals 47B, 57B, 17B, 17B, nobody on them) printed USER-BREAK TERMINATION ENABLED, which stops by
     * name as 36D does (BUGS M256). */
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,1B,USER-BREAK", NULL, NULL, NL "USER-BREAK TERMINATION ENABLED" NL NL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,8,USER-BREAK", NULL, NULL, "NO BACKGROUND PROGRAM DEFINED!" NL NL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,17,USER-BREAK", NULL, NULL, "NO BACKGROUND PROGRAM DEFINED!" NL NL);
    told("ENABLE-TERMINATION-HANDLING BACKGROUND,15B,USER-BREAK", NULL, NULL, "NO BACKGROUND PROGRAM DEFINED!" NL NL);
    stops("ENABLE-TERMINATION-HANDLING BACKGROUND,17B,USER-BREAK", NULL);
    stops("ENABLE-TERMINATION-HANDLING BACKGROUND,39,USER-BREAK", NULL);
    told("DISABLE-TERMINATION-HANDLING BACKGROUND,1D,USER-BREAK", NULL, NULL, NL "USER-BREAK TERMINATION DISABLED" NL NL);
    check(mon_session()->bg_term == 2u, "boot 690: DISABLE BACKGROUND,1D,USER-BREAK: user break off");
    told("DISABLE-TERMINATION-HANDLING BACKGROUND,,", NULL, NULL,
         NL "USER-BREAK TERMINATION DISABLED" NL NL "FATAL-ERROR TERMINATION DISABLED" NL NL);
    check(mon_session()->bg_term == 0u, "boot 690: DISABLE BACKGROUND,,: both off");
    stops("DISABLE-TERMINATION-HANDLING B,", NULL);
    told("DEFINE-TERMINATION-HANDLING,B,UE-INSTALL-C ?/CONT", NULL, NULL, NL);
    told("LIST-TERMINATION-HANDLING B", "", NULL, "OUTPUT FILE: " NL NL NL "UE-INSTALL-C ?/CONT" NL);
    told("DEFINE-TERMINATION-HANDLING RT,", NULL, NULL, NL);
    told("DEFINE-TERMINATION-HANDLING RT,HELLO", NULL, NULL, NL "ILLEGAL PARAMETER" NL NL);
    told("LIST-TERMINATION-HANDLING RT", "", NULL, "OUTPUT FILE: " NL NL NL "NO TERMINATION DEFINED!" NL NL);
    /* The UE installer's abort path (nd-lang probe DTH and command files UEN2, UEN3, docs/measurements/
     * user-entry-16-characters-lane2-2026-12-21.md section 3): DEFINE-TERMINATION-HANDLING,B,NO TERMINATION DEFINED!
     * stores the whole text after the second comma, blanks and ! included, as the one command, at @ and through 70B
     * alike. Through 70B nothing is printed and the return is at P+1. ENABLE then prints the two ENABLED lines. A
     * later DEFINE replaces it. What SINTRAN does when it runs this text after a user break was not measured. */
    sys->term_count = 0;
    told("DEFINE-TERMINATION-HANDLING,B,NO TERMINATION DEFINED!", NULL, NULL, NL);
    check(sys->term_count == 1u && strcmp(sys->term_commands[0], "NO TERMINATION DEFINED!") == 0,
          "@ DEFINE ,B,NO TERMINATION DEFINED!: the text is the one command (UEN3)");
    told("DEFINE-TERMINATION-HANDLING,B,QQ TERMINATION DEFINED!", NULL, NULL, NL);
    told("LIST-TERMINATION-HANDLING B", "", NULL,
         "OUTPUT FILE: " NL NL NL "QQ TERMINATION DEFINED!" NL);
    sys->term_count = 0;
    {
        const MonCommandFn fn =
            mon_command_at_door("DEFINE-TERMINATION-HANDLING", MON_DOOR_70B_ND100);
        char why[200] = "";
        check(fn != NULL, "DEFINE-TERMINATION-HANDLING has a 70B door");
        if (fn)
        {
            s_n = 0;
            s_out[0] = '\0';
            check(fn(",B,NO TERMINATION DEFINED!", why, sizeof why) == MON_COMMAND_DONE &&
                      s_n == 0 && sys->term_count == 1u &&
                      strcmp(sys->term_commands[0], "NO TERMINATION DEFINED!") == 0,
                  "70B DEFINE ,B,NO TERMINATION DEFINED!: nothing printed, the text stored (DTH, "
                  "UEN2)");
            told("ENABLE-TERMINATION-HANDLING,B,,,", NULL, NULL,
                 NL "USER-BREAK TERMINATION ENABLED" NL NL "FATAL-ERROR TERMINATION ENABLED" NL NL);
            mon_session()->bg_term = 0;
            check(fn(",RT,HELLO", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && why[0],
                  "70B DEFINE RT: not measured, stops by name");
            /* Spaces as the separators and BACKGROUND in full, the SIBAS installer's line (INST-SIB-100-F02 through
             * 317B and 70B). Lane B 2026-12-23 (nd-lang command file MDTB, typed as SYSTEM; typed and 70B behave the
             * same, UEN2 and UEN3): LIST-TERMINATION-HANDLING then listed "(SYSTEM)INST-SIB-100-F02:PROG ?/CONT",
             * and after "B QQ  X,Y" it listed "QQ  X,Y", the inner blanks and comma kept. */
            sys->term_count = 0;
            s_n = 0;
            s_out[0] = '\0';
            check(fn(" BACKGROUND (SYSTEM)INST-SIB-100-F02:PROG ?/CONT", why, sizeof why) == MON_COMMAND_DONE &&
                      s_n == 0 && sys->term_count == 1u &&
                      strcmp(sys->term_commands[0], "(SYSTEM)INST-SIB-100-F02:PROG ?/CONT") == 0,
                  "70B DEFINE BACKGROUND <command> with spaces: nothing printed, the command stored (MDTB)");
            check(fn(" B QQ  X,Y", why, sizeof why) == MON_COMMAND_DONE && s_n == 0 && sys->term_count == 1u &&
                      strcmp(sys->term_commands[0], "QQ  X,Y") == 0,
                  "70B DEFINE B QQ  X,Y: the rest of the line is the command (MDTB)");
            /* RG text 69, "DEFINE-TERMINATION-HANDLING,B," with no command, as SYSTEM with none defined (nd-lang probe
             * TDH, MON lane low boot 3, lane 2, WSL ~/mlow-b3/run): P+1, nothing printed, and LIST-TERMINATION-HANDLING
             * said NO TERMINATION DEFINED! before and after. With one defined it was not measured and stops by name. */
            sys->term_count = 0;
            s_n = 0;
            s_out[0] = '\0';
            check(fn(",B,", why, sizeof why) == MON_COMMAND_DONE && s_n == 0 && sys->term_count == 0u,
                  "70B DEFINE ,B, with no command and none defined: nothing printed, nothing defined (TDH)");
            /* With one defined (MON lane low boot 4, lane 2 as SYSTEM, WSL ~/mlow-b4/run: DEFINE-TERMINATION-HANDLING,
             * B,LIST-FILES HELLO at @, then TDH): P+1, nothing printed, and LIST-TERMINATION-HANDLING then said NO
             * TERMINATION DEFINED!, so the empty form takes the defined command away. */
            sys->term_count = 1u;
            snprintf(sys->term_commands[0], sizeof sys->term_commands[0], "%s", "LIST-FILES HELLO");
            s_n = 0;
            s_out[0] = '\0';
            check(fn(",B,", why, sizeof why) == MON_COMMAND_DONE && s_n == 0 && sys->term_count == 0u,
                  "70B DEFINE ,B, with no command and one defined: nothing printed, the command removed (boot 4)");
        }
    }
    sys->term_count = 0;
    mon_session()->bg_term = 0;
}

/* The termination commands at the end of a MODE job (ndmonlib BUGS M172; nd-lang probe MTRX and command file TRM3,
 * docs/measurements/termination-handling-lane2-2026-12-20.md section 7): a job holding
 * @DEFINE-TERMINATION-HANDLING,B,DATCL and @ENABLE-TERMINATION-HANDLING,B,,, ran DATCL on the terminal after its
 * last line, each time it was run, and when a program had started it through 70B. */
static void termination_after_job(void)
{
    MonSystem *const sys = mon_system();
    check(mon_session_set_user(NULL, "SYSTEM") == MON_PASSWORD_OK, "SYSTEM");
    sys->term_count = 0;
    mon_session()->bg_term = 0;
    file_with("SYSTEM/MTR.MODE",
              "@DEFINE-TERMINATION-HANDLING,B,DATCL\r\n@ENABLE-TERMINATION-HANDLING,B,,,\r\n");
    ConsoleIO *const before = mon_file_table_get_console();
    int r = flat_line("MODE MTR,\"MTRO\"");
    char next[256];
    char last[256] = "";
    int after = 0;
    while (r == MON_COMMAND_MODE && mon_mode_shell_next(next, sizeof next, before, stdout) == 1)
    {
        if (!mon_mode_running())
        {
            after++;
            (void)snprintf(last, sizeof last, "%s", next);
        }
        (void)flat_line(next);
    }
    check(after == 1 && strcmp(last, "DATCL") == 0,
          "the job's end gives its termination command, DATCL, once");
    check(mon_mode_shell_next(next, sizeof next, before, stdout) == 0, "then nothing more");
    check(mon_file_table_get_console() == before, "the termination command runs on the terminal");
    sys->term_count = 0;
    mon_session()->bg_term = 0;
}

/* Writes a SEGMENTS.JSON of `count` segments SG0.. numbered from 132B, in place of the test's own (put back after). */
static void write_segments(unsigned count, unsigned first) {
    char path[sizeof s_root + 32];
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", s_root);
    FILE* f = fopen(path, "w");
    if (!f) return;
    fputs("{\"first_free\": 90, \"segments\": [", f);
    for (unsigned i = 0; i < count; i++)
        fprintf(f, "%s{\"name\": \"SG%u\", \"number\": %u, \"file\": \"\"}", i ? ", " : "", i, first + i);
    fputs("], \"reentrant\": []}", f);
    fclose(f);
}

/* The segment table holds as many segments as SINTRAN III's: SGMAX (DPIT 004015B) is the highest segment number, 3261B
 * (1713) on the live L07 system (NDInsight SINTRAN/OS/22-READING-RT-AND-SEGMENT-TABLES-FROM-MEMORY.md 3.1). The lane-2
 * pack wp1w-dsid-rg names 111 segments; WP-PRINT-N09's 322B for WPMAINN, the 98th, answered "no such segment" when the
 * table kept 64 (instruction lane, sintranx m10). A file SINTRAN could not hold stops by name, never in part. */
static void segment_table_size(void) {
    char path[sizeof s_root + 32], kept[sizeof s_root + 40];
    snprintf(path, sizeof path, "%s/SEGMENTS.JSON", s_root);
    snprintf(kept, sizeof kept, "%s/SEGMENTS.KEPT", s_root);
    const bool had = rename(path, kept) == 0;
    write_segments(111u, 0132u);
    mon_segments_forget();
    check(mon_segment_number_sixbit("SG110", 5) == 0132 + 110, "322B finds the 111th segment of SEGMENTS.JSON");
    check(mon_segment_number("SG97", 4) == 0132 + 97, "the 98th segment is found by its name");
    check(mon_segments_problem() == NULL, "111 segments: the table took the whole file");
    write_segments(2u, 03261u);   /* 3261B is SGMAX, 3262B is past it */
    mon_segments_forget();
    check(mon_segment_number("SG0", 3) == MON_SEGMENT_TABLE_NOT_READ && mon_segments_problem() != NULL &&
              strstr(mon_segments_problem(), "3262B") != NULL,
          "a segment number past SGMAX: the table is not read, the lookup says so by name");
    write_segments(MON_SEGMENTS_MAX + 1u, 2u);
    mon_segments_forget();
    check(mon_segment_number_sixbit("SG0", 3) == MON_SEGMENT_TABLE_NOT_READ && mon_segments_problem() != NULL,
          "more segments than SINTRAN III's table holds: stopped by name, not cut short");
    stops("CLEAR-REENTRANT-SEGMENT SG0", NULL);   /* a lookup while the table is not read */
    check(strstr(s_step.why, "SEGMENTS.JSON") != NULL, "the stop names SEGMENTS.JSON");
    /* LOOK-AT stops by name until its dialogue after READY: is agreed (BUGS M238, question Q125). */
    stops("LOOK-AT SEGMENT DMASEG", NULL);
    check(strstr(s_step.why, "Q125") != NULL, "LOOK-AT names question Q125");
    remove(path);
    if (had) (void)rename(kept, path);
    mon_segments_forget();
}

int main(void)
{
    setup();
    lookup();
    the_list();
    create_delete();
    remote_names();
    stop_terminal();
    rename_file();
    set_file_access();
    users();
    list_users_more();
    user_space();
    set_default_access();
    terminal();
    help();
    listing();
    list_files_empty_output();
    output_files();
    mode_jobs();
    mode_shell_next();
    mode_vectors();
    mode_program_end_keeps_job_file();
    mode_per_session();
    mode_program();
    sessions();
    command_line_loop();
    command_class();
    list_commands_lst1();
    segments();
    dump_program_no_segment_name();
    reentrant_ambiguous_and_missing_file();
    reentrant_other_user();
    dump_reentrant_bpun();
    two_piece_bank();
    notis_load_lines();
    escape_function();
    program_forms_from_carve();
    list_files_after_new_user();
    hold_files_batch();
    rt_open_files();
    operator_available();
    operator_other_terminal();
    schedule();
    clear_device();
    rt_on_off();
    friends();
    friends_long_name();
    list_rt_commands();
    binary_commands();
    binary_through_host();
    binary_short_block();
    binary_program();
    object_blocks();
    set_object_entry();
    termination();
    termination_after_job();
    segment_table_size();
    mon_file_table_set_console(NULL);
    (void)nftw(s_root, rm_entry, 16, FTW_DEPTH | FTW_PHYS);
    printf("command_line: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}

/* COPY-FILE with the terminal as the destination (lane 2, SYSTEM, MON lane low boot 23, WSL ~/mlow-keep/b23-transcript.txt):
 * COPY-FILE TERMINAL,QLU:TEMP printed "TERMINAL" and NOT MASS STORAGE FILE, and left the source open: LIST-OPEN-FILES
 * named QLU:TEMP (as 101B there, the scratch file was 100B), and LIST-USERS ,QLU:TEMP then gave FILE ALREADY OPEN. */
static void copy_file_to_terminal(void) {
    file("SYSTEM/QLU.TEMP");
    told("COPY-FILE TERMINAL,QLU:TEMP", NULL, NULL, NL "\"TERMINAL\"" NL "NOT MASS STORAGE FILE" NL);
    told("LIST-OPEN-FILES,,", NULL, NULL, NL "FILE NUMBER 000100 : (PACK-ONE:SYSTEM)QLU:TEMP;1" NL NL);
    told("LIST-USERS ,QLU:TEMP", NULL, NULL, NL "FILE ALREADY OPEN" NL);
    told("CLOSE-FILE -1", NULL, NULL, "");
    told("LIST-OPEN-FILES TERMINAL", NULL, NULL, NL NL);
}

/* The pages of an indexed file written through the file table (lane 2, SYSTEM, MON lane low boots 25 and 26, WSL
 * ~/mlow-keep): LIST-OPEN-FILES "ZQLOF:SYMB" made a new file of 113 bytes that FILE-STATISTICS showed as (INDEXED
 * FILE) 1 PAGE; SORT-MERGE's SORTOUT:SYMB, 22 bytes, 1 PAGE. A write that leaves a page out (a hole) needs a record
 * of each page, which is not kept: FILE-STATISTICS stops by name there. */
static void indexed_pages_kept(void) {
    int r;
    /* 113 bytes written through the file table into a new file, as LIST-OPEN-FILES wrote ZQLOF:SYMB (its output to a
     * file is not built here, so the bytes go through the same writer directly) */
    file("SYSTEM/ZQLOF.SYMB");
    {
        uint8_t text[113];
        memset(text, 'A', sizeof text);
        const int no = mon_file_open("ZQLOF", "SYMB", ACCESS_SEQ_WRITE);
        OpenFileEntry* e = mon_file_table_get(no);
        check(no >= FILE_NUMBER_MIN && e != NULL, "ZQLOF:SYMB opens for write");
        if (e != NULL) {
            check(mon_file_write_at(e, -1, 0u, text, (uint32_t)sizeof text) == 0, "113 bytes written to ZQLOF:SYMB");
            check(mon_file_close(no) == 0, "ZQLOF:SYMB closes");
        }
    }
    r = type("FILE-STATISTICS ZQLOF:SYMB,TERMINAL", NULL, NULL, NULL);
    if (r != MON_COMMAND_DONE || !strstr(s_out, "(INDEXED FILE)") || !strstr(s_out, "1 PAGE , "))
        printf("got %d [%s]\n", r, s_out);
    check(r == MON_COMMAND_DONE && strstr(s_out, "(INDEXED FILE)") && strstr(s_out, "1 PAGE , "),
          "FILE-STATISTICS of an indexed file written by LIST-OPEN-FILES: 1 PAGE");
    file("SYSTEM/ZQHOLE.DATA");
    {
        static const uint8_t four[4] = {1, 2, 3, 4};
        const int no = mon_file_open("ZQHOLE", "DATA", ACCESS_RAND_RDWR);
        OpenFileEntry* e = mon_file_table_get(no);
        check(no >= FILE_NUMBER_MIN && e != NULL, "ZQHOLE:DATA opens for random write");
        if (e != NULL) {
            /* page 3 written, pages 0-2 left out */
            check(mon_file_write_at(e, 3, SINTRAN_PAGE_SIZE, four, 4u) == 0, "a write at page 3 of an empty file");
            check(mon_file_close(no) == 0, "ZQHOLE:DATA closes");
        }
    }
    r = type("FILE-STATISTICS ZQHOLE:DATA,TERMINAL", NULL, NULL, NULL);
    check(r != MON_COMMAND_DONE, "FILE-STATISTICS of an indexed file with a page left out stops by name");
    {
        /* the side file says so with its own key; ndfs.pages_in_file holds no text, for every other reader (the
         * 244B walk stopped on "is not a whole number": m16 test 45, PAPPBE:PROG made by BRF-LINKER-C01) */
        char host[300], why[300];
        uint32_t v = 0;
        (void)snprintf(host, sizeof host, "%s/SYSTEM/ZQHOLE.DATA", s_root);
        check(mon_xat_get_u32(host, MON_XAT_PAGES_IN_FILE_KEY, &v, why, sizeof why) == 0,
              "a page left out: ndfs.pages_in_file is taken out, not set to a text");
        check(mon_xat_get_bool(host, MON_XAT_PAGE_LEFT_OUT_KEY, why, sizeof why) == 1,
              "a page left out: ndmon.page_left_out is true");
    }
    /* pages written out of order (page 1, then page 0) leave no page out: 2 PAGES, as the bytes fill */
    file("SYSTEM/ZQORD.DATA");
    {
        static uint8_t page[SINTRAN_PAGE_SIZE];
        static const uint8_t four[4] = {1, 2, 3, 4};
        const int no = mon_file_open("ZQORD", "DATA", ACCESS_RAND_RDWR);
        OpenFileEntry* e = mon_file_table_get(no);
        check(no >= FILE_NUMBER_MIN && e != NULL, "ZQORD:DATA opens for random write");
        if (e != NULL) {
            check(mon_file_write_at(e, 1, SINTRAN_PAGE_SIZE, four, 4u) == 0, "a write at page 1 of an empty file");
            check(mon_file_write_at(e, 0, SINTRAN_PAGE_SIZE, page, SINTRAN_PAGE_SIZE) == 0, "then page 0");
            check(mon_file_close(no) == 0, "ZQORD:DATA closes");
        }
    }
    r = type("FILE-STATISTICS ZQORD:DATA,TERMINAL", NULL, NULL, NULL);
    if (r != MON_COMMAND_DONE || !strstr(s_out, "2 PAGES , ")) printf("got %d [%s]\n", r, s_out);
    check(r == MON_COMMAND_DONE && strstr(s_out, "2 PAGES , "),
          "FILE-STATISTICS of an indexed file written page 1 then page 0: 2 PAGES");
}
