/*
 * mon_command.c - SINTRAN III commands carried out by ndmonlib, as measured under
 * SINTRAN III. See include/ndmon/mon_command.h for what each form does and where it was
 * measured (nd-lang docs/measurements/moncalls-m10-2026-11-30.md, probes MC41 to MC44).
 */

#include "ndmon/mon_terminal_state.h"
#include "mon_host_services.h"
#include "mon_host_files.h" /* the host's file entry */
#include "ndmon/mon.h"
#include "mon_session.h"
#include "mon_dump.h"
#include "ndmon/mon_command.h"
#include "ndmon/mon_command_line.h"
#include "mon_command_priv.h"
#include "mon_s3cp_cmdtable_gen.h"
#include "mon_s3cp.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_path.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_log.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_segments.h"
#include "ndmon/mon_xat.h"
#include "ndmon/mon_call_line.h"
#include "ndmon/mon_line_edit.h"
#include "ndmon/mon_illegal_call.h" /* mon_nd100_illegal_time_parameter */

#include <stdio.h>
#include <stdlib.h> /* strtoul */
#include <string.h>
#include <strings.h> /* strcasecmp */

/* MON_L07_ESCOP_SRB_P (the 2176B of USER BREAK AT) is in mon_s3cp.h, shared with 1B InByte. */
#include <unistd.h>
#include <ctype.h> /* toupper */

/* A byte to the terminal, kept for a dump (mon_dump.h). */
static void console_put(ConsoleIO* con, int ch) {
    mon_terminal_page_before();   /* stop on a full page (TERMO bit 2) */
    mon_console_ring_put((uint8_t)ch);
    con->write_char(con->context, ch);
    mon_terminal_page_after((uint8_t)ch);
}

/* A message as SINTRAN III printed it from 70B: an empty line first, then the text, each
 * line ended with CR LF (the lane-2 transcript of MC41 and MC42 shows the empty line). */
static void say(const char* text) {
    ConsoleIO* con = mon_file_table_get_console();
    const char* p;
    if (!con || !con->write_char) return;
    console_put(con, '\r');
    console_put(con, '\n');
    for (p = text; *p; p++) console_put(con, (unsigned char)*p);
    console_put(con, '\r');
    console_put(con, '\n');
}

static int not_measured(char* why, size_t why_max, const char* what) {
    if (why && why_max) snprintf(why, why_max, "%s", what);
    return MON_COMMAND_NOT_SUPPORTED;
}

static int is_upper_or_digit(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* The parameter text with a-z turned into A-Z outside double quotes, in out (sintranx BUGS
 * S35; lane 2 2026-12-04, sintranx src/docs/measurements-command-class-and-case.md section 2:
 * file names typed in a parameter or as an answer were taken in capitals - cr-fi new1:symb,0
 * made NEW1:SYMB, copy-file lowc:symb,... quoted "LOWC:SYMB"). Text inside quotes is left as
 * typed: a quoted name in lower case was not measured. NULL when the text does not fit. */
static const char* names_in_capitals(const char* in, char* out, size_t max) {
    size_t i = 0;
    int quoted = 0;
    const char* p = in ? in : "";
    for (; *p; p++) {
        char c = *p;
        if (c == '"') quoted = !quoted;
        if (!quoted && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (i + 1 >= max) return NULL;
        out[i++] = c;
    }
    out[i] = '\0';
    return out;
}

#define CAPS_MAX 256u /* longest parameter text taken in capitals; longer is not measured */

/* CREATE-FILE (owner)NAME by another user (me): the caller's tier in the owner's directory, the friend letters on
 * the owner's list (USERS.JSON "ndfs.friends"), else the public tier of the owner's default file access
 * ("ndfs.default_file_access"; mon_config.h, mon_file_rights.h). Lane 2 (lane B, new-planc
 * create-file-friend-access-lane2-2026-12-20.md, LANE2 in SYSTEM's directory, 70B and @ the same): friend RWA,
 * NOT DIRECTORY ACCESS; friend RWACD, made; not a friend with SYSTEM's public tier RWACD, made; not a friend with
 * public R, NOT DIRECTORY ACCESS (create-file-user-prefix-70b-lane2-2026-12-20.md); friend RWAD, made; friend
 * RWAC, NOT DIRECTORY ACCESS (cases 4, 5): only D counts. 0: allowed, *word the owner's default access; 1: NOT DIRECTORY ACCESS;
 * else the stop (why set). */
static int create_in_other_directory(const char *owner, const char *me, unsigned *word, char *why,
                                     size_t why_max)
{
    MonFriendSlot slots[MON_FRIEND_SLOTS];
    char fwhy[160];
    unsigned tier;
    int friend_slot = -1;
    *word = MON_RIGHTS_SYSTEM_DEFAULT;
    if (mon_config_read_friend_slots(owner, slots, fwhy, sizeof fwhy) != 0)
        return not_measured(why, why_max,
                            "CREATE-FILE (user): the owner's friend list cannot be read");
    for (int i = 0; i < MON_FRIEND_SLOTS; i++)
    {
        if (slots[i].used && strcasecmp(slots[i].name, me) == 0)
            friend_slot = i;
    }
    if (mon_config_get_default_file_access(owner, word) < 0)
        return not_measured(why, why_max,
                            "CREATE-FILE (user): the owner's default file access cannot be read");
    tier = friend_slot >= 0 ? slots[friend_slot].bits : ((*word >> 10) & 0x1Fu);
    return (tier & MON_RIGHT_D) ? 0 : 1;
}

int mon_command_create_as(const char *owner, const char *name, const char *type, uint32_t pages,
                          char *why, size_t why_max)
{
    const char *me = mon_config_get_current_user();
    char placed[96], path[1024];
    unsigned owner_word = 0;
    bool other = false;
    int made;
    if (!me || !me[0])
    {
        snprintf(why, why_max, "CREATE-FILE: no logged-in user is set");
        return MON_FILE_CREATE_STOP;
    }
    if (owner && owner[0] && strcasecmp(owner, me) != 0)
    {
        const int ok = create_in_other_directory(owner, me, &owner_word, why, why_max);
        if (ok == 1)
            return MON_ERR_NOT_DIRECTORY_ACCESS;
        if (ok != 0)
            return MON_FILE_CREATE_STOP;
        if (pages != 0u)
        {
            snprintf(why, why_max,
                     "CREATE-FILE (user) with pages in another user's directory: whose pages "
                     "(not measured)");
            return MON_FILE_CREATE_STOP;
        }
        other = true;
    }
    snprintf(placed, sizeof placed, other ? "(%s)%s" : "%.0s%s", other ? owner : "", name);
    if (mon_translate_path(placed, type, path, sizeof path) != 0)
    {
        snprintf(why, why_max, "a file name that cannot be placed in a folder of this system");
        return MON_FILE_CREATE_STOP;
    }
    /* MC41: indexed (0 pages) and contiguous (3 pages) files both hold 0 bytes. The file is made by the file
     * layer's routine 221B CreateFile uses (mon_file_create_pages): the same order of checks, the pages charged to
     * the owner, the access word of a new file. */
    made = mon_file_create_pages(path, false, pages, why, why_max);
    if (made != 0)
        return made;
    /* in another user's directory the file gets the owner's default access, not the caller's (lane B case 2) */
    if (other && mon_rights_set(path, owner_word, why, why_max) != 0)
        return MON_FILE_CREATE_STOP;
    mon_log(MON_LOG_DEBUG, "CREATE-FILE %s:%s,%u -> %s", name, type, (unsigned)pages, path);
    return 0;
}

/* Its refusals go through the error lister, as SINTRAN's command body calls ERLIS: the code is kept for 321B
 * function 7, and nothing is printed when UEFLG bit 2 is set (UE-INSTALL-C01, BUGS.md M192). */
int mon_command_create_file(const char* params, char* why, size_t why_max) {
    char caps[CAPS_MAX];
    params = names_in_capitals(params, caps, sizeof caps);
    if (!params) return not_measured(why, why_max, "a parameter text this long");
    char name[64], type[8], pages[16], mwhy[1200];
    char other_owner[32] = ""; /* the (user) given, "" none */
    size_t n = 0, t = 0, k = 0;
    const char* p = params ? params : "";
    int made;

    while (*p == ' ') p++;
    /* NAME, with one comma and nothing after it: NUMBER OF PAGES: is asked first, with the name in quotes too; the
     * answer comes back after the marker (nd-lang probes MSLW and MSLV through 317B and command file mlu typed, lane
     * 2, 2026-12-23, list-termination-70b-lane2-2026-12-20.md section 4): 3 made a file of 3 pages, an empty answer
     * one of 0 pages, nothing printed; X NOT DECIMAL NUMBER; a file there FILE ALREADY EXISTS; quotes ILLEGAL
     * CHARACTER IN PARAMETER after the answer. */
    const bool asked = *p == MON_CREATE_FILE_ASKED;
    if (asked) {
        p++;
    } else {
        const char* comma = strchr(p, ',');
        if (comma != NULL && comma != p && comma[1] == '\0') {
            snprintf(why, why_max, "NUMBER OF PAGES: ");
            return MON_COMMAND_ASK;
        }
    }
    if (*p == '"') {                     /* MC42: CREATE-FILE "M42A:DATA",0 */
        mon_print_error_text(MON_ERR_ILLEGAL_CHARACTER);
        return MON_COMMAND_DONE;
    }
    /* A (user) prefix, as the UE installer gives it: "CREATE-FILE (SYSTEM)UE-CH-LAMU-C00:PROG,0" (lane B, new-planc
     * docs/measurements/create-file-user-prefix-70b-lane2-2026-12-20.md). As that user: the file in the user's own
     * folder, nothing printed. As another user it goes by the caller's tier in the owner's directory
     * (create_in_other_directory). A user that is not there, or one with no pages reserved, was not measured through
     * 70B and stops by name. */
    if (*p == '(')
    {
        char user[32];
        size_t u = 0;
        p++;
        while (*p && *p != ')')
        {
            if (u + 1 >= sizeof user)
                return not_measured(why, why_max, "CREATE-FILE with a user name this long");
            user[u++] = *p++;
        }
        user[u] = '\0';
        if (*p != ')' || u == 0)
            return not_measured(why, why_max, "CREATE-FILE with an unclosed or empty (user)");
        p++;
        const char *me = mon_config_get_current_user();
        if (!me || !me[0])
            return not_measured(why, why_max, "CREATE-FILE (user): no logged-in user is set");
        /* "(:)NAME": the logged-in user in its default directory, as for any file name (L07 carve SEPOB 056645B, lane
         * B probe DCOL with DELETE-FILE; mon_path.c). NOTIS RG-C02 gives "CREATE-FILE (:)INST-RG-100-C:PROG 0"
         * through 317B (new-planc notis-lane-2026-12-23.md). That CREATE-FILE reaches the same SEPOB is NOT
         * VALIDATED on lane 2. */
        if (strcmp(user, ":") == 0)
            snprintf(user, sizeof user, "%s", me);
        if (!mon_config_get_user_index(user, NULL, NULL))
            return not_measured(why, why_max,
                                "CREATE-FILE (user) of a user that is not there (not measured)");
        if (strcasecmp(user, me) != 0 && mon_config_user_has_no_pages(user))
            return not_measured(why, why_max,
                                "CREATE-FILE (user) of a user with no pages (not measured)");
        snprintf(other_owner, sizeof other_owner, "%s", user);
    }
    /* A-Z and 0-9 (MC41); '-' after the first character too (nd-lang tests/moncall M70:
     * CREATE-FILE M70-A:DATA,0 made the file, SINTRAN III VSX/500 L, ND-500 and ND-100) */
    while (is_upper_or_digit(*p) || (n > 0 && *p == '-')) {
        if (n + 1 >= sizeof name) return not_measured(why, why_max, "a file name this long");
        name[n++] = *p++;
    }
    name[n] = '\0';
    if (n == 0) return not_measured(why, why_max, "CREATE-FILE without a file name, or a name "
                                                  "that starts with a character other than A-Z, 0-9 or \"");
    if (*p == ':') {
        p++;
        size_t tl = 0;
        while (p[tl] >= 'A' && p[tl] <= 'Z') tl++;
        /* A type of 11 letters: CR LF TOO LONG PARAMETER CR LF, the normal return (nd-lang probe M9E case 5,
         * "CREATE-FILE M9EA:TOOLONGTYPE,0", ND-500, lane 2, 2026-12-24); a longer one is over the same limit. 5 to
         * 10 letters were not measured. */
        if (tl >= 11u) {
            mon_print_error_text(MON_ERR_TOO_LONG_PARAMETER);
            return MON_COMMAND_DONE;
        }
        while (*p >= 'A' && *p <= 'Z') {
            if (t + 1 >= sizeof type) return not_measured(why, why_max, "a file type this long");
            type[t++] = *p++;
        }
        if (t == 0) return not_measured(why, why_max, "a file type that is not A-Z");
    }
    type[t] = '\0';
    if (t == 0) strcpy(type, "DATA");    /* MC41: CREATE-FILE M41C,0 made M41C:DATA */
    /* A space before the page count separates as the comma does: CREATE-FILE XMSG-IN-L:OUTP 0
     * (XMSG-IN-L03) through 70B made the file and printed nothing, again FILE ALREADY EXISTS
     * (nd-lang probe MOYD on lane 2, docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md);
     * the same at the @ prompt. Spaces and then a comma were not measured. */
    if (*p == ' ') {
        while (*p == ' ') p++;
        if (*p == ',' || *p == '\0')
            return not_measured(why, why_max, "CREATE-FILE with spaces before a comma or at the end");
    } else if (*p == ',') {
        p++;
    } else {
        return not_measured(why, why_max, "CREATE-FILE with a name character other "
                                          "than A-Z, 0-9 or -, or without the page count");
    }
    while (*p && *p != ',' && *p != ' ') {
        if (k + 1 >= sizeof pages) return not_measured(why, why_max, "a page count this long");
        pages[k++] = *p++;
    }
    pages[k] = '\0';
    /* An empty page count, then a comma and nothing more: "CREATE-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG,," from
     * INSTALL-ADA-A00 through 317B. Lane 2 at @ (MON lane high 2026-12-23, WSL ~/laneH-keep/m2-cf): NAME,, printed
     * nothing and made a contiguous file of 0 pages, the file ",0" makes. A text after the second comma is not built;
     * "NAME," (NUMBER OF PAGES: asked) is above. */
    if (k == 0 && p[0] == ',' && p[1] == '\0')
    {
        strcpy(pages, "0");
        k = 1;
        p++;
    }
    /* An empty page count and two empty parameters after it: "CREATE-FILE RG-DUMMY:DATA,,," (NOTIS RG-C02 text 25,
     * and the ID install's first CREATE-FILE). From an ND-100 program through 70B on lane 2 (new-planc probe RGT,
     * MON lane low boot 2): nothing printed, the file made with 0 pages. A text in those parameters is not built. */
    if (k == 0 && p[0] == ',' && p[1] == ',' && p[2] == '\0')
    {
        strcpy(pages, "0");
        k = 1;
        p += 2;
    }
    /* NUMBER OF PAGES: answered empty: 0 pages (MSLW 02, mlu) */
    if (asked && k == 0 && *p == '\0')
    {
        strcpy(pages, "0");
        k = 1;
    }
    if (*p) return not_measured(why, why_max, "CREATE-FILE with more than two parameters");
    if (k == 0) return not_measured(why, why_max, "CREATE-FILE with an empty page count");
    for (k = 0; pages[k]; k++) {
        if (pages[k] < '0' || pages[k] > '9') {
            mon_print_error_text(MON_ERR_NOT_DECIMAL); /* MC44: CREATE-FILE M44A:DATA,X */
            return MON_COMMAND_DONE;
        }
    }

    if (strlen(pages) > 10 || strtoul(pages, NULL, 10) > 2147483647UL)
        return not_measured(why, why_max, "CREATE-FILE with a page count above 2147483647");
    made = mon_command_create_as(other_owner, name, type, (uint32_t)strtoul(pages, NULL, 10), mwhy,
                                 sizeof mwhy);
    if (made == MON_FILE_CREATE_EXISTS) { /* MC41 step 5 */
        mon_print_error_text(MON_ERR_FILE_ALREADY_EXISTS);
        return MON_COMMAND_DONE;
    }
    if (made == MON_ERR_NOT_DIRECTORY_ACCESS)
    {
        mon_print_error_text(MON_ERR_NOT_DIRECTORY_ACCESS);
        return MON_COMMAND_DONE;
    }
    if (made == MON_ERR_NO_CONTIGUOUS_SPACE || made == MON_ERR_NO_MORE_PAGES)
        return not_measured(why, why_max, "CREATE-FILE with more pages than the user's quota or "
                                          "the room on the disk (the text SINTRAN III prints "
                                          "was not measured)");
    if (made != 0)
        return not_measured(why, why_max, mwhy);
    return MON_COMMAND_DONE;
}

/* DELETE-FILE <file name>, as SINTRAN III did it from 70B (nd-lang tests/moncall M70 cases
 * 13 to 28, lane 2, ND-500 and ND-100 the same): a file that is there is deleted and nothing
 * is printed; every refusal is printed after an empty line and the program goes on, with no
 * error return. The work is the file layer's delete routine, the same 54B DeleteFile uses
 * (mon_file_delete); this only reads the parameter and prints SINTRAN's text. */
int mon_command_delete_file(const char* params, char* why, size_t why_max) {
    char caps[CAPS_MAX];
    params = names_in_capitals(params, caps, sizeof caps);
    if (!params) return not_measured(why, why_max, "a parameter text this long");
    char name[80];
    const char* p = params ? params : "";
    size_t n = 0;
    int r;

    while (*p == ' ') p++;
    while (*p && *p != ' ' && *p != ',' && *p != '\'') {
        if (n + 1 >= sizeof name) return not_measured(why, why_max, "a file name this long");
        name[n++] = *p++;
    }
    name[n] = '\0';
    if (n == 0) return not_measured(why, why_max, "DELETE-FILE without a file name (SINTRAN "
                                                  "may ask for it; not measured)");
    /* More text after the name and one or more spaces is passed over: MERO (NOTIS) on lane 2, MON lane low's boot 135,
     * 2026-12-25, as SYSTEM, gave "DEL-FI SDB-APPDB-ORDB1:DATA", 9 spaces, "DEL-FI ", a 0 byte and more (an apostrophe at
     * byte 90); the file was deleted and nothing was printed. A comma after the name (a second parameter) was measured
     * at the @ prompt only (run_delete_file), so from a program it still stops by name. */
    if (*p == ',') return not_measured(why, why_max, "DELETE-FILE from a program with a second parameter after a comma");
    r = mon_file_delete(name, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    /* The refusals measured (M70 cases 15 to 28) printed the same words 64B prints for their
     * code (metadata/sintran_error_texts.txt); other codes were not seen and stop by name. */
    switch (r) {
        case MON_ERR_ILLEGAL_CHARACTER:      /* 27, 28 */
        case MON_ERR_NO_SUCH_USER_MAIN:      /* 23 */
        case MON_ERR_NOT_DIRECTORY_ACCESS:   /* 22 */
        case MON_ERR_NO_SUCH_FILE_NAME:      /* 15, 20 */
        case MON_ERR_AMBIGUOUS_FILE_NAME:    /* 18 */
        case MON_ERR_NO_SUCH_FILE_VERSION:   /* 25 */
        case MON_ERR_DIRECTORY_NOT_ENTERED:  /* (PACK-T:SYSTEM)X:DATA, and below (R)X:DATA and */
        case 045:                            /* (PACK-ONE:NOSUCH)X:DATA (lane 2, SYSTEM: nd-lang */
        case 046:                            /* docs/measurements/short-names-lane2-2026-12-19.md) */
        case MON_ERR_NO_SPACE_DEFAULT_DIR:   /* (RT)X:DATA, a user with no pages (same page, section 5) */
        case MON_ERR_FILE_ALREADY_OPEN:      /* FILE ALREADY OPEN, lane 2 at the @ prompt (nd-lang
                                              * docs/measurements/moncall-54b-nd100-2026-12-09.md) */
            mon_print_error_text((uint32_t)r);
            return MON_COMMAND_DONE;
        default:
            break;
    }
    if (why && why_max) snprintf(why, why_max, "DELETE-FILE answer %d has no measured text", r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* The SINTRAN III commands come from 3COMT, the command table of the L07 carve
 * (mon_s3cp_cmdtable_gen.c, made by tools/gen_s3cp_cmdtable.py): every name once, in table order, is
 * the list HELP,,, printed on lane 2 (metadata/sintran_commands.txt, measured 2026-11-30, SINTRAN III
 * VSX/500 L on nd100x, logged in as SYSTEM; nd-lang docs/measurements/sintran-commands-2026-11-30.md).
 * test/unit/test_command.c checks the two are the same. */

/* What HELP,,, printed in front of a command: R for class 1 (RT:), S for class 2 (SYSTEM:), '-'
 * for class 0 - 3COMT word 3 (column 2 of metadata/sintran_commands.txt, the same for all 252). */
static char class_mark(unsigned cls) {
    return cls == 2u ? 'S' : cls == 1u ? 'R' : '-';
}

char mon_command_mark(size_t index) {
    if (index >= S3CP_COMMAND_NAMES) return '-';
    return class_mark(s3cp_command_table[s3cp_command_first[index]].cls);
}

/* The commands an ND-500 program may give with 70B: the list of the manual (ND-860228.2 EN,
 * page 99, CallCommand), in its order, with the names as HELP,,, printed them. The manual
 * writes @LIST-FILE and @LIST-OPEN-FILE; HELP has no such commands, only LIST-FILES and
 * LIST-OPEN-FILES, so those two are taken here (an inference from the names; neither was run
 * through 70B). What was measured through 70B from the ND-500 (nd-lang tests/moncall M70,
 * SINTRAN III VSX/500 L on nd100x with its ND-5000): CRE made the file, so CRE was matched
 * against this list, where only CREATE-FILE starts with CRE, and not against all commands,
 * where five do (case 08); WH, which fits two commands of the full list and none of this
 * one, gave 174B (case 06); C-F, which fits CLOSE-FILE, CONNECT-FILE, COPY-FILE and
 * CREATE-FILE here, gave 174B (case 12). */
static const char* const nd500_commands[] = {
    "DATCL", "COPY", "COPY-FILE", "SCHEDULE", "HOLD", "TERMINAL-MODE", "OPERATOR",
    "WAIT-FOR-OPERATOR", "SET-TERMINAL-TYPE", "GET-TERMINAL-TYPE", "CREATE-FILE",
    "EXPAND-FILE", "DELETE-FILE", "RENAME-FILE", "LIST-FILES", "FILE-STATISTICS",
    "OPEN-FILE", "CONNECT-FILE", "SET-FILE-ACCESS", "CLOSE-FILE", "LIST-OPEN-FILES",
    "SET-BLOCK-SIZE", "SET-PERMANENT-OPEN", "SET-BYTE-POINTER", "SET-BLOCK-POINTER",
    "APPEND-SPOOLING-FILE", "DELETE-SPOOLING-FILE", "SET-TEMPORARY-FILE", "SCRATCH-OPEN",
};

size_t mon_command_names(int nd500, const char* const** names) {
    if (nd500) {
        if (names) *names = nd500_commands;
        return sizeof nd500_commands / sizeof nd500_commands[0];
    }
    if (names) *names = s3cp_command_names;
    return S3CP_COMMAND_NAMES;
}

/* One typed character against one character of a command name: equal, or a typed '*', which
 * stands for any one letter or digit of the name (S3CP ABL1 035457: when CLASS gives 1 for both
 * characters, c == n or c == '*' goes on; CLASS 035434 is 1 for A-Z, 0-9 and '*'). A '*' never
 * stands for the '-' between two parts. */
static int char_fits(char typed, char c) {
    if (typed == c) return 1;
    return typed == '*' && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '*');
}

/* 1 when the name (len characters) fits the command part by part: no more parts than the
 * command, and each part the start of the command's part at the same place. */
int mon_command_fits(const char* name, size_t len, const char* cmd) {
    size_t i = 0;
    while (i < len) {
        /* one part of the name against one part of the command */
        while (i < len && name[i] != '-') {
            if (*cmd == '\0' || *cmd == '-' || !char_fits(name[i], *cmd)) return 0;
            cmd++; i++;
        }
        if (i == len) return 1;
        /* the name goes on to its next part: the command must have one too */
        while (*cmd && *cmd != '-') cmd++;
        if (*cmd != '-') return 0;
        cmd++; i++;
    }
    return 1;
}

/* 1 when the name (len characters, the length of cmd) is cmd character by character, a '*'
 * standing for one letter or digit: ABL1's exact answer 0, which wins over shortenings
 * (COMAB, NDInsight re/command-processor/ITEM2-NAME-COMPARE-COMAB.md section 4). */
static int same_name(const char* name, size_t len, const char* cmd) {
    for (size_t i = 0; i < len; i++) {
        if (name[i] == '-' || cmd[i] == '-') {
            if (name[i] != cmd[i]) return 0;
        } else if (!char_fits(name[i], cmd[i])) {
            return 0;
        }
    }
    return 1;
}

int mon_command_find(int nd500, const char* name, size_t len, const char** command) {
    const char* const* list;
    size_t n = mon_command_names(nd500, &list);
    size_t k, hits = 0;
    const char* hit = NULL;

    if (len == 0) return MON_COMMAND_NO_SUCH;
    for (k = 0; k < n; k++) {   /* a name equal to a command is that command (COPY, DUMP) */
        if (strlen(list[k]) == len && same_name(name, len, list[k])) {
            if (command) *command = list[k];
            return 0;
        }
    }
    for (k = 0; k < n; k++) {
        if (mon_command_fits(name, len, list[k])) {
            hits++;
            hit = list[k];
        }
    }
    if (hits == 0) return MON_COMMAND_NO_SUCH;
    if (hits > 1) return MON_COMMAND_AMBIGUOUS;
    if (command) *command = hit;
    return 0;
}

/* The name of a command line: leading spaces skipped, up to a space, a comma or the end.
 * *rest is what follows the name and its spaces. */
static const char* line_name(const char* line, size_t* len, const char** rest) {
    const char* p = line ? line : "";
    const char* verb;
    while (*p == ' ') p++;
    verb = p;
    while (*p && *p != ' ' && *p != ',') p++;
    *len = (size_t)(p - verb);
    while (*p == ' ') p++;
    if (rest) *rest = p;
    return verb;
}

static MonStartProgramFn g_start_program = NULL;

void mon_set_start_program(MonStartProgramFn fn) {
    g_start_program = fn;
}

void mon_command_put_text(const char* s) {
    ConsoleIO* con = mon_file_table_get_console();
    if (!con || !con->write_char) return;
    for (size_t i = 0; s[i]; i++) console_put(con, (unsigned char)s[i]);
}

/* The wait of a HOLD given through 70B (hold_from_program in mon_command_line.c: the command body's MON 104B,
 * L07 carve 052017B). The first entry starts it; the call made again after each slice goes on with what is
 * left (mon_clock_hold_call_typed, as 104B waits). A byte typed during it that is not an ESCAPE: the wait goes
 * on. An ESCAPE during it was not measured from a program and stops by name. */
static MonResult hold_wait(MonContext* ctx, const char* call) {
    static char reason[160]; /* halt_reason is kept as a pointer */
    MonSession* s = mon_session();
    if (ctx->wait_retry && ctx->wait_result == MON_WAIT_WOKEN && mon_console_poll_user_break()) {
        s->command_hold_on = false;
        mon_timeq_hold_end(s);   /* out of the time queue */
        snprintf(reason, sizeof reason, "%s from an ND-100 program: ESCAPE during HOLD (not measured)", call);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    s->command_hold_on = true;
    if (mon_clock_hold_call_typed(ctx, (int64_t)mon_command_hold_wait_ms(), call)) return MON_SUCCESS;
    s->command_hold_on = false;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* A command given through 70B that asks a question (its door gave MON_COMMAND_ASK with the question): the
 * question is printed, the answer read from the own terminal while the program waits in this 70B
 * (mon_call_line.c: the command processor's parameter reader prints the question and reads a new line with
 * GCOM, at the terminal with EDIT; NDInsight L07 carve S3CP-PARSER GPAR.md section 3, 035727B-035750B), and
 * the command is given again with the answer as its next parameter. Lane 2, SYSTEM on terminal 1, a
 * background program (nd-lang probe MPAP, round 24 and again in round 25, the bytes in
 * docs/measurements/round24-lane2-2026-12-13.md): "MESSAGE: " printed where the cursor stood, no CR LF before
 * it; the answer echoed, its RETURN as CR LF; then the command's own output; HOLD alone asked "NO. OF UNITS: "
 * and then "TIME UNIT: ". ESCAPE at the question gave USER BREAK AT 2176B on lane 2 (probes MPAM and MPAO,
 * round23-lane2-2026-12-13.md; M33E, M33F, mon33-lane2-2026-12-14.md) and the program ended; built below
 * (BUGS.md M136). Round 26 on lane 2
 * (docs/measurements/round26-lane2-2026-12-13.md): OPERATOR answered with RETURN alone printed the empty message
 * (probe MPAT), OPERATOR answered A,B printed A,B (MPAU); HOLD 1 answered 2,3 came back at P+1 (MPAV), the wait not
 * measured. An empty answer to HOLD and a comma in HOLD's answer stop by name. */
static MonResult command_ask(MonContext* ctx, const char* call) {
    static char reason[512]; /* halt_reason is kept as a pointer; the whole why (120) fits */
    MonSession* s = mon_session();
    for (;;) {
        char answer[MON_EDIT_CUT + 2];
        const int r = mon_call_line_read(ctx, call, answer, sizeof answer);
        if (r == MON_CALL_LINE_WAIT) {
            ctx->wait_requested = 1;
            ctx->wait_device = 1;
            return MON_SUCCESS;   /* not committed: made again when a byte has been typed */
        }
        if (r == MON_CALL_LINE_STOP) {
            s->command_ask_on = false;
            return MON_ERROR;
        }
        if (r == MON_CALL_LINE_ESCAPE) {
            s->command_ask_on = false;
            /* Lane 2: CR LF, "USER BREAK AT    2176B", CR LF, and the program ended, for ESCAPE at TIME UNIT:
             * (nd-lang probes MPAM, MPAO, MPAY), at MESSAGE: (M33E) and at NO. OF UNITS: (M33F); the same 2176B
             * with the program's 70B at different places (nd-lang docs/measurements/mon33-lane2-2026-12-14.md).
             * Why 2176B (L07 carve, NDInsight re/kernel-carving/TERMINAL-ESCAPE/README.md section 5): S3CP
             * prints USER BREAK AT with word 0 (P) of the escape block ESCBL 144330B (S3CP 050135-050141).
             * ESCOP 002170B fills that block with SRB 10 at 002175B on the program's own level, so its P word is
             * 002176B, the address after the SRB. ESCER 042314B then puts the program's P from the terminal
             * datafield (input datafield word 25) over it, except when CMDFF 144326B is not 0 or when COBST
             * 144324B is 0 and input datafield word 22 is 1 or 12 (042335-042360). At a 70B question the copy is
             * not made, so the line shows ESCOP's own 002176B. Which of the two exceptions holds there is
             * not read (BUGS.md M136). The last error was already noted as a user break by mon_call_line_read,
             * as for ESCAPE elsewhere; the next program's 321B function 7 after this end was not measured on its
             * own (BUGS.md M136). */
            char line[40];
            snprintf(line, sizeof line, "USER BREAK AT%8oB", (unsigned)MON_L07_ESCOP_SRB_P);
            snprintf(reason, sizeof reason, "%s from an ND-100 program: ESCAPE at the question of %s, %s", call,
                     s->command_ask_name, line);
            mon_print_error_line(line);
            mon_end_program(ctx, reason);
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (answer[0] == '\0' && !mon_command_empty_answer_is_parameter_nd100(s->command_ask_name)) {
            /* OPERATOR: the empty message printed (probe MPAT); HOLD count, then an empty TIME UNIT: (probe MPAW,
             * round 28): the command body's MON 104B (L07 S3CP 052023B) gets unit 0, so the program ends with
             * 104B's ERROR 12 at 052024B, the address after that MON; other commands stop by name */
            char ewhy[120];
            s->command_ask_on = false;
            if (mon_command_hold_empty_unit_nd100(s->command_ask_name, s->command_ask_params)) {
                mon_nd100_illegal_time_parameter(ctx, 052024u, "HOLD through 70B: an empty TIME UNIT: gave unit 0 "
                                                 "to the command's 104B, ERROR 12 ILLEGAL TIME PARAMETER");
                return MON_SUCCESS;
            }
            if (mon_command_empty_answer_nd100(s->command_ask_name, ewhy, sizeof ewhy) == MON_COMMAND_DONE) {
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            snprintf(reason, sizeof reason, "%s from an ND-100 program: %s", call, ewhy);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        /* A comma in OPERATOR's answer is part of the message (probe MPAU: A,B printed as A,B). For HOLD the
         * answer is read as the rest of the command's parameters: HOLD answered 1,2 at NO. OF UNITS: did not ask
         * TIME UNIT: and came back at P+1 (probe MPAX, round 28), HOLD 1 answered 2,3 came back at P+1 with no
         * text (MPAV, round 26); the command body reads two parameters and gives them to 104B (S3CP 052017B), a
         * third is not read (as at the @ prompt, hold-2026-12-09.md). Every other command: a comma stops by name. */
        const bool is_hold = mon_command_at_door(s->command_ask_name, MON_DOOR_70B_ND100) ==
                             mon_command_at_door("HOLD", MON_DOOR_70B_ND100);
        if (strchr(answer, ',') != NULL && !is_hold &&
            mon_command_at_door(s->command_ask_name, MON_DOOR_70B_ND100) !=
                mon_command_at_door("OPERATOR", MON_DOOR_70B_ND100)) {
            s->command_ask_on = false;
            snprintf(reason, sizeof reason, "%s from an ND-100 program: an answer with a comma to the question of %s "
                     "(not measured)", call, s->command_ask_name);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        const size_t have = strlen(s->command_ask_params);
        if (have + 1u + strlen(answer) + 1u > sizeof s->command_ask_params) {
            s->command_ask_on = false;
            snprintf(reason, sizeof reason, "%s from an ND-100 program: the parameters of %s with the answer are "
                     "longer than kept here", call, s->command_ask_name);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        snprintf(s->command_ask_params + have, sizeof s->command_ask_params - have, "%s%s", have ? "," : "", answer);
        if (is_hold) {
            /* HOLD's body reads two parameters; the rest of the answer is not read (MPAV: 1 and 2,3) */
            char* second = strchr(s->command_ask_params, ',');
            char* third = second ? strchr(second + 1, ',') : NULL;
            if (third) *third = '\0';
        }
        char why[120];
        why[0] = '\0';
        const MonCommandFn fn = mon_command_at_door(s->command_ask_name, MON_DOOR_70B_ND100);
        const int done = fn ? fn(s->command_ask_params, why, sizeof why) : MON_COMMAND_NOT_SUPPORTED;
        if (done == MON_COMMAND_ASK) {
            mon_command_put_text(why);
            continue;
        }
        s->command_ask_on = false;
        if (done == MON_COMMAND_WAIT) return hold_wait(ctx, call);
        if (done == MON_COMMAND_DONE) {
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        snprintf(reason, sizeof reason, "%s from an ND-100 program: the command %s with the answers (%.60s) is not "
                 "built here%s%s", call, s->command_ask_name, s->command_ask_params, why[0] ? ": " : "", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
}

MonResult mon_command_line_nd100(MonContext* ctx, const char* line, int allow_commands,
                                 const char* call) {
    static char reason[512]; /* halt_reason is kept as a pointer; the whole why (120) fits */
    const char* command = NULL;
    const char* rest;
    const char* p;
    size_t vlen, i;
    char name[64];
    char why[120];

    /* the same 70B made again while its question's answer is typed: go on reading (command_ask) */
    if (mon_session()->command_ask_on && mon_session()->command_ask_at == ctx->instruction_address)
        return command_ask(ctx, call);
    mon_session()->command_ask_on = false;
    /* the same 70B made again during a HOLD's wait: go on waiting, the line is not read again */
    if (ctx->wait_retry && mon_session()->command_hold_on) return hold_wait(ctx, call);
    mon_session()->command_hold_on = false;

    p = line ? line : "";
    while (*p == ' ') p++;
    const char* verb = p;
    while (*p && *p != ' ' && *p != ',') p++;
    vlen = (size_t)(p - verb);
    rest = p;   /* the started program's device 0 begins with the space after the name */
    /* An empty text (the apostrophe alone), spaces only, and 0 bytes before the apostrophe (UE-LOGIN-NO-B00 gives
     * seven; the line read here ends at the first 0 byte, so it comes as an empty text) go on to SINCO below,
     * which finds the line empty: lane 2 printed nothing, P+1, A D T X as loaded (nd-lang probes MPBM and MPBN,
     * 2026-12-14). A text that starts with a comma was not measured. */
    if ((vlen == 0 && *p != '\0') || vlen >= sizeof name) {
        snprintf(reason, sizeof reason, "%s from an ND-100 program: '%.60s' (an empty name or a "
                 "name this long) was not measured", call, line ? line : "");
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    for (i = 0; i < vlen; i++) {
        char c = verb[i];
        name[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    name[vlen] = '\0';

    /* The command name is read and looked up as the @ prompt does (mon_command_begin): SINCO 051611B
     * (s3cp_sinco_word) takes the word from the text's first character up to a character that is no letter,
     * digit, * or -, and COMAB 035344B (s3cp_comab) looks it up in 3COMT. Measured from an ND-100 program on
     * lane 2 (nd-lang probes MONNC, MONND, docs/measurements/moncall-70b-lookup-lane2-2026-12-11.md): CC(X),
     * CC(X) HELLO and CC(X)WHO-IS-ON are the command CC; a text that begins with a space is the empty name
     * (record 255), and nothing runs; each printed nothing, back at P+1 with A D T X as loaded. */
    int r;
    {
        S3cpLine sl;
        char word[64];
        size_t wlen = 0, at = 0;
        if (!s3cp_line_set(&sl, line ? line : "", false)) {
            snprintf(reason, sizeof reason, "%s from an ND-100 program: a text longer than the line buffer "
                     "was not measured", call);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        const int w = s3cp_sinco_word(&sl, word, sizeof word, &wlen);
        const int k = (w == S3CP_WORD && wlen < sizeof word)
                          ? s3cp_comab(word, wlen, s3cp_command_record_names, S3CP_COMMAND_RECORDS, &at)
                          : S3CP_NONE;
        if (w == S3CP_LINE_EMPTY || k == S3CP_RECORD_255) {
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (k == S3CP_FOUND) {
            /* The class check, as at the @ prompt: a command of a higher class than the user's (3COMT word 3) prints
             * CR LF, PROTECTED COMMAND, CR LF, back at P+1 with A D T X as loaded, nothing asked or carried out.
             * Measured from an ND-100 program as LANE2 (class 0) on lane 2: UE-, UE, UE-AUTOMATIC-LOGIN (class 2)
             * and PRLS (class 1); as SYSTEM the same UE- ran the command (nd-lang probe MB7A,
             * docs/measurements/monb7-2026-12-14.md section 1). */
            if ((int)s3cp_command_table[at].cls > mon_command_user_class(mon_session()->user)) {
                char text[MON_ERROR_TEXT_MAX];
                say(mon_error_text(MON_ERR_PROTECTED_COMMAND, text, sizeof text));
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            command = s3cp_command_record_names[at];
            rest = (line ? line : "") + sl.pos;
            r = 0;
        } else if (k == S3CP_AMBIGUOUS) {
            r = MON_COMMAND_AMBIGUOUS;
        } else {
            /* No command: the program name is still cut at a space or comma, as before (MONPU). How SINTRAN
             * reads a program name after a failed COMAB from 70B (a ':' or '(' in it) was not measured; a
             * first '(' (S3CP_PAREN) comes here too. */
            r = MON_COMMAND_NO_SUCH;
        }
    }
    if (r == 0) {
        why[0] = '\0';
        /* Carried out as SINTRAN III VSX/500 L did from an ND-100 program, back at P+1 with
         * A D T X as loaded (nd-lang probe MONQJ, lane 2; tests/moncall M70 for CREATE-FILE
         * and DELETE-FILE): CREATE-FILE made the file and printed nothing, again an empty line
         * and FILE ALREADY EXISTS; DELETE-FILE deleted it and printed nothing;
         * TERMINAL-MODE,,N,N,, printed nothing. The same routines as from an ND-500 program. */
        if (allow_commands) {
            int done = MON_COMMAND_NOT_SUPPORTED;
            const MonCommandFn fn = mon_command_at_door(command, MON_DOOR_70B_ND100);
            /* TERMINAL-STATUS's LAST COMMAND (MonSession.last_command): the line as given, its first 20
             * characters (nd-lang probe MPEB: TERM-STAT,,,, in its own row) */
            snprintf(mon_session()->last_command, sizeof mon_session()->last_command, "%.20s", line ? line : "");
            if (fn) done = fn(rest, why, sizeof why);
            if (done == MON_COMMAND_WAIT) return hold_wait(ctx, call);
            if (done == MON_COMMAND_END_PROGRAM) {
                /* LOGOUT (logout_from_program, mon_command_line.c): the program ends with the log-out; MODE
                 * (mode_from_program_in_job): the job was aborted and the program ends (lane 2 MPDB 03) */
                mon_end_program(ctx, strcmp(command, "MODE") == 0 ? "the program's 70B MODE aborted the job"
                                                                  : "the program's 70B logged the terminal out");
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            if (done == MON_COMMAND_DONE) {
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            if (done == MON_COMMAND_ASK) {
                MonSession* s = mon_session();
                const char* given = rest;
                while (*given == ' ') given++;
                if (strlen(given) >= sizeof s->command_ask_params) {
                    snprintf(reason, sizeof reason, "%s from an ND-100 program: the command %s asks, with "
                             "parameters longer than kept here", call, command);
                    mon_request_halt(ctx, reason);
                    return MON_ERROR;
                }
                snprintf(s->command_ask_name, sizeof s->command_ask_name, "%s", command);
                mon_command_ask_params_nd100(command, given, s->command_ask_params, sizeof s->command_ask_params);
                s->command_ask_at = ctx->instruction_address;
                s->command_ask_on = true;
                mon_command_put_text(why);
                return command_ask(ctx, call);
            }
        }
        snprintf(reason, sizeof reason, "%s from an ND-100 program: the command %s (line %.80s) "
                 "is not built here%s%s", call, command, line ? line : "",
                 why[0] ? ": " : "", why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (*p == ',') {
        snprintf(reason, sizeof reason, "%s from an ND-100 program: '%.60s' (a comma after a "
                 "name that is no single command) was not measured", call, line);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r == MON_COMMAND_AMBIGUOUS) {
        /* nd-lang tests/moncall M70 cases 06 (WH), 08 (CRE M70-E:DATA,0) and 12 (C-F
         * M70-H:DATA,0), ND-100 golden, SINTRAN III VSX/500 L on nd100x, two boots: an empty
         * line and AMBIGUOUS COMMAND, the same framing as FILE ALREADY EXISTS above; back at
         * P+1 with A D T X as loaded; nothing carried out. */
        /* Through SINTRAN's error lister, which prints CR LF, the text, CR LF, and nothing when UEFLG bit 2 is set:
         * 317B "LI'" with the bit printed nothing (nd-lang probe M2UF7, lane 2, BUGS M192). */
        mon_print_error_text(0341u); /* AMBIGUOUS COMMAND */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    MonSessionHooks own_hooks;
    const MonSessionHooks* own = &own_hooks;
    mon_session_hooks_of(mon_session(), &own_hooks);
    const bool can = own->start_program || g_start_program;
    if (can) {
        /* A shortened name that fits more than one :PROG: the name in quotes and AMBIGUOUS FILE NAME, nothing
         * started, back at P+1 with A D T X as loaded, the program goes on. Lane 2, SYSTEM, a background program
         * (nd-lang probe MPDC, docs/measurements/lane-b-round11-2026-12-14.md section 3): QQR-AA:PROG and
         * QQR-BB:PROG made, 70B "QQR" printed "QQR" CR LF AMBIGUOUS FILE NAME CR LF, then the next 70B ran. The same
         * lookup as at the @ prompt (mon_file_find_program; BUGS M149 for the forms it still stops on). */
        char found[512], fwhy[200];
        const int fr = mon_file_find_program(name, found, sizeof found, fwhy, sizeof fwhy);
        if (fr == MON_ERR_AMBIGUOUS_FILE_NAME) {
            mon_command_put_text("\"");
            mon_command_put_text(name);
            mon_command_put_text("\"\r\nAMBIGUOUS FILE NAME\r\n");
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        /* A user that is not there, (QQNOUSER)ABC through 317B from an ND-100 program as SYSTEM (nd-lang probe M2CU,
         * lane 2, 2026-12-22): "(QQNOUSER)ABC", CR LF, NO SUCH USER NAME IN MAIN DIRECTORY, CR LF, back at P+1, the
         * program goes on, nothing started. */
        if (fr == MON_ERR_NO_SUCH_USER_MAIN)
        {
            mon_command_put_text("\"");
            mon_command_put_text(name);
            mon_command_put_text("\"\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n");
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        /* A program file of no pages: CR LF, NO SUCH PAGE, CR LF, nothing started, back at P+1, the caller goes on, and
         * the next program after its end reads 0 0 with 321B function 7 (no error kept). Lane 2 as SYSTEM, nd-lang probe
         * M2CE with "EMPTYP" made by CREATE-FILE EMPTYP:PROG,0 (BUGS M42, lane2-commands/M2C.cmds, session log
         * 2026-12-22). The host's starter is not asked. Typed at @ the same file printed one more CR LF and kept error
         * 22B: that path is the host's start, not this one. 70B goes here too: COMSB and UECOM are
         * one body in the carve (mon_work_317B_ExecuteCommand); 70B of an empty file was not run on its own. */
        if (fr == 0) {
            uint32_t pages = 0;
            if (mon_file_host_pages(found, &pages, fwhy, sizeof fwhy) != 0) {
                snprintf(reason, sizeof reason, "%s from an ND-100 program: the pages of '%s' cannot be read: %s", call,
                         name, fwhy);
                mon_request_halt(ctx, reason);
                return MON_ERROR;
            }
            if (pages == 0u) {
                mon_command_put_text("\r\nNO SUCH PAGE\r\n");
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
        }
    }
    const int s = own->start_program ? own->start_program(own->host, name, rest)
                : g_start_program ? g_start_program(name, rest) : -1;
    if (s == 0) {
        /* the caller ends as at its own end (MON 0B: its files closed, the scratch file left
         * open). Measured from an ND-100 caller (lane 2 boot 593, probe M3EA, BUGS M42): the caller's own file was
         * closed and the scratch file stayed open, once the started program had ended; not separated is whether
         * SINTRAN closed it at the start or at that end.
         * CC-100-A ends its scratch file with 73B and starts CC-COM-100 this way; on lane 2
         * CC-COM-100 then compiled the source CC-100-A had put there */
        mon_last_error_program_chained(); /* 321B function 7 in the program started: M2CS, MOZS */
        mon_end_program(ctx, "a program started another program; the caller ends, as under SINTRAN III");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (s == 1) {
        /* the name in quotes, then the error lister (CR LF, the text, CR LF; nothing with UEFLG bit 2: 317B "QQNOSUCH'"
         * with the bit printed "QQNOSUCH" only, nd-lang probe M2UF7, lane 2, BUGS M192) */
        mon_command_put_text("\"");
        mon_command_put_text(name);
        mon_command_put_text("\"");
        mon_print_error_text((uint32_t)MON_ERR_NO_SUCH_FILE_NAME);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    snprintf(reason, sizeof reason, "%s from an ND-100 program: '%s' %s", call, name,
             can ? "may name a program the frontend cannot start (a shortened name?)"
                             : "names no command, and this frontend starts no programs");
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

int mon_command_match(const char* line, const char** command) {
    size_t vlen;
    const char* verb = line_name(line, &vlen, NULL);
    *command = NULL;
    return mon_command_find(1, verb, vlen, command);
}

int mon_command_run(const char* line, char* why, size_t why_max) {
    const char* p;
    const char* verb;
    const char* command = NULL;
    size_t vlen;
    int r;

    verb = line_name(line, &vlen, &p);
    /* A comma straight after the command name is the separator, as a space is: lane 2 set the access for
     * "SET-FI-ACC,DESCRIPTION-FILE:DESC,R,R,RWACD" from an ND-500 program (nd-lang probe M70SF case a,
     * 2026-12-22, the text LINKAGE-LOAD-H02 gives). A comma after spaces is not touched: there it marks an
     * empty first parameter ("LIST-USERS ,TERMINAL"). */
    if (vlen > 0u && verb[vlen] == ',') p = verb + vlen + 1;
    r = mon_command_find(1, verb, vlen, &command);
    if (r == MON_COMMAND_NO_SUCH) {
        if (why && why_max) snprintf(why, why_max, "'%.*s' is no command an ND-500 program may give",
                                     (int)(vlen > 40 ? 40 : vlen), verb);
        return r;
    }
    if (r == MON_COMMAND_AMBIGUOUS) {
        if (why && why_max) snprintf(why, why_max, "'%.*s' fits more than one command an ND-500 "
                                     "program may give", (int)(vlen > 40 ? 40 : vlen), verb);
        return r;
    }
    {
        const MonCommandFn fn = mon_command_at_door(command, MON_DOOR_70B_ND500);
        if (fn) return fn(p, why, why_max);
    }
    if (why && why_max) snprintf(why, why_max, "the command %s is not built here",
                                 command);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* One answer of TERMINAL-MODE (len characters, spaces at both ends removed by the caller):
 * 0 when it asks for what ndmonlib's terminal already does, else MON_COMMAND_NOT_SUPPORTED. */
static int terminal_mode_answer(size_t field, const char* question, const char* a, size_t len,
                                int* page, int* caps, char* why, size_t why_max) {
    /* Empty: no change ("Other answers will give no change in the mode", ND-60.050.06 3.3.12,
     * and the empty fields of the lines below). N or NO: no conversion to capital letters, no
     * dummy characters after CR, no stop on a full page. For the first two ndmonlib's terminal
     * does neither, so there is nothing to change; for the third, NO turns the stop on a full
     * page off (TERMO bit 2). YES to the third turns it on: lane 2 took TERMINAL-MODE,,,YES,
     * without a word and then stopped LIST-FILES after 20 lines (nd-lang
     * docs/measurements/page-stop-lane2-2026-12-09.md; the stop is mon_terminal_page_before).
     * Y to the first (TER-MOD Y N N N, the line SPILL-48 gives) turns capital letters on (TERMO
     * bit 0, as 52B sets it): on lane 2 a typed "a" was then echoed "A" and 1B gave 101B, and
     * after TER-MOD N N N N the same key was echoed "a" and 1B gave 341B (nd-lang probe MOYY), so
     * N to the first turns them off. YES to the first and Y or YES to the second would ask for
     * something not measured; what SINTRAN III does with other text was not measured. */
    if (len == 0) return 0;
    if ((len == 1 && a[0] == 'N') || (len == 2 && a[0] == 'N' && a[1] == 'O')) {
        if (field == 0u) *caps = 0;
        if (field == 2u) *page = 0;
        return 0;
    }
    if (field == 0u && len == 1 && a[0] == 'Y') {
        *caps = 1;
        return 0;
    }
    /* Y to the third as YES: lane 2 took TERMINAL-MODE,,,Y,,,, typed as SYSTEM without a word, then stopped HELP
     * after 20 lines and let 20 more through at each CR (MON lane low 2026-12-23, ~/laneB-keep/qtmpage; the line
     * UE-INSTALL-C gives through 317B) */
    if (field == 2u && ((len == 1 && a[0] == 'Y') || (len == 3 && a[0] == 'Y' && a[1] == 'E' && a[2] == 'S'))) {
        *page = 1;
        return 0;
    }
    if (why && why_max) snprintf(why, why_max, "TERMINAL-MODE: the answer '%.*s' to %s was not "
                                 "measured (only an empty answer, N, Y to the first, and Y or YES to the third)",
                                 (int)(len > 20 ? 20 : len), a, question);
    return MON_COMMAND_NOT_SUPPORTED;
}

int mon_command_terminal_mode(const char* params, char* why, size_t why_max) {
    static const char* const questions[3] = {"CAPITAL LETTERS?", "DELAY AFTER CR?",
                                             "STOP ON FULL PAGE?"};
    const char* p = params ? params : "";
    size_t field = 0;
    int page = -1;   /* the third answer: -1 no change, 0 NO, 1 YES */
    int caps = -1;   /* the first answer: -1 no change, 0 N, 1 Y */

    /* With no answers on the line SINTRAN III asks the three questions on the terminal (at
     * the @ prompt: CAPITAL LETTERS?, DELAY AFTER CR?, STOP ON FULL PAGE?, in that order);
     * from a program that was not measured. */
    if (*p == '\0') return not_measured(why, why_max, "TERMINAL-MODE with no answers (SINTRAN "
                                        "III then asks on the terminal) was not measured from a "
                                        "program");
    /* A comma or a space after the command name separates it from the first answer, and a comma or
     * a space separates the answers: TER-MOD N N N and TER-MOD N N N N printed nothing at the @
     * prompt and from an ND-100 program's 70B, back at P+1 with A D T X as loaded (nd-lang probes
     * MOYC, MOYI on lane 2, docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md). Spaces
     * on both sides of a comma belong to the comma (TERMINAL-MODE ,NO,N,). */
    while (*p == ' ') p++;
    if (*p == ',') p++;
    for (;;) {
        const char* start;
        const char* end;
        while (*p == ' ') p++;
        start = p;
        while (*p && *p != ',' && *p != ' ') p++;
        end = p;
        while (*p == ' ') p++;
        if (field < 3) {
            int r = terminal_mode_answer(field, questions[field], start, (size_t)(end - start),
                                         &page, &caps, why, why_max);
            if (r != 0) return r;
        } else if (end != start && !(end - start == 1 && start[0] == 'N')) {
            /* More than three fields: SINTRAN III said nothing to TERMINAL-MODE,,,,,,, at the @
             * prompt, nor to a fourth answer N (TER-MOD N N N N, probe MOYC); other text in a
             * fourth field was not measured. */
            return not_measured(why, why_max, "TERMINAL-MODE with text other than N after the "
                                              "third answer was not measured");
        }
        field++;
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '\0') break;
        /* otherwise the spaces just passed were the separator */
    }
    /* Every answer was taken: only now the mode changes (TERMO bits 0 and 2, as 52B sets them). */
    if (page >= 0 || caps >= 0) {
        int32_t mode = mon_get_terminal_mode(1u);
        if (page >= 0) mode = page ? (mode | 4) : (mode & ~4);
        if (caps >= 0) mode = caps ? (mode | 1) : (mode & ~1);
        mon_terminal_mode_of(1u, mode);
    }
    return MON_COMMAND_DONE;
}

int mon_command_execute_317(const char* line, char* dom_path, size_t dom_path_max,
                            const char** args, char* why, size_t why_max) {
    const char* p;
    const char* verb;
    const char* command = NULL;
    const char* root;
    char name[64];
    char lit[1024];
    size_t vlen, i;
    int r;
    ConsoleIO* con;

    if (dom_path && dom_path_max) dom_path[0] = '\0';
    verb = line_name(line, &vlen, &p);
    if (args) *args = p;
    if (vlen == 0) return not_measured(why, why_max, "an empty command line was not measured");
    r = mon_command_find(0, verb, vlen, &command);
    if (r == 0) {
        /* TERMINAL-MODE,,N,N,, (the line LED-FORTRAN-A01 gives) printed nothing and came back
         * with the normal return; the caller went on (nd-lang probe G31T, lane 2,
         * docs/measurements/moncall-317b-terminal-mode-2026-12-01.md). */
        {
            const MonCommandFn fn = mon_command_at_door(command, MON_DOOR_317B);
            if (fn) return fn(p, why, why_max);
        }
        /* WHO-IS-ON was carried out with its output and the normal return (probe Q31B);
         * ndmonlib carries out no other command through 317B. */
        if (why && why_max) snprintf(why, why_max, "the command %s is not built "
                                     "through 317B", command);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    if (r == MON_COMMAND_AMBIGUOUS)
        return not_measured(why, why_max, "a name that fits more than one command was not "
                                          "measured through 317B");
    if (vlen >= sizeof name) return not_measured(why, why_max, "a name this long was not measured");
    for (i = 0; i < vlen; i++) {
        char c = verb[i];
        name[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    name[vlen] = '\0';

    /* No command: a :DOM of user SYSTEM that the name shortens, and is not equal to, is
     * started in the caller's place (NC-A -> NC-A06, CAT-CAT5-B -> CAT-CAT5-B06; probes
     * Q31I, Q31K, Q31O). */
    root = mon_config_get_sintran_root();
    if (!strchr(name, ':')) {
        char resolved[1024];
        snprintf(lit, sizeof lit, "%s/SYSTEM/%s.DOM", (root && *root) ? root : ".", name);
        if (!mon_hf_exists(lit)) {
            r = mon_resolve_abbrev(lit, resolved, sizeof resolved);
            if (r == 0) {
                if (dom_path && dom_path_max) snprintf(dom_path, dom_path_max, "%s", resolved);
                return MON_COMMAND_START_PROGRAM;
            }
            if (r == -47)
                return not_measured(why, why_max, "a name that shortens more than one :DOM of "
                                                  "SYSTEM was not measured through 317B");
        }
    }

    /* The full name of an empty :PROG of the own user (BUGS M42; nd-lang probe G31E, lane 2 as LANE2, 2026-12-22,
     * docs/measurements/moncall-m42-empty-program-lane2-2026-12-22.md): EMPTYP made by 70B CREATE-FILE EMPTYP:PROG,0,
     * then 317B 'EMPTYP' printed CR LF, NO SUCH PAGE, CR LF, CR LF and the ND-500 program ended. Nothing is started.
     * A :PROG of the own user with pages, a shortened name, and SYSTEM's empty :PROG were not measured from an
     * ND-500 program and go on to the answer below, as before (an ND-100 :PROG of SYSTEM: Q31C, Q31D). */
    if (!strchr(name, ':')) {
        const char* me = mon_config_get_current_user();
        char sname[96], host[1024], pwhy[160];
        uint32_t pages = 1;
        if (me && *me) {
            snprintf(sname, sizeof sname, "(%s)%s", me, name);
            if (mon_translate_path(sname, "PROG", host, sizeof host) == 0 && mon_hf_exists(host)) {
                if (mon_file_host_pages(host, &pages, pwhy, sizeof pwhy) != 0) return not_measured(why, why_max, pwhy);
                if (pages == 0u) {
                    con = mon_file_table_get_console();
                    if (con && con->write_char) {
                        static const char nsp[] = "\r\nNO SUCH PAGE\r\n\r\n";
                        for (i = 0; nsp[i]; i++) console_put(con, (unsigned char)nsp[i]);
                    }
                    return MON_COMMAND_END_PROGRAM;
                }
            }
        }
    }

    /* Every other name SINTRAN III answered with "" and AMBIGUOUS FILE NAME, the normal
     * return, and the caller went on: the full name of a SYSTEM :DOM (NC-A06), with its type
     * (NC-A06:DOM), a :DOM of the user only (ZQRUN, ZQRU), an ND-100 :PROG in full or
     * shortened (BRF-LINKER-C01, BRF-LINKER), a name that fits several of the user's files
     * (Q31), a name of no file (ZZNOSUCHX); probes Q31A, Q31C to Q31E, Q31J, Q31L to Q31N.
     * The text came at the start of a line; what is printed when the program left the
     * cursor inside a line was not measured. */
    con = mon_file_table_get_console();
    if (con && con->write_char) {
        static const char text[] = "\"\"\r\nAMBIGUOUS FILE NAME\r\n";
        for (i = 0; text[i]; i++) console_put(con, (unsigned char)text[i]);
    }
    return MON_COMMAND_DONE;
}

/* =========================================================================
 * RECORD OF 70B CALLS
 *
 * Every 70B call is written down: one line when it happens (mon_command_record) and a
 * count per command and outcome for the end of the run (mon_command_summary), so it can be
 * seen which commands real programs ask for. Nothing is dropped: a call whose command and
 * outcome do not fit the table any more is still counted, on a line of its own.
 * ========================================================================= */




static const char* action_text(int action) {
    switch (action) {
        case MON_COMMAND_ACT_DONE:    return "carried out";
        case MON_COMMAND_ACT_REFUSED: return "refused 174B";
        default:                      return "stopped";
    }
}

/* One line and one count for a call: `call` names it ("70B COMMND", "317B UECOM"), `asked`
 * is what the summary groups by. */
static void record_call(const char* call, const char* t, const char* asked, int action,
                        const char* why) {
    const char* act = action_text(action);
    int has_why = why && why[0];
    size_t i;

    /* The line. Refused and stopped are always printed. Carried out goes at INFO with the
     * rest of the MON-call log (mon_log_enable, e.g. ND500X_MONLOG), where every handler's
     * normal work is logged; the summary counts it either way. */
    if (action == MON_COMMAND_ACT_DONE) {
        mon_log(MON_LOG_INFO, "MON %s: '%s' -> %s: %s", call, t, asked, act);
    } else {
        mon_log_always(MON_LOG_WARN, "MON %s: '%s' -> %s: %s%s%s%s", call, t, asked, act,
                       has_why ? " (" : "", has_why ? why : "", has_why ? ")" : "");
    }

    for (i = 0; i < mon_session()->command_count; i++) {
        if (strcmp(mon_session()->commands[i].asked, asked) == 0 && strcmp(mon_session()->commands[i].action, act) == 0) {
            mon_session()->commands[i].count++;
            return;
        }
    }
    if (mon_session()->command_count < MON_COMMAND_RECORDS) {
        MonCommandRecord* r = &mon_session()->commands[mon_session()->command_count++];
        snprintf(r->asked, sizeof r->asked, "%s", asked);
        snprintf(r->action, sizeof r->action, "%s", act);
        r->count = 1;
    } else {
        mon_session()->commands_lost++;
    }
}

void mon_command_record(const char* text, int match, const char* command, int action,
                        const char* why) {
    char asked[48];
    const char* t = text ? text : "";
    const char* verb;
    size_t vlen;

    verb = line_name(t, &vlen, NULL);
    if (vlen > 30) vlen = 30;
    if (match == 0 && command) {
        snprintf(asked, sizeof asked, "%s", command);
    } else {
        snprintf(asked, sizeof asked, "%.*s (%s)", (int)vlen, verb,
                 match == MON_COMMAND_AMBIGUOUS ? "ambiguous" : "no match");
    }
    record_call("70B COMMND", t, asked, action, why);
}

void mon_command_record_317(const char* text, int action, const char* why) {
    char asked[48];
    const char* t = text ? text : "";
    const char* verb;
    size_t vlen;

    /* 317B names a program to run (e.g. NC's CAT-CAT5-B), not a command of the list: the
     * summary groups by that first word, marked 317B. */
    verb = line_name(t, &vlen, NULL);
    if (vlen > 30) vlen = 30;
    snprintf(asked, sizeof asked, "317B %.*s", (int)vlen, verb);
    record_call("317B UECOM", t, asked, action, why);
}

size_t mon_command_record_get(size_t index, const char** asked, const char** action,
                              unsigned* count) {
    if (index < mon_session()->command_count) {
        if (asked) *asked = mon_session()->commands[index].asked;
        if (action) *action = mon_session()->commands[index].action;
        if (count) *count = mon_session()->commands[index].count;
    }
    return mon_session()->command_count;
}

void mon_command_record_reset(void) {
    mon_session()->command_count = 0;
    mon_session()->commands_lost = 0;
}

void mon_command_summary(void) {
    size_t i;
    unsigned total = mon_session()->commands_lost;
    for (i = 0; i < mon_session()->command_count; i++) total += mon_session()->commands[i].count;
    if (total == 0) return; /* no 70B call in this run */
    mon_log_always(MON_LOG_WARN, "MON 70B/317B command summary: %u call%s", total,
                   total == 1 ? "" : "s");
    for (i = 0; i < mon_session()->command_count; i++) {
        mon_log_always(MON_LOG_WARN, "  %5u  %-32s %s", mon_session()->commands[i].count, mon_session()->commands[i].asked,
                       mon_session()->commands[i].action);
    }
    if (mon_session()->commands_lost) {
        mon_log_always(MON_LOG_WARN, "  %5u  calls of more than %d different commands; each has "
                       "its own line above", mon_session()->commands_lost, MON_COMMAND_RECORDS);
    }
}

/* ------------------------------------------------------------------
 * LIST-FILES, COPY-FILE, a program typed by name, and AMBIGUOUS COMMAND, as SINTRAN III
 * VSX/500 L did them at the @ prompt (lane 2, logged in as LANE2; nd-lang
 * docs/measurements/sintran-commands-2026-12-02.md, runs r2 and r3).
 * ------------------------------------------------------------------ */

static int ask(char* why, size_t why_max, const char* prompt) {
    if (why && why_max) snprintf(why, why_max, "%s", prompt);
    return MON_COMMAND_ASK;
}

/* The parameter text cut into fields at ',' (no field holds a comma); spaces at the ends
 * of the whole text are dropped. Returns the number of fields, or -1 when a field has a
 * space in it or there are more than max (forms not measured). */
static int split_fields(const char* params, char fields[][96], int max) {
    const char* p = params ? params : "";
    const char* end;
    int n = 0;
    size_t k = 0;
    while (*p == ' ') p++;
    end = p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\r' || end[-1] == '\n')) end--;
    if (p == end) return 0;
    fields[0][0] = '\0';
    for (; p < end; p++) {
        if (*p == ',') {
            fields[n][k] = '\0';
            if (++n >= max) return -1;
            k = 0;
            fields[n][0] = '\0';
            continue;
        }
        if (*p == ' ' || k + 1 >= sizeof fields[0]) return -1;
        fields[n][k++] = *p;
    }
    fields[n][k] = '\0';
    return n + 1;
}

/* A printed refusal of a named file: CR LF, "NAME" in quotes, CR LF, the text, CR LF (COPY-FILE
 * NOSUCH:DATA, r2). */
static void say_named(const char* name, uint32_t code) {
    char text[MON_ERROR_TEXT_MAX];
    mon_command_put_text("\r\n\"");
    mon_command_put_text(name);
    if (code == (uint32_t)MON_ERR_NO_SUCH_FILE_NAME)
    {
        /* The text through SINTRAN's error lister (CR LF, the text, CR LF; nothing with UEFLG bit 2): COPY-FILE
         * "M2UFQ:DATA",QQNOSUCH:DATA with the bit printed CR LF "QQNOSUCH:DATA" only, at @ and through 317B
         * (nd-lang probe M2UF7, lane 2, BUGS M192). The other codes were not measured with the bit and print as before. */
        mon_command_put_text("\"");
        mon_print_error_text(code);
        return;
    }
    /* 321B function 7 then gives the code and 3, as after NO SUCH FILE NAME above: 000026B 000003B after COPY-FILE
     * with a source on a directory not entered (lane 2, probe UE7 through 317B, new-planc
     * tools/image/nd100-probes/UE7.MAC, 2026-12-23; the instruction lane saw the same after INSTALL-DS-D's COPY-FILE).
     * The other codes here were not measured with function 7 and are not stored (BUGS.md M42). */
    if (code == (uint32_t)MON_ERR_DIRECTORY_NOT_ENTERED)
        mon_last_error_set(code);
    mon_command_put_text("\"\r\n");
    mon_command_put_text(mon_error_text(code, text, sizeof text));
    mon_command_put_text("\r\n");
}

static int is_name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

void mon_command_put_line(MonCommandLines* lines, const char* s) {
    size_t len;
    if (!lines) {
        mon_command_put_text(s);
        return;
    }
    len = strlen(s);
    /* one byte more for the NUL after the text: buf is a C string after every line (callers search it with
     * strstr; without the NUL that read past the end, AddressSanitizer in test_fa_client) */
    if (lines->n + len + 1u > lines->cap) {
        const size_t cap = (lines->n + len + 1u) * 2u;
        char* p = realloc(lines->buf, cap);
        if (!p) {
            lines->no_memory = 1;
            return;
        }
        lines->buf = p;
        lines->cap = cap;
    }
    memcpy(lines->buf + lines->n, s, len);
    lines->n += len;
    lines->buf[lines->n] = '\0';
}

/* A listing's refusal: printed, or kept until the output file is there. */
/* The COSMOS file-access client's hook for a name on another system (mon_command.h, BUGS.md M91). */
static void remote_put(void* ctx, const char* line);
static MonCommandRemoteFiles s_remote_files;
static int s_remote_set;

void mon_command_set_remote_files(const MonCommandRemoteFiles* hook) {
    if (hook && hook->start && hook->poll && hook->drop) {
        s_remote_files = *hook;
        s_remote_set = 1;
    } else {
        memset(&s_remote_files, 0, sizeof s_remote_files);
        s_remote_set = 0;
    }
}

int mon_command_remote_poll_lines(MonCommandLines* lines, char* why, size_t why_max) {
    if (!s_remote_set)
        return not_measured(why, why_max, "the links to other systems were taken away while the command ran");
    return s_remote_files.poll(remote_put, lines, why, why_max);
}

void mon_command_remote_drop(MonSession* s) {
    if (s_remote_set && s) s_remote_files.drop(s);
}

static void remote_put(void* ctx, const char* line) {
    mon_command_put_line((MonCommandLines*)ctx, line);
}

/* A name that starts with a system name: A-Z, 0-9, - then ( or . (mon_fa_client.h). A local
 * file name has neither there. */
static int is_remote_name(const char* p) {
    const char* s = p;
    while (is_name_char(*p)) p++;
    return p != s && (*p == '(' || *p == '.');
}

int mon_command_is_remote_name(const char* name) {
    return name ? is_remote_name(name) : 0;
}

static int remote_files(int command, const char* name, MonCommandLines* lines, char* why, size_t why_max) {
    const char* me = mon_config_get_current_user();
    (void)lines; /* the lines come at the end, through mon_command_remote_poll_lines */
    if (!s_remote_set)
        return not_measured(why, why_max, "files on other systems cannot be reached here: this program "
                            "has no links to other systems"); /* BUGS.md M91 */
    return s_remote_files.start(command, name, me ? me : "", why, why_max);
}

static int list_refuse(MonCommandLines* lines, uint32_t code) {
    if (lines) lines->error = code;
    else mon_print_error_text(code);
    return MON_COMMAND_DONE;
}

int mon_command_list_files(const char* params, char* why, size_t why_max) {
    return mon_command_list_files_to(params, NULL, why, why_max);
}

static int list_files_core(const char *params, MonCommandLines *lines, bool stats, char *why,
                           size_t why_max);

int mon_command_list_files_to(const char* params, MonCommandLines* lines, char* why, size_t why_max) {
    return list_files_core(params, lines, false, why, why_max);
}

/* FILE-STATISTICS <file>,TERMINAL: the files LIST-FILES would list, each with its block in place of the one line
 * (FILST and LIFIL share the parameter read, S3FS 155476B and 155500B; lane 2: QQF gave every file it starts, no
 * question, and a file the caller may not read nothing at all, nd-lang docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md sections 5.12 and 5.14). */
int mon_command_file_statistics_to(const char *params, MonCommandLines *lines, char *why,
                                   size_t why_max)
{
    return list_files_core(params, lines, true, why, why_max);
}

/* One file of an entered directory's user: its FILE number and "NAME:TYPE". */
typedef struct {
    long number;
    char name_type[100];
} EnteredFile;

static int entered_order(const void* a, const void* b) {
    const long x = ((const EnteredFile*)a)->number, y = ((const EnteredFile*)b)->number;
    return x < y ? -1 : x > y;
}

/* LIST-FILES of a user on an entered directory other than the main one (a mounted disc or floppy). Lane 2, FLE2
 * (nd-lang docs/measurements/core-round29-2026-12-14.md, SYSTEM, the UE floppy 210518C03-SW-01D entered):
 * LIST-FILES (210518C03-SW-01D:FLOPPY-USER),TERMINAL listed one line a file, "FILE n : (DIR:USER)NAME:TYPE;1", in
 * the floppy's own file numbers (FILE 0 UE-ERMSG-EN-D00:ERR to FILE 16 UE-ACTIV-SW-C02:RPRT, not in name order).
 * The numbers are the disc's: the host gives each file's as ndfs.file_number in its side data (sintranx
 * sx_discs.c, norskdata-ndfs file_number); a file it gives none for stops by name and is never numbered here.
 * Measured as SYSTEM only: another user's listing (its read rights on the disc) stops by name. */
static int list_entered(MonCommandLines* lines, const SintranFileName* owner, const char* name, const char* type,
                        char* why, size_t why_max) {
    MonDirectoryInfo d;
    char folder[512], path[800], line[300];
    MonHostName* hn = NULL;
    size_t hn_n = 0, n = 0;
    EnteredFile* files;
    const char* me = mon_config_get_current_user();
    if (!me || strcasecmp(me, "SYSTEM") != 0)
        return not_measured(why, why_max, "LIST-FILES of an entered directory by a user other than SYSTEM "
                                          "(only SYSTEM was measured)");
    if (mon_directory_find(owner->dir, &d) != 0 || d.host_root[0] == '\0')
        return not_measured(why, why_max, "LIST-FILES of an entered directory the host gives no folder for");
    snprintf(folder, sizeof folder, "%s/%s", d.host_root, owner->user);
    const int r = mon_hf_names(folder, &hn, &hn_n);
    if (r < 0) return not_measured(why, why_max, "LIST-FILES of an entered directory the host could not list");
    files = malloc(sizeof *files * (hn_n ? hn_n : 1u));
    if (!files) {
        mon_hf_names_free(hn);
        return not_measured(why, why_max, "no memory for the listing");
    }
    for (size_t i = 0; i < hn_n; i++) {
        const char* host = hn[i];
        const char* dot = strrchr(host, '.');
        char fwhy[200];
        long number = 0;
        if (mon_xat_is_side_file(host) || !dot || dot == host) continue;   /* a name with no type is no file */
        const size_t base = (size_t)(dot - host);
        if (strncmp(host, name, strlen(name)) != 0 || strlen(name) > base) continue;
        if (strncmp(dot + 1, type, strlen(type)) != 0) continue;
        snprintf(path, sizeof path, "%s/%s", folder, host);
        const int g = mon_xat_get_number(path, "ndfs.file_number", &number, fwhy, sizeof fwhy);
        if (g != 1 || number < 0) {
            /* the text first: host points into hn */
            snprintf(line, sizeof line, "LIST-FILES of an entered directory: the host gives no file number for "
                     "%s (%s)", host, g < 0 ? fwhy : "no ndfs.file_number");
            free(files);
            mon_hf_names_free(hn);
            return not_measured(why, why_max, line);
        }
        files[n].number = number;
        snprintf(files[n].name_type, sizeof files[n].name_type, "%.*s:%s", (int)base, host, dot + 1);
        n++;
    }
    mon_hf_names_free(hn);
    qsort(files, n, sizeof *files, entered_order);
    for (size_t i = 0; i < n; i++) {
        snprintf(line, sizeof line, "FILE %ld : (%s:%s)%s;1\r\n", files[i].number, d.name, owner->user,
                 files[i].name_type);
        mon_command_put_line(lines, line);
    }
    free(files);
    return MON_COMMAND_DONE;
}

/* stats: FILE-STATISTICS in place of LIST-FILES (the stop texts name the command). */
static int list_files_core(const char *params, MonCommandLines *lines, bool stats, char *why,
                           size_t why_max)
{
    const char *const cmd = stats ? "FILE-STATISTICS" : "LIST-FILES";
    char stop[200];
    char caps[CAPS_MAX];
    params = names_in_capitals(params, caps, sizeof caps);
    if (!params) return not_measured(why, why_max, "a parameter text this long");
    char f[4][96];
    char user[64], name[64], type[16], given_user[64], given_dir[64];
    const char* p;
    size_t k;
    int n = split_fields(params, f, 4);
    int r;
    MonFileListEntry* list;
    size_t count = 0, i;

    if (n < 0) return not_measured(why, why_max, "LIST-FILES with more than three parameters or "
                                   "a space in one");
    /* LIST-FILES alone asked FILE NAME: then OUTPUT FILE: (r2); LIST-FILES , and LIST-FILES
     * ABC, asked OUTPUT FILE: (r2). The front end asks and calls again with
     * "<file name>,<output file>"; an empty answer to OUTPUT FILE: listed on the terminal as
     * ,TERMINAL does, so it is passed as TERMINAL. */
    if (n == 0) return ask(why, why_max, "FILE NAME: ");
    if (n == 1 || (n == 2 && f[1][0] == '\0')) return ask(why, why_max, "OUTPUT FILE: ");
    /* LIST-FILES reads two parameters (S3FS LIFIL 155521B CLPAR, then COLFI); what follows is not read, and an
     * empty output file is the terminal (COLFI 033604B-033617B). LIST-FILES ,, and LIST-FILES,,,, listed every
     * file of the user (lane 2, nd-lang docs/measurements/command-params-lane2-2026-12-09.md). */
    if (n == 3) {
        n = 2;
        if (f[1][0] == '\0') snprintf(f[1], sizeof f[1], "TERMINAL");
    }
    if (n != 2) return not_measured(why, why_max, "LIST-FILES with more than three parameters");
    if (strcmp(f[1], "TERMINAL") != 0)
        return not_measured(why, why_max, "LIST-FILES to an output file other than TERMINAL "
                            "(only a name that is no file was measured: NO SUCH FILE NAME)");

    p = f[0];
    if (stats && is_remote_name(p))
        return not_measured(why, why_max, "FILE-STATISTICS of a remote file: not measured");
    if (is_remote_name(p)) return remote_files(MON_COMMAND_REMOTE_LIST, p, lines, why, why_max);
    /* The file name: [(USER)][NAME][:TYPE][;VERSION], each part may be empty. */
    if (*p == '"') {                     /* LIST-FILES "ABC",TERMINAL (r3) */
        return list_refuse(lines, MON_ERR_ILLEGAL_CHARACTER);
    }
    given_user[0] = name[0] = type[0] = '\0';
    given_dir[0] = '\0';
    if (*p == '(') {
        p++;
        for (k = 0; is_name_char(*p); p++) {
            if (k + 1 >= sizeof given_user) return not_measured(why, why_max, "a user name this long");
            given_user[k++] = *p;
        }
        given_user[k] = '\0';
        if (*p == ':') {
            /* "(DIR:USER)": (P:D-U)CONV listed DOMAIN-USER's CONVERT-DOM-A03:DOM (lane 2, nd-lang
             * docs/measurements/short-names-lane2-2026-12-19.md section 2) */
            if (k >= sizeof given_dir) return not_measured(why, why_max, "a directory name this long");
            memcpy(given_dir, given_user, k + 1u);
            p++;
            for (k = 0; is_name_char(*p); p++) {
                if (k + 1 >= sizeof given_user) return not_measured(why, why_max, "a user name this long");
                given_user[k++] = *p;
            }
            given_user[k] = '\0';
        }
        if (*p != ')' || k == 0)
        {
            snprintf(stop, sizeof stop, "%s with a user part other than (A-Z, 0-9, -)", cmd);
            return not_measured(why, why_max, stop);
        }
        p++;
        if (*p == '.') {
            /* (SYS). : a remote form with no system name in front. Lane 2, where the remote file-access
             * programs are not loaded, asked OUTPUT FILE: and printed FILE-ACCESS REENTRANT SEGMENTS NOT LOADED
             * (260B; nd-lang docs/measurements/command-params-lane2-2026-12-09.md). With a COSMOS file-access client
             * in this host it was not measured, and it is not the client's SYS(USER). form (is_remote_name). */
            if (stats)
                return not_measured(why, why_max, "FILE-STATISTICS (USER). : not measured");
            if (!s_remote_set) return list_refuse(lines, 0260u /* mon_error_text.c */);
            return not_measured(why, why_max, "LIST-FILES (USER). with no system name while a COSMOS "
                                "file-access client is there (not measured)");
        }
    }
    for (k = 0; is_name_char(*p); p++) {
        if (k + 1 >= sizeof name) return not_measured(why, why_max, "a file name this long");
        name[k++] = *p;
    }
    name[k] = '\0';
    if (*p == ':') {
        p++;
        for (k = 0; is_name_char(*p); p++) {
            if (k + 1 >= sizeof type) return not_measured(why, why_max, "a file type this long");
            type[k++] = *p;
        }
        type[k] = '\0';
    }
    if (*p == ';') {                     /* ABC;1 listed as ABC did (r3) */
        p++;
        if (*p < '0' || *p > '9') return not_measured(why, why_max, "a version that is not a number");
        while (*p >= '0' && *p <= '9') p++;
        if (!(p[-1] == '1' && p[-2] == ';'))
        {
            snprintf(stop, sizeof stop, "%s with a version other than ;1", cmd);
            return not_measured(why, why_max, stop);
        }
    }
    if (*p)
    {
        snprintf(stop, sizeof stop,
                 "%s with a character other than A-Z, 0-9, -, :, ; and brackets in the file name",
                 cmd);
        return not_measured(why, why_max, stop);
    }

    if (given_user[0]) {
        /* The directory and user, whole or short, as every command finds them (mon_name_owner): (UT)LIN and
         * (P:D-U)CONV listed, (S)HELLO AMBIGUOUS USER NAME, (PACK-T:SYSTEM)HELLO DIRECTORY NOT ENTERED (lane 2,
         * short-names-lane2-2026-12-19.md section 2); (NOUSER)X and (NOUSER) NO SUCH USER NAME IN MAIN
         * DIRECTORY (r3) */
        SintranFileName owner;
        memset(&owner, 0, sizeof owner);
        if (strlen(given_user) >= sizeof owner.user || strlen(given_dir) >= sizeof owner.dir)
            return not_measured(why, why_max, "a user or directory name this long");
        for (k = 0; given_user[k]; k++) owner.user[k] = (char)toupper((unsigned char)given_user[k]);
        for (k = 0; given_dir[k]; k++) owner.dir[k] = (char)toupper((unsigned char)given_dir[k]);
        r = mon_name_owner(&owner, why, why_max);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r) return list_refuse(lines, (uint32_t)r);
        if (owner.dir[0])
        {
            if (stats)
            {
                snprintf(stop, sizeof stop, "%s of another directory than the main one (not measured)", cmd);
                return not_measured(why, why_max, stop);
            }
            return list_entered(lines, &owner, name, type, why, why_max);
        }
        if (strlen(owner.user) >= sizeof user) return not_measured(why, why_max, "a user name this long");
        memcpy(user, owner.user, strlen(owner.user) + 1u);
    } else {
        const char* me = mon_config_get_current_user();
        if (!me || !me[0]) return not_measured(why, why_max, "no logged-in user is set");
        for (k = 0; me[k] && k + 1 < sizeof user; k++) user[k] = (char)toupper((unsigned char)me[k]);
        user[k] = '\0';
    }

    list = malloc(sizeof *list * 4096u);
    if (!list) return not_measured(why, why_max, "no memory for the listing");
    r = mon_file_list(user, name, type, list, 4096u, &count, why, why_max);
    if (r) {
        free(list);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    /* No file of a user with no pages reserved: NO SPACE IN DEFAULT DIRECTORIES ((RT),TERMINAL and
     * (FLOPPY-USER)X,TERMINAL on lane 2, short-names-lane2-2026-12-19.md section 5, BUGS M170) */
    if (count == 0 && mon_config_user_has_no_pages(user)) {
        free(list);
        if (stats)
            return not_measured(why, why_max,
                                "FILE-STATISTICS of a user with no pages reserved: not measured");
        return list_refuse(lines, (uint32_t)MON_ERR_NO_SPACE_DEFAULT_DIR);
    }
    /* One line a file, CR LF after each, nothing before the first and nothing when no file
     * fits (NOSUCH,TERMINAL and (RONNY),TERMINAL printed nothing; r3):
     *     FILE 0 : (PACK-ONE:LANE2)ABCDEF:DATA;1
     * the object index in decimal (FILE 10, FILE 82), the directory PACK-ONE (the one pack of
     * lane 2, as 327B gives it) and version 1 (the host keeps one version). */
    for (i = 0; i < count; i++) {
        char line[256];
        if (stats)
        {
            /* the blocks back to back, no line between them (5.12 case 5) */
            static char block[2048];
            size_t len = 0;
            r = mon_file_statistics_block(user, list[i].name_type, block, sizeof block, &len, why,
                                          why_max);
            if (r)
            {
                free(list);
                return r == MON_FILE_DELETE_STOP ? MON_COMMAND_NOT_SUPPORTED
                                                 : list_refuse(lines, (uint32_t)r);
            }
            mon_command_put_line(lines, block);
            continue;
        }
        snprintf(line, sizeof line, "FILE %u : (PACK-ONE:%s)%s;1\r\n", list[i].object_index, user,
                 list[i].name_type);
        mon_command_put_line(lines, line);
    }
    free(list);
    return MON_COMMAND_DONE;
}

int mon_command_copy_file(const char* params, char* why, size_t why_max) {
    char caps[CAPS_MAX];
    params = names_in_capitals(params, caps, sizeof caps);
    if (!params) return not_measured(why, why_max, "a parameter text this long");
    char f[4][96];
    int n = split_fields(params, f, 4);

    if (n < 0 || n > 2) return not_measured(why, why_max, "COPY-FILE with more than two "
                                            "parameters or a space in one");
    /* COPY-FILE alone asked DESTINATION FILE: then SOURCE FILE:; COPY-FILE "NEWA:DATA" asked
     * SOURCE FILE: (r2). The front end asks and calls again with "<destination>,<source>". */
    if (n == 0) return ask(why, why_max, "DESTINATION FILE: ");
    if (n == 1 || f[1][0] == '\0') return ask(why, why_max, "SOURCE FILE: ");
    if (f[0][0] == '\0') return not_measured(why, why_max, "COPY-FILE with an empty destination");
    return mon_command_copy_file_given(f[0], f[1], why, why_max);
}

int mon_command_copy_file_given(const char* dest_text, const char* src_text, char* why, size_t why_max) {
    char f[2][96];
    char dest[96];
    int dest_new = 0, side = 0, r;
    size_t len;
    if (strlen(dest_text) >= sizeof f[0] || strlen(src_text) >= sizeof f[1])
        return not_measured(why, why_max, "a COPY-FILE parameter this long");
    for (len = 0; dest_text[len]; len++) f[0][len] = (char)toupper((unsigned char)dest_text[len]);
    f[0][len] = '\0';
    for (len = 0; src_text[len]; len++) f[1][len] = (char)toupper((unsigned char)src_text[len]);
    f[1][len] = '\0';
    if (f[0][0] == '\0' || f[1][0] == '\0') {
        /* An empty name is the abbreviation every file of the user fits. Lane 2, LANE2 with three files
         * (nd-lang docs/measurements/command-params-lane2-2026-12-09.md): an empty source (C6 ,A; C7,,; ,,) printed
         * "" and AMBIGUOUS FILE NAME before the destination was looked at; an empty destination with the source A
         * found (,A) the same. Fewer than two files, and an empty destination with a source that is not one
         * file's full name, were not measured. */
        const char* me = mon_config_get_current_user();
        char user[64];
        MonFileListEntry* all;
        size_t count = 0, k;
        if (!me || !me[0]) return not_measured(why, why_max, "no logged-in user is set");
        for (k = 0; me[k] && k + 1 < sizeof user; k++) user[k] = (char)toupper((unsigned char)me[k]);
        user[k] = '\0';
        all = malloc(sizeof *all * 4096u);
        if (!all) return not_measured(why, why_max, "no memory for the file list");
        if (mon_file_list(user, "", "", all, 4096u, &count, why, why_max) != 0) {
            free(all);
            return MON_COMMAND_NOT_SUPPORTED;
        }
        if (f[1][0] != '\0') {
            /* the source must be one file named in full: NAME:TYPE as listed, or a NAME only one file has (A was
             * A:SYMB beside AB:DATA on lane 2) */
            size_t exact = 0;
            for (k = 0; k < count; k++) {
                const char* nt = all[k].name_type;
                const size_t len = strlen(f[1]);
                if (strcmp(nt, f[1]) == 0 || (!strchr(f[1], ':') && strncmp(nt, f[1], len) == 0 && nt[len] == ':'))
                    exact++;
            }
            if (exact != 1) count = 0;
        }
        free(all);
        if (count < 2)
            return not_measured(why, why_max, "COPY-FILE with an empty name and fewer than two files, or an empty "
                                "destination with a source not named in full (not measured)");
        say_named("", (uint32_t)MON_ERR_AMBIGUOUS_FILE_NAME);
        return MON_COMMAND_DONE;
    }
    if (is_remote_name(f[0]) || is_remote_name(f[1])) {
        char both[2 * sizeof f[0] + 2];
        snprintf(both, sizeof both, "%s,%s", f[0], f[1]);
        return remote_files(MON_COMMAND_REMOTE_COPY, both, NULL, why, why_max);
    }
    len = strlen(f[0]);
    if (f[0][0] == '"') {
        /* "NAME" in quotes: a new file (r2, r3) */
        if (len < 3 || f[0][len - 1] != '"')
            return not_measured(why, why_max, "COPY-FILE with an unclosed quote");
        memcpy(dest, f[0] + 1, len - 2);
        dest[len - 2] = '\0';
        dest_new = 1;
    } else {
        /* f[0] is one row of f[2][96] and dest is 96 bytes, so len < sizeof dest; a copy of
         * len + 1 bytes takes the name and its NUL. snprintf here made gcc -O3 -Werror stop
         * (format-truncation: it took f[0] as up to the whole 192-byte array). */
        _Static_assert(sizeof f[0] == sizeof dest, "dest holds one field");
        memcpy(dest, f[0], len + 1);
    }
    if (strchr(dest, '"') || strchr(f[1], '"'))
        return not_measured(why, why_max, "COPY-FILE with a quote in the source or inside the "
                            "destination");
    if (!dest_new && strcmp(dest, "TERMINAL") == 0) {
        /* The terminal as the destination (lane 2, SYSTEM, MON lane low boot 23, WSL ~/mlow-keep/b23-transcript.txt):
         * COPY-FILE TERMINAL,QLU:TEMP printed "TERMINAL" and NOT MASS STORAGE FILE, and the source was left open:
         * LIST-OPEN-FILES named it (101B, with the scratch file 100B) and LIST-USERS ,QLU:TEMP then gave FILE ALREADY
         * OPEN. So the source is opened for read (COPY-FILE opens it so, r1 of section 5) and not closed. A source that
         * does not open, and TERM or (SYSTEM)TERMINAL as the destination, were not measured. */
        const int no = mon_file_open(f[1], "SYMB", ACCESS_SEQ_READ);
        if (no < FILE_NUMBER_MIN)
            return not_measured(why, why_max, "COPY-FILE to TERMINAL with a source that does not open");
        say_named(dest, 0133u); /* NOT MASS STORAGE FILE */
        return MON_COMMAND_DONE;
    }
    r = mon_file_copy(dest, dest_new, f[1], &side, why, why_max);
    if (r == 0) return MON_COMMAND_DONE; /* nothing printed (r2, r3) */
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    /* The refusals measured, each printed with the name as typed (r2, r3) */
    /* The (DIRECTORY:USER) part, whole or short (mon_name_owner; lane 2, SYSTEM: nd-lang
     * docs/measurements/round19-lane2-2026-12-13.md section 3 and short-names-lane2-2026-12-19.md): 026B
     * DIRECTORY NOT ENTERED ((NOSUCH:SYSTEM), (PACK-T:SYSTEM)), 045B AMBIGUOUS USER NAME ((S), (R), both
     * sides), 046B NO SUCH USER NAME ((PACK-ONE:NOSUCH)), 047B ((SYSTEM-X), (PACK-ONE) the user PACK-ONE);
     * 106B NOT WRITE ACCESS for another user's destination that is there ((RO)TE). */
    const int owner_error = r == MON_ERR_DIRECTORY_NOT_ENTERED || r == 045 || r == 046 ||
                            r == MON_ERR_NO_SPACE_DEFAULT_DIR; /* (RT)X, a user with no pages (section 5) */
    if ((side == 1 && (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_FILE_ALREADY_EXISTS ||
                       r == MON_ERR_NOT_DIRECTORY_ACCESS || r == MON_ERR_NO_SUCH_USER_MAIN ||
                       r == MON_ERR_AMBIGUOUS_FILE_NAME || r == MON_ERR_NOT_WRITE_ACCESS || owner_error)) ||
        (side == 2 && (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_NOT_READ_ACCESS ||
                       r == MON_ERR_NO_SUCH_USER_MAIN || r == MON_ERR_AMBIGUOUS_FILE_NAME || owner_error))) {
        /* AMBIGUOUS FILE NAME: COPY-FILE C6 ,A and C7,, printed "" (an empty source, every file fits) and COPY-FILE ,A
         * the same for the empty destination (lane 2, nd-lang docs/measurements/command-params-lane2-2026-12-09.md) */
        say_named(side == 1 ? dest : f[1], (uint32_t)r);
        return MON_COMMAND_DONE;
    }
    if (why && why_max) snprintf(why, why_max, "COPY-FILE answer %d for the %s has no measured "
                                 "text", r, side == 1 ? "destination" : "source");
    return MON_COMMAND_NOT_SUPPORTED;
}

/* RECOVER 070134B (S3CP-PARSER RECOVER-AND-CC.md): the name is read by GPAR 035720B with the text 031303B (SS,
 * SUBSYSTEM NAME:): from the line's start, after spaces, up to a space, comma or CR, any characters, in capitals as
 * TCI/ETCI read it (mon_s3cp.c). Then the reentrant subsystem table (044002B, reentrant_lookup below), and when the
 * name is no subsystem one MON 50 OPEN (070374B); a name that does not open prints "NAME" and the OPEN's error text,
 * whatever the error (070467B-070503B). */

/* RECOVER 070150B-070310B, B-174 = 1 (a word typed at @):
 *   - a name starting with '(' does not look at the table (070153B-070160B);
 *   - ABLOO 035351B walks the table in its order with ABL1, the same rule as the commands (s3cp_abl1): the first exact
 *     name wins at once, one shortening is found, two shortenings are -2 (ITEM2-NAME-COMPARE-COMAB.md section 4).
 *     ABLOO skips no record. The typed word is ABL1's: from the name's start to the first character that is not a
 *     letter, digit, '*' or '-';
 *   - -2: MON 64 with 343B, AMBIGUOUS SUBSYSTEM (070276B-070306B), and RECOVER returns: no file is opened;
 *   - -1: the file path (070310B -> 070374B);
 *   - found: the class word of the record (045503B + index) against the user's class B-141 (070172B-070212B), 342B
 *     PROTECTED COMMAND when the user's class is lower; else the start at 070213B.
 * ndmonlib's table is MonSegmentTable.reentrant in the order made (LIST-REENTRANT's order). The start itself
 * (070213B: bits in 145462B and 145602B, resident LAMDI 021140B, resident 014164B with A = record word 1: ACT1S :=
 * B-117 and MON 167 AttachSegment; NDInsight re/command-processor/REENTRANT-START) is the caller's: it gets
 * MON_COMMAND_START_REENTRANT, reads mon_command_reentrant_found() and enters the pages with mon_nd100_reentrant_enter.
 * 070002B (record word 1 177777B, the ND-500 standard domains) has no record here. The retry at 070264B-070267B (GNSRE
 * 004325B changed during the walk: walk again)
 * has nothing to do here: the table does not change while one call runs.
 * Returns REENTRANT_NOT_FOUND when the file path is to be taken, or a MON_COMMAND_* value. */
#define REENTRANT_NOT_FOUND 100
/* The subsystem found last, on this thread (mon_command_reentrant_found). */
static _Thread_local MonReentrant s_found;
static int reentrant_lookup(const char* name, char* why, size_t why_max) {
    const char* names[MON_REENTRANT_MAX];
    size_t n = 0, at = 0, len = 0;
    char text[MON_ERROR_TEXT_MAX];
    if (name[0] == '(') return REENTRANT_NOT_FOUND;
    while (name[len] && (s3cp_class((unsigned char)name[len]) || name[len] == '-')) len++;
    for (const MonReentrant* e; n < MON_REENTRANT_MAX && (e = mon_reentrant_at(n)) != NULL; n++) names[n] = e->name;
    if (n == 0) return REENTRANT_NOT_FOUND;
    if (len == 0) return not_measured(why, why_max, "a program name with no letter or digit first (ABL1 on an "
                                                    "empty word against the reentrant table)");
    switch (s3cp_comab(name, len, names, n, &at)) {
    case S3CP_NONE:
        return REENTRANT_NOT_FOUND;
    case S3CP_AMBIGUOUS:
        mon_command_put_text("\r\n");
        mon_command_put_text(mon_error_text(MON_ERR_AMBIGUOUS_SUBSYSTEM, text, sizeof text));
        mon_command_put_text("\r\n\r\n");
        return MON_COMMAND_DONE;
    case S3CP_FOUND:
        break;
    default:
        return not_measured(why, why_max, "a reentrant table look-up answer not ported");
    }
    /* The class word (045503B + index, read through the other page table, not carved) against the user's class
     * B-141: a subsystem DUMP-PROGRAM-REENTRANT made started for user RONNY on lane 2 (nd-lang
     * docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5), and every subsystem of ndmonlib's table
     * is made by that command (mon_segment_dump_program). So no class stops one here. */
    s_found = *mon_reentrant_at(at);
    if (s_found.start == 0177777u) {
        /* DUMP-REENTRANT DR3 -1 -1 printed DRA's A on lane 2 when started, but its segment's page holds only zeros below
         * the program, so the run does not tell the file's start from the segment's first word (nd-lang
         * docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md): not measured. */
        memset(&s_found, 0, sizeof s_found);
        return not_measured(why, why_max, "a reentrant subsystem with start address -1 (177777B): where SINTRAN starts "
                                          "it is not measured");
    }
    if (why && why_max)
        snprintf(why, why_max, "the reentrant subsystem %s (segment %oB, start %oB) is to be started from its "
                 "segment's pages", s_found.name, s_found.segment, s_found.start);
    return MON_COMMAND_START_REENTRANT;
}

const MonReentrant* mon_command_reentrant_found(void) {
    return s_found.name[0] ? &s_found : NULL;
}

int mon_command_program(const char* line, char* path, size_t path_max, const char** args,
                        char* why, size_t why_max) {
    S3cpLine sl;
    S3cpOut o;
    char* name;
    int r;
    if (!s3cp_line_set(&sl, line ? line : "", false)) return not_measured(why, why_max, "a line this long");
    r = s3cp_gpar(&sl, S3CP_GPAR_ENTRY, "SSSUBSYSTEM NAME: ", false, &o);
    if (r == S3CP_ASK) return not_measured(why, why_max, "an empty program name (GPAR asks SUBSYSTEM NAME:)");
    if (r == S3CP_NOT_PORTED) return not_measured(why, why_max, o.why);
    if (r != S3CP_OK) return not_measured(why, why_max, "a program name GPAR refuses");
    name = o.text;
    if (strlen(name) >= 80u) return not_measured(why, why_max, "a program name this long");
    if (args) *args = (line ? line : "") + sl.pos;
    /* A name part longer than a file name's 16 characters: lane 2 at @ gave "NAME", CR LF, TOO LONG PARAMETER
     * (044B), CR LF, an empty line for 17, 21 and 25 characters (LIST-REMOTE-NAMES among them; sintranx core round
     * 16, 2026-12-13), and the same for (UTILITY)ABCDEFGHIJKLMNOPQ and ABCDEFGHIJKLMNOPQ:PROG, while 16 characters
     * gave NO SUCH FILE NAME (MON lane low, 2026-12-23, ~/laneB-keep/qlen). The reentrant table comes first: on
     * lane 2 (boot 585, 2026-12-27, ~/mlow-keep/b585-transcript.txt; new-planc docs/measurements/
     * notis-lane-2026-12-23.md, "The 17-character name: real looks it up first") the 17-character subsystem
     * NOTIS-CALC-SW-D03, listed by LIST-REENTRANT, started, and QQQQQ-CALC-SW-D03, not in the table, gave
     * "QQQQQ-CALC-SW-D03", TOO LONG PARAMETER. (The 2026-12-23 run in ~/app-l2/nclseg that gave TOO LONG for
     * NOTIS-CALC-SW-D03 is read as a run where it was not in the table.) A file name has at most 16 characters, so a
     * longer name part is never a file. The name part is what stands after a (USER) part and before a :TYPE. */
    r = reentrant_lookup(name, why, why_max);
    if (r != REENTRANT_NOT_FOUND) return r;
    {
        const char* part = name;
        if (part[0] == '(') {
            const char* close = strchr(part, ')');
            part = close ? close + 1 : part + strlen(part);
        }
        if (strcspn(part, ":") > SINTRAN_MAX_NAME) r = MON_ERR_TOO_LONG_PARAMETER;
        else r = mon_file_find_program(name, path, path_max, why, why_max);
    }
    if (r == 0) {
        /* The load of a :PROG or :BPUN counts as an open for read (open count 1 up, last-read date;
         * nd-lang docs/measurements/program-load-object-entry-2026-12-09.md). It is counted here,
         * before the caller loads it: on lane 2 the count was already 1 up while the program ran.
         * Other types typed with their type (a :C, which SINTRAN III refused as WRONG FORMAT IN
         * FILE) and :SNX (no SINTRAN III type) are not counted: not measured. */
        const char* dot = strrchr(path, '.');
        if (dot && (strcasecmp(dot, ".PROG") == 0 || strcasecmp(dot, ".BPUN") == 0) &&
            mon_file_program_loaded(path, why, why_max) != 0)
            return MON_COMMAND_NOT_SUPPORTED;
        return MON_COMMAND_START_PROGRAM;
    }
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    if (r > 0) {
        /* "ONLY" / NO SUCH FILE NAME and "MY" / AMBIGUOUS FILE NAME, CR LF after each and an
         * empty line after, nothing before (r2, r3; RECOVER ONLY the same) */
        char text[MON_ERROR_TEXT_MAX];
        mon_command_put_text("\"");
        mon_command_put_text(name);
        if (r == MON_ERR_NO_SUCH_FILE_NAME)
        {
            /* the text through SINTRAN's error lister, then CR LF: QQNOSUCH at @ with UEFLG bit 2 printed "QQNOSUCH"
             * CR LF only (nd-lang probe M2UF7, lane 2, BUGS M192) */
            mon_command_put_text("\"");
            mon_print_error_text((uint32_t)r);
            mon_command_put_text("\r\n");
            return MON_COMMAND_DONE;
        }
        mon_command_put_text("\"\r\n");
        mon_command_put_text(mon_error_text((uint32_t)r, text, sizeof text));
        mon_command_put_text("\r\n\r\n");
        return MON_COMMAND_DONE;
    }
    if (why && why_max) snprintf(why, why_max, "a program name with answer %d (no measured text)", r);
    return MON_COMMAND_NOT_SUPPORTED;
}

void mon_command_prompt_ambiguous(void) {
    /* L and LI at the prompt: CR LF, AMBIGUOUS COMMAND, CR LF, an empty line, then @ (r2, r3).
     * From an ND-100 program's 70B the empty line after was not there (say()). */
    /* The text through SINTRAN's error lister (CR LF, the text, CR LF; nothing with UEFLG bit 2), then CR LF: LI at @
     * with the bit printed CR LF only (nd-lang probe M2UF7, lane 2, BUGS M192). */
    mon_print_error_text(0341u); /* AMBIGUOUS COMMAND */
    mon_command_put_text("\r\n");
}

int mon_command_class(const char* command) {
    if (!command) return 0;
    for (size_t i = 0; i < S3CP_COMMAND_RECORDS; i++) {   /* 3COMT word 3 of its first record */
        if (strcmp(s3cp_command_table[i].name, command) == 0) return (int)s3cp_command_table[i].cls;
    }
    return 0;
}

int mon_command_user_class(const char* user) {
    /* By name (see the header): the slot test on lane 2 told name and slot apart */
    if (!user) return 0;
    if (strcmp(user, "SYSTEM") == 0) return 2;
    if (strcmp(user, "RT") == 0) return 1;
    return 0;
}

void mon_command_prompt_protected(void) {
    char text[MON_ERROR_TEXT_MAX];
    mon_command_put_text("\r\n");
    mon_command_put_text(mon_error_text(MON_ERR_PROTECTED_COMMAND, text, sizeof text));
    mon_command_put_text("\r\n\r\n");
}

/* ---- The session and the password commands (nd-lang docs/measurements/log-in-out-2026-12-02.md
 * and sessions-2026-12-02.md, lane 2) ---- */

/* The date line, with or without its CR LF. */
static void print_date_line(bool line_end) {
    static const char* const months[12] = {
        "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY", "AUGUST",
        "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
    struct tm t;
    char line[64];
    if (!mon_date_host_to_sintran(mon_clock_now(), &t)) return;
    /* " 08.07.01      5 MAY   1987", " 08.07.01     25 SEPTEMBER   1987" */
    snprintf(line, sizeof line, " %02d.%02d.%02d     %2d %s   %d%s", t.tm_hour, t.tm_min, t.tm_sec,
             t.tm_mday, months[t.tm_mon % 12], t.tm_year + 1900, line_end ? "\r\n" : "");
    mon_command_put_text(line);
}

void mon_command_print_date(void) {
    print_date_line(true);
}

void mon_command_print_date_no_end(void) {
    print_date_line(false);
}

int mon_command_who_is_on(const char* params, char* why, size_t why_max) {
    uint32_t last = 0u;
    if (params && params[strspn(params, " \r\n")] != '\0')
        return not_measured(why, why_max, "WHO-IS-ON with a parameter");
    mon_command_put_text("\r\n");
    for (;;) {
        const MonSession* next = NULL;
        char line[80];
        for (const MonSession* o = mon_system()->sessions; o; o = o->next) {
            if (o->logged_in && !o->ended && o->terminal_no > last &&
                (!next || o->terminal_no < next->terminal_no)) next = o;
        }
        if (!next) return MON_COMMAND_DONE;
        last = next->terminal_no;
        snprintf(line, sizeof line, "%s%7u  %s\r\n", next == mon_session() ? "===>" : "    ",
                 (unsigned)next->terminal_no, next->user);
        mon_command_put_text(line);
    }
}

/* One time of TIME-USED: " nnnn SECS", " nnnn MINS nnnn SECS" (SINTRAN III VSX/500 L, nd-lang probes
 * GTPC and MONPF, lane 2: "    1 MINS   15 SECS", "   58 SECS"). Past an hour it stays minutes: logged on
 * "   61 MINS   54 SECS" after an hour at the console. */
static int time_text(char* out, size_t max, uint64_t seconds) {
    if (seconds / 60u > 99999u) return -1;   /* wider than the five places measured */
    if (seconds < 60u) snprintf(out, max, "%5u SECS", (unsigned)seconds);
    else snprintf(out, max, "%5u MINS %4u SECS", (unsigned)(seconds / 60u), (unsigned)(seconds % 60u));
    return 0;
}

/* TIME-USED: an empty line, the ND-100 CPU time, the ND-500 CPU time when the user has used it, the
 * time logged on, each since the log-in; seconds cut (nd-lang docs/measurements/
 * sintran-command-lines-2026-12-02.md section 4 and terminal-numbers-2026-12-02.md section 11). A
 * parameter is passed over. The CPU time is the instructions the run libraries reported
 * (mon_cpu_executed) over each machine's rate (mon_cpu_rate_set): without a rate it stops by name. */
int mon_command_time_used(const char* params, char* why, size_t why_max) {
    static const char* const names[3] = {"", "ND-100", "ND-500"};
    char lines[3][80];
    char t[40];
    size_t n = 0;
    (void)params;
    for (int cpu = MON_CPU_ND100; cpu <= MON_CPU_ND500; cpu++) {
        uint64_t units;
        if (cpu == MON_CPU_ND500 && !mon_session()->cpu_used[cpu]) continue;
        if (mon_cpu_time_units(mon_session(), (MonCpuKind)cpu, false, &units) != 0)
            return not_measured(why, why_max, "TIME-USED: the host gives no instructions-a-second of "
                                              "this machine's CPU");
        if (time_text(t, sizeof t, units / 50u) != 0)
            return not_measured(why, why_max, "TIME-USED of an hour or more");
        snprintf(lines[n++], sizeof lines[0], " %s CPU TIME USED IS%s\r\n", names[cpu], t);
    }
    if (time_text(t, sizeof t, mon_clock_logged_on_seconds()) != 0)
        return not_measured(why, why_max, "TIME-USED of an hour or more");
    mon_command_put_text("\r\n");
    for (size_t i = 0; i < n; i++) mon_command_put_text(lines[i]);
    snprintf(lines[0], sizeof lines[0], " TIME LOGGED ON IS%s\r\n", t);
    mon_command_put_text(lines[0]);
    return MON_COMMAND_DONE;
}

int mon_command_logout(const char* params, char* why, size_t why_max) {
    (void)params;
    (void)why;
    (void)why_max;
    mon_session_logout();
    (void)mon_session_set_user(mon_session(), NULL);
    const MonTerminalLink* link = mon_session()->link;
    if (link == NULL) {
        mon_command_print_date();
        mon_command_put_text("--EXIT--\r\n");
        return MON_COMMAND_DONE;
    }
    /* A TAD (nd-lang docs/measurements/tad-logout-lane2-2026-12-08.md section 2, every byte read on
     * lane 2): the first letter is 7BDAT of CR LF (not written here; test_tad_driver shows
     * it in the letter) and the date line with no CR LF of its own (32 bytes with DECEMBER), then 7CESC 00. The next 7BMMX 00
     * 0000, 7ECKM 00, 7CESC 00; the next starts with CR LF, "--EXIT--" CR LF, 7SYCN 000Bh, and ends
     * there; the last is 7CESC 01 alone. SINTRAN's CONNECT-TO shows the date line and --EXIT-- (same
     * file, section 3). On the console the bytes are the same as above. */
    print_date_line(false);
    link->escape_enable(link->ctx, false);
    link->brk(link->ctx, 0u, 0u);
    link->echo(link->ctx, 0u);
    link->escape_enable(link->ctx, false);
    mon_command_put_text("\r\n--EXIT--\r\n");
    link->sync(link->ctx, 0x000Bu);
    link->flush(link->ctx);
    link->escape_enable(link->ctx, true);
    return MON_COMMAND_DONE;
}

int mon_command_enter(const char* params, char* why, size_t why_max) {
    (void)params;
    (void)why;
    (void)why_max;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

struct MonPasswordJobValues {
    MonPasswordValues was, now;
    int checked, made;
};

/* A password of CHANGE-PASSWORD, from *p up to a space, a comma or the end, into out. */
static int take_password(const char** p, char out[256]) {
    size_t n = 0;
    while (**p == ' ') (*p)++;
    for (; **p && **p != ' ' && **p != ',' && **p != '\r' && **p != '\n'; (*p)++) {
        uint8_t c = (uint8_t)((unsigned char)**p & 0177u);
        if (n + 1u >= 256u) return -1;
        if (c >= 0140u) c = (uint8_t)(c - 040u);
        out[n++] = (char)c;
    }
    out[n] = '\0';
    return 0;
}

int mon_command_change_password(const char* params, const char* old_answer, const char* new_answer,
                                MonPasswordJob* job, char* why, size_t why_max) {
    const char* p = params ? params : "";
    bool has_old = false, has_new = false;
    memset(job, 0, sizeof *job);
    while (*p == ' ') p++;
    if (*p && *p != '\r' && *p != '\n') {
        has_old = true;
        if (take_password(&p, job->old_text) != 0) goto too_long;
        if (*p == ',') {
            p++;
            has_new = true;
            if (take_password(&p, job->new_text) != 0) goto too_long;
            /* "NOPE,A B" takes A (measured); a third parameter after a comma was not */
            if (*p == ',' || (job->new_text[0] == '\0')) {
                mon_password_wipe(job, sizeof *job);
                return not_measured(why, why_max, "CHANGE-PASSWORD with an empty or a third parameter");
            }
        } else if (p[strspn(p, " \r\n")] != '\0') {
            mon_password_wipe(job, sizeof *job);
            return not_measured(why, why_max, "CHANGE-PASSWORD with a space between the parameters");
        }
    }
    if (!has_old) {
        if (!old_answer) return ask(why, why_max, "OLD PASSWORD: ");
        p = old_answer;
        if (take_password(&p, job->old_text) != 0) goto too_long;
    }
    if (!has_new) {
        if (!new_answer) {
            mon_password_wipe(job, sizeof *job);
            return ask(why, why_max, "NEW PASSWORD: ");
        }
        p = new_answer;
        if (take_password(&p, job->new_text) != 0) goto too_long;
    }
    if (job->new_text[0] != '\0' && mon_password_word(job->new_text) == 0u) {
        mon_password_wipe(job, sizeof *job);
        return not_measured(why, why_max, "CHANGE-PASSWORD to a password of word 0");
    }
    snprintf(job->user, sizeof job->user, "%s", mon_session()->user);
    job->values = calloc(1, sizeof *job->values);
    if (!job->values) {
        mon_password_wipe(job, sizeof *job);
        return not_measured(why, why_max, "no memory");
    }
    if (mon_password_read(job->user, &job->values->was, why, why_max) != MON_PASSWORD_OK) {
        free(job->values);
        mon_password_wipe(job, sizeof *job);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return MON_COMMAND_CHECK;
too_long:
    mon_password_wipe(job, sizeof *job);
    return not_measured(why, why_max, "CHANGE-PASSWORD with a password of more than 255 characters");
}

void mon_command_password_work(MonPasswordJob* job) {
    struct MonPasswordJobValues* v = job->values;
    v->checked = mon_password_check(job->old_text, &v->was);
    v->made = MON_PASSWORD_OK;
    if (v->checked == MON_PASSWORD_OK || v->checked == MON_PASSWORD_WORD_ONLY ||
        v->checked == MON_PASSWORD_WORD_DIFFERS)
        v->made = mon_password_make(job->new_text, &v->now);
}

int mon_command_password_done(MonPasswordJob* job, char* why, size_t why_max) {
    struct MonPasswordJobValues* v = job->values;
    int rc = MON_COMMAND_DONE;
    if (v->checked == MON_PASSWORD_WRONG) {
        mon_print_error_text(MON_ERR_WRONG_PASSWORD);
    } else if (v->checked < 0 || v->made != MON_PASSWORD_OK) {
        rc = not_measured(why, why_max, mon_password_text(v->checked < 0 ? v->checked : v->made));
    } else if (mon_password_store(job->user, &v->was, &v->now, why, why_max) != MON_PASSWORD_OK) {
        rc = MON_COMMAND_NOT_SUPPORTED;
    }
    mon_password_wipe(v, sizeof *v);
    free(v);
    mon_password_wipe(job, sizeof *job);
    return rc;
}

void mon_command_password_drop(MonPasswordJob* job) {
    if (job->values) {
        mon_password_wipe(job->values, sizeof *job->values);
        free(job->values);
    }
    mon_password_wipe(job, sizeof *job);
}

int mon_command_clear_password(const char* params, char* why, size_t why_max) {
    const char* p = params ? params : "";
    char name[MON_USER_NAME_MAX];
    MonPasswordValues was;
    size_t n;
    int rc;
    if (strcmp(mon_session()->user, "RT") == 0)
        return not_measured(why, why_max, "CLEAR-PASSWORD by user RT");
    if (strcmp(mon_session()->user, "SYSTEM") != 0) {
        mon_print_error_text(MON_ERR_NOT_AUTHORIZED);
        return MON_COMMAND_DONE;
    }
    p += strspn(p, " ");
    n = strcspn(p, "\r\n");
    while (n > 0 && p[n - 1] == ' ') n--;
    if (n == 0) return ask(why, why_max, "USER NAME: ");
    rc = mon_user_match(p, n, name, sizeof name, why, why_max);
    if (rc > 0) {
        mon_print_error_text((uint32_t)rc);
        return MON_COMMAND_DONE;
    }
    if (rc < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (mon_password_read(name, &was, why, why_max) != MON_PASSWORD_OK ||
        mon_password_clear(name, &was, why, why_max) != MON_PASSWORD_OK)
        rc = -1;
    mon_password_wipe(&was, sizeof was);
    return rc == 0 ? MON_COMMAND_DONE : MON_COMMAND_NOT_SUPPORTED;
}
