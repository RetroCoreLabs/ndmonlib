/*
 * test_rt_loader.c - the RT LOADER dialogue (mon_rt_loader.h) against run 4 on lane 2, byte for
 * byte (nd-lang docs/measurements/rt-loader-dialogue-2026-12-06.md). The echo of each typed line
 * ("NEW-SEGMENT 2529,2,,," CR LF) is the terminal's and is not part of what is compared; SINTRAN
 * III's own answers that follow it are.
 */
#include "mon.h"
#include "mon_command_line.h"
#include "mon_file_table.h"
#include "mon_rt.h"
#include "mon_rt_loader.h"
#include "mon_segments.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;
static char out[8192];
static size_t n;

static void put(void* context, int ch) {
    (void)context;
    if (n + 1u < sizeof out) {
        out[n++] = (char)ch;
        out[n] = '\0';
    }
}
static ConsoleIO io = {.write_char = put};

static void expect(const char* want, const char* what) {
    checks++;
    if (strcmp(out, want) != 0) {
        failures++;
        printf("FAIL %s\n  want: ", what);
        for (const char* p = want; *p; p++) printf(*p == '\r' ? "\\r" : *p == '\n' ? "\\n" : "%c", *p);
        printf("\n  got:  ");
        for (const char* p = out; *p; p++) printf(*p == '\r' ? "\\r" : *p == '\n' ? "\\n" : "%c", *p);
        printf("\n");
    }
    n = 0;
    out[0] = '\0';
}

static void check(int cond, const char* what) {
    checks++;
    if (!cond) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

#define NL "\r\n"

/* Types a line; the result must be `next`, the console text `want`. */
static void type(const char* line, MonRtLoaderNext next, const char* want) {
    char why[300] = "";
    MonRtLoaderNext r = mon_rt_loader_line(line, why, sizeof why);
    if (r != next) printf("  line \"%s\": result %d (%s)\n", line, (int)r, why);
    check(r == next, line);
    expect(want, line);
}

static void run4(void) {
    char why[300];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins");
    check(mon_rt_loader_running(), "the loader runs");
    expect(NL NL "REAL TIME LOADER,  SINTRAN III VSX - L" NL NL "*", "start text");
    type("NEW-SEGMENT 2529,2,,,", MON_RT_LOADER_MORE, "NEW SEGMENT NO:   132" NL "*");
    check(mon_rt_segment(0132) != NULL && mon_rt_segment(0132)->ring == 2, "segment 132B ring 2");
    type("NEW-SEGMENT 150,2,,,", MON_RT_LOADER_MORE, "*");
    check(mon_rt_segment(0150) != NULL, "segment 150B");
    type("NEW-SEGMENT,2,,,", MON_RT_LOADER_MORE, NL "THIS COMMAND IS NOT ALLOWED NOW" NL "*");
    type("DECLARE-PROGRAM RTXA", MON_RT_LOADER_MORE, "RT-DESCRIPTION ADDRESS: ");
    type("", MON_RT_LOADER_MORE, "*");
    type("DECLARE-PROGRAM RTXB,", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("RTXA") != NULL && mon_rt_find("RTXB") != NULL, "RTXA and RTXB declared");
    type("CHANGE-RT-DESCRIPTION RTXA,50,150,,,2,,", MON_RT_LOADER_MORE,
         NL "PARAMETER NO.  3 IS ILLEGAL" NL "*");
    type("RELEASE-SEGMENT 777", MON_RT_LOADER_MORE, NL "SEGMENT NOT USED" NL "*");
    type("END-LOAD", MON_RT_LOADER_MORE,
         NL "WARNING;  ALLOCATING AN EMPTY SEGMENT!" NL NL "WARNING;  ALLOCATING AN EMPTY SEGMENT!" NL "*");
    type("CHANGE-RT-DESCRIPTION", MON_RT_LOADER_MORE, "RT-PROGRAM: ");
    type("RTXA", MON_RT_LOADER_MORE, "PRIORITY: ");
    type("50", MON_RT_LOADER_MORE, "SEGMENT ONE: ");
    type("150", MON_RT_LOADER_MORE, "SEGMENT TWO: ");
    type("", MON_RT_LOADER_MORE, "START ADDRESS: ");
    type("", MON_RT_LOADER_MORE, "RING: ");
    type("2", MON_RT_LOADER_MORE, "INITIAL PAGE TABLE: ");
    type("", MON_RT_LOADER_MORE, "ALTERNATIVE PAGE TABLE: ");
    type("", MON_RT_LOADER_MORE, NL "PARAMETER NO.  3 IS ILLEGAL" NL "*");
    type("WRITE-PROGRAMS", MON_RT_LOADER_MORE, "OUTPUT FILE: ");
    {
        /* ndmonlib's own addresses (mon_rt.h), in place order; the form is lane 2's. */
        char want[256];
        snprintf(want, sizeof want, NL " %-8s %5o ??????" NL " %-8s %5o ??????" NL NL "*", "RTXA",
                 mon_rt_find("RTXA")->address, "RTXB", mon_rt_find("RTXB")->address);
        type("TERMINAL", MON_RT_LOADER_MORE, want);
    }
    type("LIST-RT-DESCRIPTION", MON_RT_LOADER_MORE, "NO SUCH COMMAND" NL "*");
    type("XYZ-NOCOMMAND", MON_RT_LOADER_MORE, "NO SUCH COMMAND" NL "*");
    type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
    check(!mon_rt_loader_running(), "the loader has ended");
}

/* RT-LOADER typed at the @ prompt starts the loader (run 4: its start text follows the echo). */
static void at_prompt(void) {
    MonCommandStep step;
    memset(&step, 0, sizeof step);
    /* As on lane 2: SYSTEM at the console (RT-LOADER is of class RT, PROTECTED COMMAND for others) */
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    check(mon_command_begin("RT-LOADER", NULL, 0, &step) == MON_COMMAND_RT_LOADER, "RT-LOADER at @");
    check(mon_rt_loader_running(), "the loader runs after RT-LOADER at @");
    expect(NL NL "REAL TIME LOADER,  SINTRAN III VSX - L" NL NL "*", "start text from @");
    type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
}

/* Forms not measured stop by name and print nothing. */
static void unmeasured(void) {
    char why[300];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("NEW-SEGMENT,2,,,", MON_RT_LOADER_STOP, "");   /* first NEW-SEGMENT with no number */
    check(!mon_rt_loader_running(), "a stop ends the loader");
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("NEW-SEG 132,2", MON_RT_LOADER_STOP, "");      /* a shortened command name */
}

int main(void) {
    mon_init();   /* the console session is the one served */
    snprintf(mon_system()->sintran_root, sizeof mon_system()->sintran_root, "%s", "/nonexistent-ndmonlib-rt-test");
    mon_segments_forget();
    mon_rt_forget();
    mon_file_table_set_console(&io);
    run4();
    at_prompt();
    unmeasured();
    mon_file_table_set_console(NULL);
    printf("rt_loader: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
