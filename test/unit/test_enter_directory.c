/*
 * test_enter_directory.c - ENTER-DIRECTORY and RELEASE-DIRECTORY at the @ prompt with a host that has discs
 * (include/ndmon/mon_host_files.h enter_dir, release_dir; nd-lang docs/entered-directories-2026-12-18.md).
 * The answers are lane 2's (nd-lang docs/measurements/core-round29-2026-12-14.md section 4, command files FLE1
 * and FLE2; initial-command-fails-lane2-2026-12-10.md for UNIT OCCUPIED). A fake host: the main directory
 * PACK-ONE, and the floppy 210518C03-SW-01D in FLOPPY-DISC-1 unit 0; unit 1 empty.
 */
#include "mon.h"
#include "mon_command_line.h"
#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_host_files.h"
#include "mon_host_services.h"
#include "mon_errors.h"
#include "mon_path.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_failed;
static int s_checks;
static char s_out[4096];
static size_t s_n;

static void put(void* context, int ch)
{
    (void)context;
    if (s_n + 1u < sizeof s_out) {
        s_out[s_n++] = (char)ch;
        s_out[s_n] = '\0';
    }
}
static ConsoleIO s_io = {.write_char = put};

static void check(int ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s (printed \"%s\")\n", what, s_out);
    }
}

/* The fake host's list: PACK-ONE always; the floppy when entered. Its files are in s_floppy_root, a
 * folder the test makes (the host_root ndmonlib puts in front of "<USER>/<NAME>.<TYPE>"). */
static int s_floppy_entered;
static char s_floppy_root[128];

static int fake_dir_count(void* ctx)
{
    (void)ctx;
    return 1 + s_floppy_entered;
}

static int fake_dir_entry(void* ctx, int i, MonDirectoryInfo* out)
{
    (void)ctx;
    memset(out, 0, sizeof *out);
    if (i == 0) {
        snprintf(out->name, sizeof out->name, "%s", "PACK-ONE");
        snprintf(out->device, sizeof out->device, "%s", "DISC-75MB-1");
        out->is_main = out->is_default = true;
        return 0;
    }
    if (i == 1 && s_floppy_entered) {
        snprintf(out->name, sizeof out->name, "%s", "210518C03-SW-01D");
        snprintf(out->device, sizeof out->device, "%s", "FLOPPY-DISC-1");
        snprintf(out->host_root, sizeof out->host_root, "%s", s_floppy_root);
        out->index = 40; /* lane 2 gave the floppy DIR INDEX 40 (FLE1); why 40 is not measured */
        return 0;
    }
    return -1;
}

static int fake_enter_dir(void* ctx, const char* name, const char* device, int unit, MonDirectoryInfo* out)
{
    (void)ctx;
    if (strcmp(device, "FLOPPY-DISC-1") != 0) return 030; /* NO SUCH DEVICE NAME */
    if (unit > 1) return 033;                              /* NO SUCH LOGICAL UNIT */
    if (unit == 1) return 040;                             /* empty unit: no directory there */
    if (name[0] && strcmp(name, "210518C03-SW-01D") != 0) return 040; /* DIRECTORY NOT ON SPECIFIED UNIT */
    if (s_floppy_entered) return 034;                      /* UNIT OCCUPIED */
    s_floppy_entered = 1;
    return fake_dir_entry(NULL, 1, out);
}

static int fake_release_dir(void* ctx, int index)
{
    (void)ctx;
    if (index != 40 || !s_floppy_entered) return -1;
    s_floppy_entered = 0;
    return 0;
}

static int type(const char* line)
{
    MonCommandStep step;
    s_n = 0;
    s_out[0] = '\0';
    return mon_command_begin(line, NULL, 0, &step);
}

int main(void)
{
    MonDirectoryInfo d;

    snprintf(s_floppy_root, sizeof s_floppy_root, "%s", "/tmp/ndmon_floppy_XXXXXX");
    if (mkdtemp(s_floppy_root) == NULL) return 2;
    /* The root: a temporary folder with SYSTEM in its user list, SYSTEM logged in */
    static char root[128];
    snprintf(root, sizeof root, "%s", "/tmp/ndmon_root_XXXXXX");
    if (mkdtemp(root) == NULL) return 2;
    {
        char p[192];
        snprintf(p, sizeof p, "%s/USERS.JSON", root);
        FILE* f = fopen(p, "w");
        if (!f) return 2;
        fputs("{\"users\":[{\"name\":\"SYSTEM\",\"directory_index\":0,\"user_index\":0}]}", f);
        fclose(f);
        snprintf(p, sizeof p, "%s/SYSTEM", root);
        mkdir(p, 0700);
    }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("SYSTEM");
    mon_init();
    mon_file_table_init();
    mon_file_table_set_console(&s_io);

    /* The built-in (shell mode) has no discs: stopped by name, nothing printed. */
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,0") == MON_COMMAND_NOT_SUPPORTED && s_n == 0,
          "built-in host: ENTER-DIRECTORY stops by name");

    static MonDirectoryHost fake;
    fake = *mon_host_files_builtin();
    fake.dir_count = fake_dir_count;
    fake.dir_entry = fake_dir_entry;
    fake.enter_dir = fake_enter_dir;
    fake.release_dir = fake_release_dir;
    MonHostServices h = {0};
    h.directories = &fake;
    mon_host_services_set(&h);

    check(type("ENTER-DIRECTORY FLOPPY-1,FLOPPY-DISC-1,0") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nDIRECTORY NOT ON SPECIFIED UNIT\r\n") == 0, "FLE1: another name: 040B");
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,7") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nNO SUCH LOGICAL UNIT\r\n") == 0, "FLE1: unit 7: 033B");
    check(type("ENTER-DIRECTORY ,NO-SUCH-DEVICE,0") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nNO SUCH DEVICE NAME\r\n") == 0, "FLE1: no such device: 030B");
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,0") == MON_COMMAND_DONE && s_n == 0, "FLE1: the floppy, nothing printed");
    check(mon_hf_dir_count() == 2 && mon_directory_find("210518", &d) == 0 && d.index == 40,
          "the floppy is entered, found by a short name");

    /* LIST-DIRECTORIES-ENTERED at @ (MON lane low boot 4, lane 2, SYSTEM, ~/mlow-b4/run transcript lines 300-488,
     * with the floppy 210193C02-EN-01D in FLOPPY-DISC-1 unit 0): ",,TERMINAL" listed both, CR LF CR LF first;
     * "PACK-ONE,TERMINAL" only the pack; "P--ONE,TERMINAL" and "ZZNO--01D,TERMINAL" the two empty lines alone;
     * ",(SYSTEM)MLB4-LDE:SYMB", a file that is not there, CR LF NO SUCH FILE NAME CR LF. */
    check(type("LIST-DIRECTORIES-ENTERED,,TERMINAL") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n"
                            "DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n") == 0,
          "MLB4: LIST-DIRECTORIES-ENTERED,,TERMINAL at @ lists both");
    check(type("LIST-DIRECTORIES-ENTERED PACK-ONE,TERMINAL") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\n\r\nDIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE\r\n") == 0,
          "MLB4: LIST-DIRECTORIES-ENTERED PACK-ONE,TERMINAL at @: the pack only");
    check(type("LIST-DIRECTORIES-ENTERED P--ONE,TERMINAL") == MON_COMMAND_DONE && strcmp(s_out, "\r\n\r\n") == 0,
          "MLB4: P--ONE at @: the two empty lines alone");
    check(type("LIST-DIRECTORIES-ENTERED ZZNO--01D,TERMINAL") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\n\r\n") == 0,
          "MLB4: ZZNO--01D at @: the two empty lines alone");
    /* A short name with '-' parts (MON lane low boot 5, lane 2, SYSTEM, ~/mlow-keep transcript of ~/mlow-b5/run,
     * the ID floppy 211093A00-EN-01D at DIR INDEX 40): "211093A--01D", "211093A", the whole name and "21" each
     * listed the floppy alone, the main directory PACK-ONE not; a '-' skips to the stored name's next '-' (COMPS) */
    check(type("LIST-DIRECTORIES-ENTERED 210518C--01D,TERMINAL") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\n\r\nDIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n") == 0,
          "MLB5: a short name with '-' parts lists the floppy");
    check(type("LIST-DIRECTORIES-ENTERED 21,TERMINAL") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\n\r\nDIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D\r\n") == 0,
          "MLB5: the start 21 lists the floppy alone");
    check(type("LIST-DIRECTORIES-ENTERED ,(SYSTEM)MLB4-LDE:SYMB") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nNO SUCH FILE NAME\r\n") == 0,
          "MLB4: to a file that is not there at @: NO SUCH FILE NAME");
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,0") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nUNIT OCCUPIED\r\n") == 0, "the unit again: 034B UNIT OCCUPIED");
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1") == MON_COMMAND_NOT_SUPPORTED && s_n == 0,
          "no unit: not measured, stops by name");
    check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,X") == MON_COMMAND_NOT_SUPPORTED && s_n == 0,
          "a unit that is no number: not measured, stops by name");

    check(type("RELEASE-DIRECTORY 210518C03-SW-01D") == MON_COMMAND_DONE && s_n == 0,
          "FLE2: RELEASE-DIRECTORY of the floppy, nothing printed");
    check(mon_hf_dir_count() == 1 && mon_directory_find("210518", &d) == 026, "the floppy is gone from the list");
    check(type("RELEASE-DIRECTORY 210518C03-SW-01D") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nDIRECTORY NOT ENTERED\r\n") == 0, "released again: 026B");
    check(type("RELEASE-DIRECTORY PACK-ONE") == MON_COMMAND_DONE &&
              strcmp(s_out, "\r\nFILES OPEN ON THIS DIRECTORY\r\n") == 0, "the main directory: 041B, as before");

    /* ENTER-DIRECTORY through 70B from an ND-100 program (the UE installer, line 1799: <dir>,FLOPPY-DISC-1,0).
     * nd-lang probe MUE1 case 05 on lane 2, SYSTEM (docs/measurements/ue-installer-commands-lane2-2026-12-21.md
     * section 1): the floppy entered, nothing printed, P+1 with D T X as loaded. Its error answers were not
     * measured through 70B: each stops by name (BUGS M177). */
    {
        const MonCommandFn ed = mon_command_at_door("ENTER-DIRECTORY", MON_DOOR_70B_ND100);
        char why[200];
        check(ed != NULL, "MUE1 05: ENTER-DIRECTORY has a 70B door");
        if (ed)
        {
            s_n = 0;
            s_out[0] = '\0';
            check(ed(" 210518C03-SW-01D,FLOPPY-DISC-1,0", why, sizeof why) == MON_COMMAND_DONE &&
                      s_n == 0 && mon_hf_dir_count() == 2,
                  "MUE1 05: 70B ENTER-DIRECTORY of the floppy: entered, nothing printed");
            s_n = 0;
            check(ed(" 210518C03-SW-01D,FLOPPY-DISC-1,0", why, sizeof why) ==
                          MON_COMMAND_NOT_SUPPORTED &&
                      s_n == 0,
                  "70B ENTER-DIRECTORY with the unit in use (UNIT OCCUPIED at @): not measured, "
                  "stops by name");
            check(type("RELEASE-DIRECTORY 210518C03-SW-01D") == MON_COMMAND_DONE && s_n == 0,
                  "the floppy released after the 70B enter");
            check(ed(" 210518C03-SW-01D,FLOPPY-DISC-1", why, sizeof why) ==
                          MON_COMMAND_NOT_SUPPORTED &&
                      mon_hf_dir_count() == 1,
                  "70B ENTER-DIRECTORY without a unit: not measured, stops by name");
        }
    }

    /* A program on the entered floppy started by its full name "(DIR:USER)NAME" (the UE installer is
     * started as "(210518C02-EN-01D:FLOPPY-USER)UE-INSTALL-C01", nd-lang user-environment-2026-12-02.md
     * section 1): found in that directory's folder only. */
    {
        char p[256];
        char path[512];
        char why[200];
        snprintf(p, sizeof p, "%s/FLOPPY-USER", s_floppy_root);
        mkdir(p, 0700);
        snprintf(p, sizeof p, "%s/FLOPPY-USER/UE-INSTALL-C01.PROG", s_floppy_root);
        FILE* f = fopen(p, "wb");
        if (f) fclose(f);
        check(type("ENTER-DIRECTORY ,FLOPPY-DISC-1,0") == MON_COMMAND_DONE && s_n == 0, "the floppy entered again");
        check(mon_file_find_program("(210518C03-SW-01D:FLOPPY-USER)UE-INSTALL-C01", path, sizeof path, why,
                                    sizeof why) == 0 && strcmp(path, p) == 0,
              "(DIR:USER)NAME finds the :PROG on the entered floppy");
        check(mon_file_find_program("(210518:FLOPPY-USER)UE-INSTALL", path, sizeof path, why, sizeof why) == 0 &&
                  strcmp(path, p) == 0,
              "a short directory name and a short program name");
        check(mon_file_find_program("(210518C03-SW-01D:FLOPPY-USER)NOTHERE", path, sizeof path, why,
                                    sizeof why) == MON_ERR_NO_SUCH_FILE_NAME,
              "a program the floppy does not have: NO SUCH FILE NAME");
        check(mon_file_find_program("(NOT-ENTERED:FLOPPY-USER)UE-INSTALL-C01", path, sizeof path, why,
                                    sizeof why) == MON_FILE_DELETE_STOP,
              "a directory not entered: stops by name (its answer at the program name was not measured)");
        check(type("RELEASE-DIRECTORY 210518C03-SW-01D") == MON_COMMAND_DONE && s_n == 0, "released again");
        remove(p);
        snprintf(p, sizeof p, "%s/FLOPPY-USER", s_floppy_root);
        rmdir(p);
    }

    mon_host_services_set(NULL);
    rmdir(s_floppy_root);
    mon_shutdown();
    {
        /* the root: USERS.JSON, the SYSTEM folder and what mon_init made there (the terminal's scratch
         * file in SCRATCH) */
        char cmd[256];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
        if (system(cmd) != 0) printf("the root %s was not removed\n", root);
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
