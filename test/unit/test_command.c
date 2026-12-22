/*
 * test_command.c - the SINTRAN III command lists and the name matching of
 * include/ndmon/mon_command.h.
 *
 * The full list must be the same as metadata/sintran_commands.txt (HELP,,, on SINTRAN III
 * VSX/500 L, 2026-11-30). The matching cases are what SINTRAN III answered, at the console of
 * the ND-100 and through 70B (nd-lang tests/moncall M70 cases 05 to 12, lane 2;
 * nd-lang docs/measurements/sintran-commands-2026-11-30.md).
 */

#include "ndmon/mon_command.h"
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_terminal_state.h"
#include <stdlib.h>

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

/* find in one list; returns the result code, *full the command on 0 */
static int find(int nd500, const char* name, const char** full) {
    *full = NULL;
    return mon_command_find(nd500, name, strlen(name), full);
}

static void expect(int nd500, const char* name, const char* want) {
    const char* full;
    char what[160];
    int r = find(nd500, name, &full);
    if (want == NULL) {
        snprintf(what, sizeof what, "%s %s: no such command", nd500 ? "ND-500" : "all", name);
        check(r == MON_COMMAND_NO_SUCH, what);
    } else if (want[0] == '?') {
        snprintf(what, sizeof what, "%s %s: ambiguous", nd500 ? "ND-500" : "all", name);
        check(r == MON_COMMAND_AMBIGUOUS, what);
    } else {
        snprintf(what, sizeof what, "%s %s: %s", nd500 ? "ND-500" : "all", name, want);
        check(r == 0 && full && strcmp(full, want) == 0, what);
    }
}

static void test_list_is_the_data_file(void) {
    const char* const* names;
    size_t n = mon_command_names(0, &names), k = 0;
    char line[256];
    int same = 1;
    FILE* f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_commands.txt", "r");

    check(f != NULL, "metadata/sintran_commands.txt opens");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char name[64];
        if (line[0] == '#' || sscanf(line, "%63s", name) != 1) continue;
        if (k >= n || strcmp(names[k], name) != 0) {
            printf("     line %zu: data file %s, array %s\n", k, name, k < n ? names[k] : "(end)");
            same = 0;
        }
        k++;
    }
    fclose(f);
    check(same && k == n, "the C list is the data file, name by name, in order");
    check(n == 252, "252 commands (HELP printed 255 lines, three of them twice)");
    check(mon_command_names(1, &names) == 29, "29 commands an ND-500 program may give (manual p. 99)");
}

static void test_matching(void) {
    /* at the console of the ND-100, logged in as SYSTEM */
    expect(0, "WHO", "WHO-IS-ON");
    expect(0, "W-I-O", "WHO-IS-ON");
    expect(0, "WH", "?");
    expect(0, "LIST-F", "?");
    expect(0, "LIST-FI", "LIST-FILES");
    expect(0, "T-U", "?");
    expect(0, "TIME-U", "TIME-USED");
    expect(0, "COPY", "COPY");      /* equal to a command: that one, though COPY-FILE is there */
    expect(0, "DUMP", "DUMP");
    expect(0, "XYZZY-QUUX", NULL);
    /* through 70B from an ND-100 program (M70) */
    expect(0, "CR-FIL", "CREATE-FILE");
    expect(0, "CRE", "?");
    expect(0, "C-F", "?");
    expect(0, "CREATE-FILES", NULL);
    expect(0, "CRE-FI-X", NULL);
    expect(0, "XYZZY", NULL);
    /* through 70B from an ND-500 program (M70) */
    expect(1, "CREATE-FILE", "CREATE-FILE");
    expect(1, "CRE-FI", "CREATE-FILE");
    expect(1, "CR-FIL", "CREATE-FILE");
    expect(1, "CRE", "CREATE-FILE");
    expect(1, "WH", NULL);
    expect(1, "C-F", "?");
    expect(1, "CREATE-FILES", NULL);
    expect(1, "CRE-FI-X", NULL);
    expect(1, "XYZZY-QUUX", NULL);
    expect(1, "XYZZY", NULL);
    expect(1, "", NULL);
    /* a typed * stands for any one letter or digit of the name (S3CP ABL1 035457, CLASS 035434;
     * lane 2, sintranx tests/bak-corpus second.expected lines 10 and 11 ran LIST-FILES) */
    expect(0, "L*ST-FILES", "LIST-FILES");
    expect(0, "LI*-FI", "LIST-FILES");
    expect(0, "****-FILES", "LIST-FILES"); /* the only command of that shape: exact */
    expect(0, "L*", "?");                   /* two shortenings: ambiguous */
    expect(0, "WHO*", NULL);                 /* * against the - of WHO-IS-ON: no letter there */
    expect(0, "COP*", "COPY");             /* exact with *, though COPY-FILE is there */
    expect(1, "CRE*TE-FILE", "CREATE-FILE");
}

/* mon_error_text against metadata/sintran_error_texts.txt: every code 1 to 377B as SINTRAN III
 * printed it through 64B (nd-lang probe MONPB), and the empty text of 0, 400B and 177777B
 * (probe MONPC). */
static void test_error_texts_are_the_data_file(void) {
    FILE* f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_error_texts.txt", "r");
    char line[160], text[MON_ERROR_TEXT_MAX];
    int seen = 0, same = 0;
    check(f != NULL, "metadata/sintran_error_texts.txt opens");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char* tab;
        size_t n = strlen(line);
        if (line[0] == '#') continue;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        seen++;
        mon_error_text((uint32_t)strtoul(line, NULL, 8), text, sizeof text);
        if (strcmp(text, tab + 1) == 0) same++;
        else printf("  code %sB: table \"%s\", measured \"%s\"\n", line, text, tab + 1);
    }
    fclose(f);
    check(seen == 0377, "the data file holds codes 1 to 377B");
    check(same == seen, "every code gives the text SINTRAN III printed (MONPB)");
    check(strcmp(mon_error_text(0u, text, sizeof text), "") == 0 &&
              strcmp(mon_error_text(0400u, text, sizeof text), "") == 0 &&
              strcmp(mon_error_text(0177777u, text, sizeof text), "") == 0,
          "0, 400B and 177777B give an empty text (MONPC)");
}

/* mon_error_text against metadata/sintran_error_texts_high.txt: the codes above 377B SINTRAN III
 * printed through 64B (nd-lang probes MONRF, MONRG) and 65B (MONRE), each measured; 1101B, where
 * SINTRAN stopped MONRG, is not measured. */
static void test_error_texts_high_are_the_data_file(void) {
    FILE* f = fopen(NDMON_SOURCE_DIR "/metadata/sintran_error_texts_high.txt", "r");
    char line[200], text[MON_ERROR_TEXT_MAX];
    int seen = 0, same = 0;
    check(f != NULL, "metadata/sintran_error_texts_high.txt opens");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char* tab;
        size_t n = strlen(line);
        if (line[0] == '#') continue;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        seen++;
        const uint32_t code = (uint32_t)strtoul(line, NULL, 8);
        mon_error_text(code, text, sizeof text);
        if (strcmp(text, tab + 1) == 0 && mon_error_text_measured(code)) same++;
        else printf("  code %sB: table \"%s\", measured \"%s\"\n", line, text, tab + 1);
    }
    fclose(f);
    check(seen > 1000, "the data file holds the measured codes above 377B");
    check(same == seen, "every code above 377B gives the text SINTRAN III printed (MONRF, MONRG, MONRE)");
    check(!mon_error_text_measured(01101u) && !mon_error_text_measured(0100001u),
          "1101B and 100001B were not measured");
    /* 33712B: the code BACKUP-H06 gives 64B when ESCAPE is typed at its Ba-sy: prompt; every code
     * 33701B to 33777B printed an empty text on lane 2 (nd-lang probe MPBH). */
    check(mon_error_text_measured(033712u) && strcmp(mon_error_text(033712u, text, sizeof text), "") == 0,
          "33712B was measured and gives an empty text (MPBH)");
}

/* TERMINAL-MODE through 317B from an ND-500 program: SINTRAN III VSX/500 L printed nothing and
 * gave the normal return for TERMINAL-MODE,,N,N,, (the line LED-FORTRAN-A01 gives; nd-lang
 * probe G31T on lane 2), and said nothing to TERMINAL-MODE,,,,,,, at the @ prompt. A YES, text
 * after the third answer and no answers were not measured and must stop. */
static void test_terminal_mode_317(void) {
    char dom[64], why[160];
    const char* args = NULL;
    check(mon_command_execute_317("TERMINAL-MODE,,N,N,,", dom, sizeof dom, &args, why,
                                  sizeof why) == MON_COMMAND_DONE,
          "317B TERMINAL-MODE,,N,N,,: carried out (G31T)");
    check(mon_command_execute_317("TERMINAL-MODE,,,,,,,", dom, sizeof dom, &args, why,
                                  sizeof why) == MON_COMMAND_DONE,
          "317B TERMINAL-MODE,,,,,,,: carried out (no change)");
    check(mon_command_terminal_mode(",NO,N,", why, sizeof why) == MON_COMMAND_DONE,
          "TERMINAL-MODE ,NO,N,: carried out");
    /* TER-MOD Y N N N through 70B from an ND-100 program (the line SPILL-48 gives): back at P+1,
     * and after it a typed "a" was echoed "A" and 1B gave 101B; after TER-MOD N N N N the same key
     * was echoed "a" and 1B gave 341B (nd-lang probe MOYY, lane 2). So Y turns capital letters on
     * (52B bit 0) and N turns them off. YES to CAPITAL LETTERS? was not measured and stops. */
    check(mon_command_terminal_mode(" Y N N N", why, sizeof why) == MON_COMMAND_DONE
              && (mon_get_terminal_mode(1u) & 1) != 0,
          "TERMINAL-MODE Y N N N: carried out, capital letters on (MOYY 01)");
    check(mon_command_terminal_mode(" N N N N", why, sizeof why) == MON_COMMAND_DONE
              && (mon_get_terminal_mode(1u) & 1) == 0,
          "TERMINAL-MODE N N N N after Y: capital letters off (MOYY 04)");
    check(mon_command_execute_317("TERMINAL-MODE,YES,N,N", dom, sizeof dom, &args, why,
                                  sizeof why) == MON_COMMAND_NOT_SUPPORTED
              && strstr(why, "CAPITAL LETTERS?") != NULL,
          "317B TERMINAL-MODE,YES,N,N: stops, names the question");
    check(mon_command_terminal_mode(",N,N,N,X", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
          "TERMINAL-MODE with text in a fourth field: stops");
    check(mon_command_terminal_mode("", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
          "TERMINAL-MODE with no answers: stops");
    /* TER-MOD N N N and TER-MOD N N N N through 70B from an ND-100 program (the lines BONDESJAKK, LIMERICKS and
     * ORM give, sintranx BUGS S85): printed nothing, back at P+1 with A D T X as loaded (nd-lang probes MOYC, MOYI
     * on lane 2, docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md); the same at the @ prompt. */
    check(mon_command_terminal_mode(" N N N", why, sizeof why) == MON_COMMAND_DONE,
          "TERMINAL-MODE N N N (spaces): carried out");
    check(mon_command_terminal_mode(" N N N N", why, sizeof why) == MON_COMMAND_DONE,
          "TERMINAL-MODE N N N N (a fourth answer N): carried out");
    check(mon_command_terminal_mode(" N N N X", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED,
          "TERMINAL-MODE N N N X: other fourth text still stops");
    check(mon_command_execute_317("WHO-IS-ON", dom, sizeof dom, &args, why, sizeof why)
              == MON_COMMAND_NOT_SUPPORTED,
          "317B WHO-IS-ON: still stops");
}

int main(void) {
    printf("SINTRAN III command lists and matching\n\n");
    test_list_is_the_data_file();
    test_matching();
    test_error_texts_are_the_data_file();
    test_error_texts_high_are_the_data_file();
    test_terminal_mode_317();
    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
