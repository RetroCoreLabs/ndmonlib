/*
 * SINTRAN III file access in ndmonlib (src/support/mon_file_rights.c, the open check in
 * mon_file_table.c, 237B through mon_file_set_access). Every expected answer is what SINTRAN III
 * VSX/500 L gave on lane 2 (nd-lang probes tools/image/nd500-probes/G50R.PLNC and G50S.PLNC,
 * nd-lang docs/measurements/file-access-2026-12-01.md); the case is named beside each check.
 * The friend case follows the manual (ND-60.128.5 @CREATE-FRIEND, @SET-FRIEND-ACCESS); no friend
 * was measured.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mon_config.h"
#include "mon_errors.h"
#include "mon_file_rights.h"
#include "mon_file_table.h"
#include "mon_path.h"
#include "mon_xat.h"

static int g_failed = 0;
static char g_root[256];

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static void put_text(const char *rel, const char *text)
{
    char p[600];
    snprintf(p, sizeof p, "%s/%s", g_root, rel);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void host(char *out, size_t n, const char *rel)
{
    snprintf(out, n, "%s/%s", g_root, rel);
}

/* The 50B answer of an open: 0 when it opened (closed again), else the SINTRAN error (octal). */
static int open_answer(const char *name, unsigned access)
{
    int fno = mon_file_open(name, "DATA", (uint8_t)access);
    if (fno >= 64) {
        mon_file_close(fno);
        return 0;
    }
    if (fno <= MON_OPEN_NO_RIGHT_BASE + 0 && fno > MON_OPEN_NO_RIGHT_BASE - 01000)
        return MON_OPEN_NO_RIGHT_BASE - fno;
    return -1000 + fno; /* something else: never equal to an expected code */
}

static unsigned word_of(const char *rel)
{
    char p[600], why[1200], owner[64];
    unsigned w = 0xFFFFu;
    host(p, sizeof p, rel);
    if (mon_rights_of_file(p, &w, owner, sizeof owner, why, sizeof why) != 0) return 0xFFFFu;
    return w;
}

/* The door the helpers below use: the command (@ prompt, 70B) unless a test says 237B */
static MonSetAccessDoor g_door = MON_SET_ACCESS_COMMAND;

static unsigned set_access(const char *spec, const char *pub, const char *fr, const char *own)
{
    unsigned b[3];
    char why[1200];
    if (mon_rights_letters(pub, &b[0]) || mon_rights_letters(fr, &b[1]) || mon_rights_letters(own, &b[2]))
        return 99999u;
    int r =
        mon_file_set_access(spec, MON_RIGHTS_WORD(b[0], b[1], b[2]), 0, g_door, why, sizeof why);
    return r < 0 ? 88888u : (unsigned)r;
}

static void test_letters(void)
{
    unsigned b = 0;
    check(mon_rights_letters("rwacd", &b) == 0 && b == 0x1F, "letters: lower case rwacd is RWACD (G50S 18)");
    check(mon_rights_letters("NR", &b) == 0 && b == MON_RIGHT_R, "letters: NR is R (G50S 24)");
    check(mon_rights_letters("N", &b) == 0 && b == 0, "letters: N is none (G50R 1)");
    check(mon_rights_letters("X", &b) == 17, "letters: X gives 021B (G50R 10)");
    check(mon_rights_letters("", &b) == MON_RIGHTS_UNCHANGED, "letters: an empty text leaves the tier (G50U)");
}

static void test_default_and_create(void)
{
    char p[600], why[1200];
    unsigned w = 0;
    /* no side file: the user's default; LANE2-like users have none in USERS.JSON */
    put_text("TESTUSER/BARE.DATA", "ABC");
    check(word_of("TESTUSER/BARE.DATA") == MON_RIGHTS_SYSTEM_DEFAULT,
          "default: a file with no side file has public R, friend RWA, own RWACD (04377B)");
    put_text("OTHER/BARE.DATA", "ABC");
    check(word_of("OTHER/BARE.DATA") == 0x0421u,
          "default: a file of a user with ndfs.default_file_access 02041B in USERS.JSON has that word");
    /* CREATE-FILE: the creator's default and the creator, in the side file (G50R 17) */
    host(p, sizeof p, "TESTUSER/NEWF.DATA");
    check(mon_file_create_empty(p, false, why, sizeof why) == 0, "create: 221B makes NEWF:DATA");
    long v = -1;
    char owner[64] = "";
    check(mon_xat_get_number(p, MON_XAT_RIGHTS_KEY, &v, why, sizeof why) == 1 && v == 0x04FF,
          "create: the side file holds rights 1279 (04377B)");
    check(mon_xat_get_string(p, MON_XAT_RIGHTS_OWNER_KEY, owner, sizeof owner, why, sizeof why) == 1 &&
              strcmp(owner, "TESTUSER") == 0,
          "create: the side file holds rights.owner TESTUSER");
    check(mon_file_create_empty(p, false, why, sizeof why) == MON_FILE_CREATE_EXISTS,
          "create: again gives 076B");
    /* a quoted new name to 50B: the creator's default too (G50R 18) */
    int fno = mon_file_open("\"QNEW\"", "DATA", 0);
    check(fno >= 64, "quoted: 50B \"QNEW\" access 0 makes the file");
    if (fno >= 64) mon_file_close(fno);
    check(word_of("TESTUSER/QNEW.DATA") == 0x04FF, "quoted: the new file has the default word");
    host(p, sizeof p, "TESTUSER/QNEW.DATA");
    check(mon_xat_get_number(p, MON_XAT_RIGHTS_KEY, &v, why, sizeof why) == 1, "quoted: written into its side file");
    /* a name that starts SCRATCH- is the maker's own file, like any other name: on lane 2 (boot 714, row MLB-SCRN)
     * SYSTEM's CREATE-FILE SCRATCH-TEST:DATA made (PACK-ONE:SYSTEM)SCRATCH-TEST:DATA, and (SCRATCH)SCRATCH-TEST
     * listed nothing */
    char want[600];
    host(want, sizeof want, "TESTUSER/SCRATCH-TEST.DATA");
    check(mon_translate_path("SCRATCH-TEST", "DATA", p, sizeof p) == 0 && strcmp(p, want) == 0,
          "SCRATCH-TEST:DATA lies in the maker's folder, not in SCRATCH (boot 714)");
    (void)w;
}

static void test_open_check(void)
{
    put_text("TESTUSER/G50RA.DATA", "ABCDEFGH\r\n");
    check(set_access("G50RA:DATA", "N", "N", "R") == 0, "237B: the owner sets N, N, R (G50R 1)");
    check(open_answer("G50RA", 0) == 0106, "own R: access 0 gives 106B (G50R 2)");
    check(open_answer("G50RA", 1) == 0, "own R: access 1 opens (G50R 3)");
    check(open_answer("G50RA", 5) == 0110, "own R: access 5 gives 110B (G50R 4)");
    check(open_answer("G50RA", 2) == 0113, "own R: access 2 gives 113B (G50R 5)");
    check(open_answer("G50RA", 3) == 0, "own R: access 3 opens (G50R 6)");
    check(set_access("G50RA:DATA", "N", "N", "RWA") == 0, "237B: the owner without D sets N, N, RWA (G50R 7)");
    check(set_access("G50RA:DATA", "R", "RWA", "RWACD") == 0, "237B: and again R, RWA, RWACD (G50R 8)");
    check(word_of("TESTUSER/G50RA.DATA") == 0x04FF, "237B: the word is 04377B after it");
    check(set_access("NOSUCHR:DATA", "R", "R", "R") == MON_ERR_NO_SUCH_FILE_NAME, "237B: no such file gives 056B (G50R 9)");
    put_text("TESTUSER/FW1.SYMB", "ABC\r\n");
    check(set_access("FW1", "R", "R", "RWACD") == 0 && word_of("TESTUSER/FW1.SYMB") == MON_RIGHTS_WORD(1, 1, 0x1F),
          "237B: a name without a type is NAME:SYMB (the manual, page 447)");

    put_text("TESTUSER/G50SA.DATA", "ABCDEFGH\r\n");
    set_access("G50SA:DATA", "N", "N", "WD");
    check(open_answer("G50SA", 5) == 0110, "own WD: access 5 gives 110B (G50S 2)");
    check(open_answer("G50SA", 2) == 0113, "own WD: access 2 gives 113B (G50S 3)");
    check(open_answer("G50SA", 4) == 0113, "own WD: access 4 gives 113B (G50S 4)");
    set_access("G50SA:DATA", "N", "N", "AD");
    check(open_answer("G50SA", 0) == 0106, "own AD: access 0 gives 106B (G50S 6)");
    check(open_answer("G50SA", 5) == 0110, "own AD: access 5 gives 110B (G50S 7)");
    set_access("G50SA:DATA", "N", "N", "RD");
    check(open_answer("G50SA", 4) == 0113, "own RD: access 4 gives 113B (G50S 10)");
    set_access("G50SA:DATA", "N", "N", "RWD");
    check(open_answer("G50SA", 2) == 0, "own RWD: access 2 opens (G50S 12)");
    check(open_answer("G50SA", 4) == 0, "own RWD: access 4 opens (G50S 13)");
    set_access("G50SA:DATA", "R", "N", "D");
    check(open_answer("G50SA", 1) == 0111, "own D, public R: the owner gets 111B (G50S 15)");
    set_access("G50SA:DATA", "N", "R", "D");
    check(open_answer("G50SA", 1) == 0111, "own D, friend R: the owner gets 111B (G50S 17)");
    set_access("G50SA:DATA", "N", "N", "WAD");
    check(open_answer("G50SA", 1) == 0111, "own WAD: access 1 gives 111B (G50R 14)");
    check(open_answer("G50SA", 5) == 0, "own WAD: access 5 opens (G50R 15)");
    check(open_answer("G50SA", 0) == 0, "own WAD: access 0 opens (G50R 16)");
}

/* An empty text for a tier keeps it (G50U: N, R, RW first, then '' for one tier each). */
static void test_empty_keeps(void)
{
    char why[1200];
    put_text("TESTUSER/G50TA.DATA", "X");
    set_access("G50TA:DATA", "N", "R", "RW");
    check(mon_file_set_access("G50TA:DATA", MON_RIGHTS_WORD(MON_RIGHT_R, 7, 0),
                              MON_RIGHTS_WORD(0, 0, 0x1F), MON_SET_ACCESS_MONITOR_CALL, why,
                              sizeof why) == 0 &&
              word_of("TESTUSER/G50TA.DATA") ==
                  MON_RIGHTS_WORD(MON_RIGHT_R, 7, MON_RIGHT_R | MON_RIGHT_W),
          "empty own: public R, friend RWA, own stays RW (G50U case 1)");
}

static void test_other_user(void)
{
    char p[600], why[1200];
    unsigned tier = 99;
    /* SYSTEM's file with the default word: public R for TESTUSER (G50S 20 to 22) */
    put_text("SYSTEM/NAMES.DATA", "ABC");
    check(open_answer("(SYSTEM)NAMES", 0) == 0106, "another user's file, public R: access 0 gives 106B (G50S 21)");
    check(open_answer("(SYSTEM)NAMES", 1) == 0, "another user's file, public R: access 1 opens (G50S 22)");
    check(set_access("(SYSTEM)NAMES:DATA", "R", "RWA", "RWACD") == MON_ERR_NOT_DIRECTORY_ACCESS,
          "another user's file, public R: 237B gives 070B (G50S 20)");
    /* a SCRATCH-NNNNN name is the user's own file and lies in the user's own folder (boot 714):
     * NC makes SCRATCH-00001:CAT with 221B and opens it again with access 2 */
    put_text("TESTUSER/SCRATCH-00001.CAT", "");
    check(open_answer("SCRATCH-00001:CAT", 2) == 0,
          "scratch: SCRATCH-00001:CAT in the own folder opens for access 2 (the NC compile)");
    /* a friend: OTHER lists TESTUSER=R; OTHER's file word public N, friend RW, own RWACD */
    put_text("OTHER/FR.DATA", "ABC");
    host(p, sizeof p, "OTHER/FR.DATA");
    mon_rights_set(p, MON_RIGHTS_WORD(0, MON_RIGHT_R | MON_RIGHT_W, 0x1F), why, sizeof why);
    check(mon_rights_for_user(p, "TESTUSER", &tier, why, sizeof why) == 0 && tier == MON_RIGHT_R,
          "friend: friend tier RW AND the friend's own R gives R (manual)");
    check(mon_rights_for_user(p, "SYSTEM", &tier, why, sizeof why) == 0 && tier == 0,
          "friend: a user not on the list gets the public tier, N");
    check(mon_rights_for_user(p, "other", &tier, why, sizeof why) == 0 && tier == 0x1F,
          "owner: the owner (any case) gets the own tier");
    /* SYSTEM on another user's file, not a friend: the public tier, as for any user (BUGS M227). Measured on lane 2,
     * boot 539 (new-planc lane2-commands/MLB-SYSACC1.cmds, probe nd500-probes/G50V.PLNC): as SYSTEM, LANE2's G50VA
     * (word 1377B) and G50VB (word 37B) both gave read 111B, write 106B, append 110B. */
    put_text("OTHER/G50VA.DATA", "ABC"); /* OTHER stands for LANE2: a user SYSTEM is not a friend of */
    host(p, sizeof p, "OTHER/G50VA.DATA");
    mon_rights_set(p, 01377u, why, sizeof why);
    check(mon_rights_for_user(p, "SYSTEM", &tier, why, sizeof why) == 0 && tier == 0,
          "SYSTEM, not a friend, on LANE2's file word 1377B: public N (lane 2 boot 539)");
    check(mon_rights_open_error(1, tier, 0) == 0111 && mon_rights_open_error(0, tier, 0) == 0106,
          "SYSTEM on LANE2's file with public N: sequential read 111B, sequential write 106B (lane 2 boot 539)");
    host(p, sizeof p, "OTHER/FR.DATA"); /* the checks below go on with OTHER's FR.DATA */
    /* bit 15 (RetroIO's lock) is not looked at */
    mon_xat_set_number(p, MON_XAT_RIGHTS_KEY, 0x8000L | 0x04FF, why, sizeof why);
    check(word_of("OTHER/FR.DATA") == 0x04FF, "bit 15 of rights is not part of the SINTRAN word");
    /* a file copied off a pack: ndfs.access_bits when there is no rights */
    put_text("OTHER/PK.DATA", "ABC");
    put_text("OTHER/PK.DATA.xat", "{ \"ndfs.access_bits\": 31 }\n");
    check(word_of("OTHER/PK.DATA") == 31, "ndfs.access_bits is the word when there is no rights key");
    /* a bad key is an error by name, never the default */
    put_text("OTHER/BAD.DATA", "ABC");
    put_text("OTHER/BAD.DATA.xat", "{ \"rights\": \"RWA\" }\n");
    check(word_of("OTHER/BAD.DATA") == 0xFFFFu, "a rights key that is not a number is an error");
    /* the foreign keys stay when the word changes */
    put_text("TESTUSER/KEEP.DATA", "ABC");
    put_text("TESTUSER/KEEP.DATA.xat", "{ \"acorn.access\": 3, \"ndfs.parity\": true }\n");
    set_access("KEEP:DATA", "N", "N", "RWACD");
    host(p, sizeof p, "TESTUSER/KEEP.DATA");
    long v = 0;
    check(mon_xat_get_number(p, "acorn.access", &v, why, sizeof why) == 1 && v == 3 &&
              mon_xat_get_bool(p, "ndfs.parity", why, sizeof why) == 1 &&
              mon_xat_get_number(p, MON_XAT_RIGHTS_KEY, &v, why, sizeof why) == 1 && v == 0x1F,
          "237B keeps acorn.access and ndfs.parity and writes rights 31");
}

/* SYSTEM sets the access of another user's file: the Ada installer INSTALL-ADA-A00 on lane 2 (nd-lang application
 * lane, WSL ~/app-l2/adaA/emulator.err lines 12856 and 22606, 2026-12-23), logged in as SYSTEM: 237B on
 * (ADA-COMMON)X-COM-SCRATCH--X:0123 with RWACD three times took the skip, A D T X as loaded, both times. The manual:
 * "User SYSTEM and RT may set the access protection for any files". */
static void test_system_other_user(void)
{
    /* Lane 2, SINTRAN III VSX/500 L, 2026-12-23 (nd-lang commands file run by MON lane high, SET-FILE-ACCESS at
     * the @ prompt, read back with FILE-STATISTICS): LANE2 made SFX1:DATA (public NONE, friend and own RWACD) and
     * SFX2:DATA set to RWACD,RWACD,RWACD. LANE3 (public tier) on (LANE2)SFX2 R,R,R: nothing printed, read back
     * READ / READ / READ. LANE3 on (LANE2)SFX1 R,R,R: NOT DIRECTORY ACCESS. SYSTEM on (LANE2)SFX1 N,R,RWA and
     * RWACD,N,N: NOT DIRECTORY ACCESS both, the file unchanged. So SYSTEM needs D in its tier like any other
     * user. */
    mon_config_set_current_user("OTHER");
    put_text("OTHER/SYSACC.DATA", "ABC");
    put_text("OTHER/SYSACD.DATA", "ABC");
    check(set_access("SYSACC:DATA", "N", "RWACD", "RWACD") == 0 &&
              set_access("SYSACD:DATA", "RWACD", "RWACD", "RWACD") == 0,
          "the owner sets its two files");
    mon_config_set_current_user("SYSTEM");
    /* The command (@ prompt): SYSTEM, not OTHER's friend, on a file with public NONE: 070B (lane 2, SYSTEM on
     * LANE2's SFX1, commands SFX1, 2026-12-23) */
    check(set_access("(OTHER)SYSACC:DATA", "N", "R", "RWA") == MON_ERR_NOT_DIRECTORY_ACCESS,
          "SET-FILE-ACCESS by SYSTEM on another user's file, public NONE: NOT DIRECTORY ACCESS "
          "(lane 2, SFX1)");
    check(word_of("OTHER/SYSACC.DATA") == MON_RIGHTS_WORD(0x00, 0x1F, 0x1F),
          "SYSTEM refused: the word is unchanged");
    /* The command on a public tier that is not NONE was not measured for SYSTEM: it stops by name */
    check(set_access("(OTHER)SYSACD:DATA", "R", "R", "R") == 88888u,
          "SET-FILE-ACCESS by SYSTEM on another user's file, public not NONE: stops by name (not "
          "measured)");
    mon_config_set_current_user("SCRATCH");
    check(set_access("(OTHER)SYSACC:DATA", "N", "R", "RWA") == MON_ERR_NOT_DIRECTORY_ACCESS,
          "another user, public NONE: NOT DIRECTORY ACCESS (lane 2, LANE3 on SFX1)");
    /* SCRATCH is no friend of OTHER, so the public tier applies, as for LANE3 */
    mon_config_set_current_user("SCRATCH");
    check(set_access("(OTHER)SYSACD:DATA", "R", "R", "R") == 0,
          "another user with D in its tier: the normal return (lane 2, LANE3 on SFX2)");
    check(word_of("OTHER/SYSACD.DATA") == MON_RIGHTS_WORD(0x01, 0x01, 0x01),
          "another user with D: the new word is kept (read back R / R / R on lane 2)");
    /* 237B: SYSTEM sets another user's file whatever its tier (lane 2: MONGA row n on (RONNY)TEST:SYMB, public
     * NONE, RONNY with no friends, took the skip; INSTALL-ADA-A00 on (ADA-COMMON)X-COM-SCRATCH--X:0123, public R,
     * ADA-COMMON with no friends, took the skip and the file then held RWACD on all three, read with ndtool) */
    mon_config_set_current_user("SYSTEM");
    g_door = MON_SET_ACCESS_MONITOR_CALL;
    check(set_access("(OTHER)SYSACC:DATA", "RWACD", "RWACD", "RWACD") == 0,
          "237B by SYSTEM on another user's file, public NONE: the skip (lane 2, MONGA n)");
    check(word_of("OTHER/SYSACC.DATA") == MON_RIGHTS_WORD(0x1F, 0x1F, 0x1F),
          "237B by SYSTEM: the new word is kept (lane 2, the Ada scratch file read back)");
    g_door = MON_SET_ACCESS_COMMAND;
    mon_config_set_current_user("TESTUSER");
}

int main(void)
{
    char cmd[600];
    snprintf(g_root, sizeof g_root, "/tmp/ndmon-file-rights-%d", (int)getpid());
    mkdir(g_root, 0700);
    snprintf(cmd, sizeof cmd, "%s/TESTUSER", g_root);
    mkdir(cmd, 0700);
    snprintf(cmd, sizeof cmd, "%s/OTHER", g_root);
    mkdir(cmd, 0700);
    snprintf(cmd, sizeof cmd, "%s/SYSTEM", g_root);
    mkdir(cmd, 0700);
    snprintf(cmd, sizeof cmd, "%s/SCRATCH", g_root);
    mkdir(cmd, 0700);
    put_text(
        "USERS.JSON",
        "{ \"users\": [\n"
        "  { \"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0 },\n"
        "  { \"name\": \"TESTUSER\", \"directory_index\": 0, \"user_index\": 9 },\n"
        "  { \"name\": \"OTHER\", \"directory_index\": 0, \"user_index\": 10,\n"
        "    \"ndfs.default_file_access\": 1057, \"ndfs.friends\": \"TESTUSER=R, GUEST=RWA\" },\n"
        "  { \"name\": \"SCRATCH\", \"directory_index\": 0, \"user_index\": 11 }\n"
        "] }\n");
    mon_config_set_sintran_root(g_root);
    mon_config_set_current_user("TESTUSER");
    mon_file_table_init();

    test_letters();
    test_default_and_create();
    test_open_check();
    test_empty_keeps();
    test_other_user();
    test_system_other_user();

    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("note: could not remove %s\n", g_root);
    printf("%s\n", g_failed ? "FAILED" : "ALL PASSED");
    return g_failed ? 1 : 0;
}
