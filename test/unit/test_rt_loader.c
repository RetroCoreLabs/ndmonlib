/*
 * test_rt_loader.c - the RT LOADER dialogue (mon_rt_loader.h) against run 4 on lane 2, byte for
 * byte (nd-lang docs/measurements/rt-loader-dialogue-2026-12-06.md). The echo of each typed line
 * ("NEW-SEGMENT 2529,2,,," CR LF) is the terminal's and is not part of what is compared; SINTRAN
 * III's own answers that follow it are.
 */
#include "mon.h"
#include "mon_clock.h"
#include "mon_command_line.h"
#include "mon_file_table.h"
#include "mon_rt.h"
#include "mon_rt_loader.h"
#include "mon_segments.h"
#include "mon_session.h"
#include "mon_timeq.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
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
    if (want) expect(want, line);
    else n = 0, out[0] = '\0';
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
    /* Text after the command, as the NOTIS load mode files write it (WP-100-DUMP-N: "@RT-LOADER Clearing WPPRINN
     * segment"): lane 2 printed the same start text (nd-lang docs/measurements/reentrant-other-user-define-lane2-
     * 2026-12-13.md, run S99B, "RT-LOADER Clearing CCT segment") */
    memset(&step, 0, sizeof step);
    check(mon_command_begin("RT-LOADER Clearing CCT segment", NULL, 0, &step) == MON_COMMAND_RT_LOADER,
          "RT-LOADER with text after it");
    expect(NL NL "REAL TIME LOADER,  SINTRAN III VSX - L" NL NL "*", "start text with text after RT-LOADER");
    type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
}

/* UNFIX as SYSTEM (lane 2, nd-lang docs/measurements/test-content-lane2-2026-12-17.md section 6): a number, made or
 * not (777, 5, 132, "132,"), and the name of a segment the RT LOADER made (UESEG, typed ueseg) print nothing; a name
 * no segment has (ueseg before it was made, QQLOW) prints CR LF ILLEGAL SEGMENT NAME CR LF CR LF. */
static int unfix_line(const char* line) {
    MonCommandStep step;
    memset(&step, 0, sizeof step);
    n = 0;
    out[0] = '\0';
    return mon_command_begin(line, NULL, 0, &step);
}

static void unfix(void) {
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    check(unfix_line("UNFIX 777") == MON_COMMAND_DONE && n == 0, "UNFIX 777: nothing printed");
    check(unfix_line("UNFIX 132,") == MON_COMMAND_DONE && n == 0, "UNFIX 132,: nothing printed");
    /* SINTRAN III's own segment names (lane 2 LIST-SEGMENT-NAMES, nd-lang test-content-lane2-2026-12-17.md section 7) */
    check(unfix_line("UNFIX S3CP") == MON_COMMAND_DONE && n == 0, "UNFIX S3CP: nothing printed");
    check(mon_segment_number_sixbit("S3CP", 4) == 3, "S3CP is segment 3");
    check(mon_segment_number_sixbit("S3XMSGD", 7) == 077, "S3XMSGD is segment 77B");
    check(mon_segment_number_sixbit("DMASEG", 6) == 0131, "DMASEG is segment 131B");
    check(mon_segment_number_sixbit("S3IMTSE", 7) == 0127, "S3IMTSE is segment 127B");
    check(unfix_line("unfix ufnoseg") == MON_COMMAND_DONE, "UNFIX of a name no segment has: done");
    expect(NL "ILLEGAL SEGMENT NAME" NL NL, "UNFIX of a name no segment has: ILLEGAL SEGMENT NAME");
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

/* LOAD, WRITE-LOAD-ADDRESS and WRITE-REFERENCES with run RTL2's bytes (nd-lang
 * docs/measurements/rt-brf-load-lane2-2026-12-06.md): a new RT program's LOAD prints
 * CR LF "NO PRIORITY IN:  CHATSER" CR LF, another LOAD nothing; WRITE-LOAD-ADDRESS prints
 * CR LF "L.ADR:%7o  U.ADR:%7o  C.LADR:%7o" CR LF while the segment is being built and
 * CR LF "ILLEGAL SEGMENT NUMBER" CR LF after END-LOAD; WRITE-REFERENCES to TERMINAL with nothing
 * undefined: CR LF CR LF. The BRF file here is a hand-made one (MAIN TPROG at its third word). */
static void load_dialogue(void) {
    static const uint8_t t1[] = {
        017,                          /* BEG */
        001, 0000, 0001,              /* LF 1   -> 0 */
        001, 0000, 0002,              /* LF 2   -> 1 */
        014, 0x14, 0x41, 0x23, 0xC7,  /* MAIN TPROG (4-byte six-bit symbol) at 2 */
        001, 0000, 0003,              /* LF 3   -> 2 */
        021, 0000, 0000,              /* END, checksum filled in below */
        023,                          /* EOF */
    };
    uint8_t file[sizeof t1];
    char root[] = "/tmp/ndmon-rtl-XXXXXX", path[256], why[300];
    memcpy(file, t1, sizeof t1);
    {
        /* the sum from BEG to END: control bytes as 8 bits, words as 16 */
        unsigned sum = 017u + 001u + 1u + 001u + 2u + 014u + 0x1441u + 0x23C7u + 001u + 3u + 021u;
        const unsigned c = (0u - sum) & 0xffffu;
        file[sizeof file - 3u] = (uint8_t)(c >> 8);
        file[sizeof file - 2u] = (uint8_t)c;
    }
    char old_root[sizeof mon_system()->sintran_root];
    snprintf(old_root, sizeof old_root, "%s", mon_system()->sintran_root);
    check(mkdtemp(root) != NULL, "a test root");
    snprintf(path, sizeof path, "%s/SYSTEM", root);
    (void)mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE* f = fopen(path, "w");
    if (f) {
        fputs("{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0}]}", f);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/SYSTEM/T1.BRF", root);
    f = fopen(path, "wb");
    if (f) {
        fwrite(file, 1, sizeof file, f);
        fclose(f);
    }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("SYSTEM");
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");

    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for LOAD");
    n = 0;
    out[0] = '\0';
    type("NEW-SEGMENT 134,2,,,", MON_RT_LOADER_MORE, "*");
    type("WRITE-LOAD-ADDRESS 134", MON_RT_LOADER_MORE, NL "L.ADR:      0  U.ADR:      0  C.LADR:      0" NL "*");
    type("LOAD T1,134,", MON_RT_LOADER_MORE, NL "NO PRIORITY IN:  TPROG" NL "*");
    type("WRITE-LOAD-ADDRESS 134", MON_RT_LOADER_MORE, NL "L.ADR:      0  U.ADR:      2  C.LADR:      3" NL "*");
    type("WRITE-REFERENCES", MON_RT_LOADER_MORE, "OUTPUT FILE: ");
    type("TERMINAL", MON_RT_LOADER_MORE, NL NL "*");
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("WRITE-LOAD-ADDRESS 134", MON_RT_LOADER_MORE, NL "ILLEGAL SEGMENT NUMBER" NL "*");
    type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
    {
        const MonRtProgram* p = mon_rt_find("TPROG");
        check(p != NULL && p->start_address == 2u, "LOAD made the RT program TPROG, start address 2");
        const MonRtSegment* s = mon_rt_segment(0134);
        check(s && s->brf_count == 1u && s->image.words && s->image.words[2] == 3u, "segment 134 holds the words");
    }
    {
        /* Run RTL3 (nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md section 4): RELEASE-SEGMENT
         * 2529 with no such segment: CR LF "SEGMENT NAME NOT DEFINED" CR LF; NEW-SEGMENT 2529,2,,, made
         * a segment, and 2529 then stood for it in LOAD and at SEGMENT ONE. T2: one word, no MAIN. */
        uint8_t t2[] = {017, 001, 0000, 0007, 021, 0, 0, 023};
        const unsigned c = (0u - (017u + 001u + 7u + 021u)) & 0xffffu;
        unsigned got = 0;
        char want[64];
        t2[5] = (uint8_t)(c >> 8);
        t2[6] = (uint8_t)c;
        snprintf(path, sizeof path, "%s/SYSTEM/T2.BRF", root);
        f = fopen(path, "wb");
        if (f) {
            fwrite(t2, 1, sizeof t2, f);
            fclose(f);
        }
        check(mon_rt_segment(0132) && strcmp(mon_rt_segment(0132)->name, "2529") == 0, "run4 named 132B 2529");
        (void)mon_rt_segment_release(0132);   /* as on a fresh lane 2: no segment named 2529 */
        check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for segment names");
        n = 0;
        out[0] = '\0';
        type("RELEASE-SEGMENT 2529", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        {
            char why2[200];
            /* the number NEW-SEGMENT will take: the lowest free one, found as the loader finds it */
            check(mon_rt_segment_new(0u, 2u, &got, why2, sizeof why2) == 0, "a free number");
            (void)mon_rt_segment_release(got);
        }
        snprintf(want, sizeof want, "NEW SEGMENT NO:%6o" NL "*", got);
        type("NEW-SEGMENT 2529,2,,,", MON_RT_LOADER_MORE, want);
        type("LOAD T2,2529,", MON_RT_LOADER_MORE, "*");
        check(mon_rt_segment(got) && mon_rt_segment(got)->brf_count == 1u && mon_rt_segment(got)->image.words &&
                  mon_rt_segment(got)->image.words[0] == 7u,
              "LOAD T2,2529 put its word on the segment NEW-SEGMENT 2529 made");
        type("END-LOAD", MON_RT_LOADER_MORE, "*");
        type("CHANGE-RT-DESCRIPTION TPROG,75,2529,,,2,,", MON_RT_LOADER_MORE, "*");
        check(mon_rt_find("TPROG") && mon_rt_find("TPROG")->initial.segment1 == got, "SEGMENT ONE 2529 is that segment");
        type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
    }
    mon_config_set_sintran_root(old_root);   /* the root before this test: the loader writes to the root after each line */
    snprintf(path, sizeof path, "rm -rf '%s'", root);
    if (system(path) != 0) printf("could not remove %s\n", root);
}

/* How the loader matches a command name, run RTL5 (nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md
 * section 5): Y and YES print nothing (YES with no question open is ignored, ND-60.051.8 YES); a start
 * that fits several commands (N, W, E, L): AMBIGUOUS COMMAND; none (Q, Z): NO SUCH COMMAND; a start
 * that fits one (WRITE-L) is that command. */
static void names_rtl5(void) {
    char why[300];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for RTL5");
    n = 0;
    out[0] = '\0';
    type("Y", MON_RT_LOADER_MORE, "*");
    type("N", MON_RT_LOADER_MORE, "AMBIGUOUS COMMAND" NL "*");
    type("YES", MON_RT_LOADER_MORE, "*");
    type("W", MON_RT_LOADER_MORE, "AMBIGUOUS COMMAND" NL "*");
    type("E", MON_RT_LOADER_MORE, "AMBIGUOUS COMMAND" NL "*");
    type("L", MON_RT_LOADER_MORE, "AMBIGUOUS COMMAND" NL "*");
    type("Q", MON_RT_LOADER_MORE, "NO SUCH COMMAND" NL "*");
    type("Z", MON_RT_LOADER_MORE, "NO SUCH COMMAND" NL "*");
    /* YES with text: ignored, the * prompt again (lane 2, the NOTIS load mode files' Y comment lines, nd-lang
     * docs/measurements/notis-load-lines-lane2-2026-12-13.md, run NTS) */
    type("YES A COMMENT", MON_RT_LOADER_MORE, "*");
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("EXIT-L", MON_RT_LOADER_EXIT, NL);          /* one command starts so: EXIT-LOADER */
}

/* A command at the @ prompt: the result `want_r`, the console text after the echo `want`. */
static void at(const char* line, int want_r, const char* want) {
    MonCommandStep step;
    memset(&step, 0, sizeof step);
    const int r = mon_command_begin(line, NULL, 0, &step);
    if (r != want_r) printf("  \"%s\": result %d (%s)\n", line, r, step.why);
    check(r == want_r, line);
    expect(want, line);
}

/* RT, ABORT and LIST-RT-DESCRIPTION at the @ prompt, with the bytes of nd-lang runs RTL3 and RTL4
 * (docs/measurements/rt-commands-lane2-2026-12-06.md): an unknown name gives CR LF "ILLEGAL
 * PARAMETER" CR LF CR LF; LIST-RT-DESCRIPTION of a program never started (RTL4, CHATSER after
 * EXIT-LOADER) prints the screen below. Programs that RT has started, and ABORT, need a running
 * RT program; they stop by name here. */
static void rt_commands(void) {
    char why[300];
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    at("RT NOSUCHRT", MON_COMMAND_DONE, NL "ILLEGAL PARAMETER" NL NL);
    at("ABORT CHATSER", MON_COMMAND_DONE, NL "ILLEGAL PARAMETER" NL NL);
    at("LIST-RT-DESCRIPTION XYZ", MON_COMMAND_DONE, NL "ILLEGAL PARAMETER" NL NL);

    /* TPROG from load_dialogue, described as CHATSER was in RTL4: 75, segment 134, ring 2 */
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for the description");
    n = 0;
    out[0] = '\0';
    type("CHANGE-RT-DESCRIPTION", MON_RT_LOADER_MORE, "RT-PROGRAM: ");
    type("TPROG", MON_RT_LOADER_MORE, "PRIORITY: ");
    type("75", MON_RT_LOADER_MORE, "SEGMENT ONE: ");
    type("134", MON_RT_LOADER_MORE, "SEGMENT TWO: ");
    type("", MON_RT_LOADER_MORE, "START ADDRESS: ");
    type("", MON_RT_LOADER_MORE, "RING: ");
    type("2", MON_RT_LOADER_MORE, "INITIAL PAGE TABLE: ");
    type("", MON_RT_LOADER_MORE, "ALTERNATIVE PAGE TABLE: ");
    type("", MON_RT_LOADER_MORE, "*");
    type("EXIT-LOADER", MON_RT_LOADER_EXIT, NL);
    at("LIST-RT-DESCRIPTION TPROG", MON_COMMAND_DONE,
       NL "PASSIVE    ........  ......  ....  ....  .....  .....  .....  ....." NL
       NL "       SEGMENTS 1  AND  2    REENT  NPIT APIT RING PRIORITY " NL
       "INITIAL  :    134B      0B            1B   1B   2      75B" NL
       "ACTUAL   :      0B      0B            0B   0B   0      75B" NL
       NL "START ADDRESS:      2B" NL
       "ND-100 CPU TIME USED:    0 BASIC TIME UNITS" NL
       NL "   P      X      T      A      D      L      S      B      " NL
       " 000000 000000 000000 000000 000000 000000 000000 000000" NL NL);
    /* Lane 2, boot 191 (row LRTD1, ~/mlow-keep/b191-session.log offsets 14124 to 15191, 2026-12-26):
     * - the start of a name (XMF of XMFIDO): CR LF "ILLEGAL PARAMETER" CR LF CR LF after the echo, as an unknown name;
     * - a second parameter (XMFIDO,X): passed over, the screen of the first;
     * - no name: the question "RT-PROGRAM (NAME OR ADDRESS (OCT)): ", and the name typed there gives the screen.
     * Not measured, so stopped by name: an empty answer, an octal address. */
    at("LIST-RT-DESCRIPTION TPRO", MON_COMMAND_DONE, NL "ILLEGAL PARAMETER" NL NL);
    {
        static const char tprog_screen[] =
            NL "PASSIVE    ........  ......  ....  ....  .....  .....  .....  ....." NL
            NL "       SEGMENTS 1  AND  2    REENT  NPIT APIT RING PRIORITY " NL
            "INITIAL  :    134B      0B            1B   1B   2      75B" NL
            "ACTUAL   :      0B      0B            0B   0B   0      75B" NL
            NL "START ADDRESS:      2B" NL
            "ND-100 CPU TIME USED:    0 BASIC TIME UNITS" NL
            NL "   P      X      T      A      D      L      S      B      " NL
            " 000000 000000 000000 000000 000000 000000 000000 000000" NL NL;
        MonCommandStep step;
        at("LIST-RT-DESCRIPTION TPROG,X", MON_COMMAND_DONE, tprog_screen);
        memset(&step, 0, sizeof step);
        n = 0;
        out[0] = '\0';
        int r = mon_command_begin("LIST-RT-DESCRIPTION", NULL, 0, &step);
        check(r == MON_COMMAND_ASK && strcmp(step.prompt, "RT-PROGRAM (NAME OR ADDRESS (OCT)): ") == 0,
              "LIST-RT-DESCRIPTION alone asks RT-PROGRAM (NAME OR ADDRESS (OCT)): (boot 191)");
        if (r == MON_COMMAND_ASK) r = mon_command_answer("TPROG", &step);
        check(r == MON_COMMAND_DONE, "LIST-RT-DESCRIPTION, TPROG typed at the question: done (boot 191)");
        expect(tprog_screen, "LIST-RT-DESCRIPTION, TPROG at the question: the screen (boot 191)");
        memset(&step, 0, sizeof step);
        r = mon_command_begin("LIST-RT-DESCRIPTION", NULL, 0, &step);
        if (r == MON_COMMAND_ASK) r = mon_command_answer("", &step);
        check(r == MON_COMMAND_NOT_SUPPORTED, "LIST-RT-DESCRIPTION, an empty answer: stops by name (not measured)");
        memset(&step, 0, sizeof step);
        r = mon_command_begin("LIST-RT-DESCRIPTION", NULL, 0, &step);
        if (r == MON_COMMAND_ASK) r = mon_command_answer("100000", &step);
        check(r == MON_COMMAND_NOT_SUPPORTED, "LIST-RT-DESCRIPTION, an address in the RT description table: stops by name "
                                              "(not measured; lane 2 boot 519: 147421, no description there, printed nothing)");
    }
    at("RT TPROG", MON_COMMAND_NOT_SUPPORTED, "");
    /* ABORT of a passive program never started: an empty line (ABORT COSPO on lane 2, nd-lang
     * operator-available-schedule-2026-12-09.md) */
    at("ABORT TPROG", MON_COMMAND_DONE, NL);
}


/* A host that runs RT programs (sintranx plan-xmsg 5b step 5), faked: it records what RT and ABORT
 * hand it. */
static int host_starts, host_aborts;
static uint16_t host_regs[8];
static unsigned host_seg1;
static int fake_start(void* context, MonRtProgram* p, char* why, size_t why_max) {
    (void)context;
    (void)why;
    (void)why_max;
    host_starts++;
    memcpy(host_regs, p->regs, sizeof host_regs);
    host_seg1 = p->actual.segment1;
    return 0;
}
static void fake_abort(void* context, MonRtProgram* p) {
    (void)context;
    (void)p;
    host_aborts++;
}

/* RT and ABORT with a host, from nd-lang run RTL6 (docs/measurements/rt-start-lane2-2026-12-06.md) and
 * the carve of RTENT 011647B: RT copies INITIAL to ACTUAL and puts the start address into P; the other
 * registers are those the program left (REGSA's first start: all 0; its second: X 11, T 22, A 44,
 * D 33, L 64, B 55 as it had set them before its MON 0). RT CHATSER and ABORT CHATSER printed CR LF
 * (RTL3, RTL4). */
static void rt_host(void) {
    MonRtHost h = {fake_start, fake_abort, NULL};
    MonRtProgram* p = mon_rt_find("TPROG");
    check(p != NULL, "TPROG is there for RT");
    if (!p) return;
    mon_rt_set_host(&h);
    n = 0;
    out[0] = '\0';
    at("RT TPROG", MON_COMMAND_DONE, NL);
    check(host_starts == 1 && host_regs[0] == p->start_address && host_regs[1] == 0u, "RT hands P = START ADDRESS, X 0");
    check(host_seg1 == p->initial.segment1 && p->actual.ring == p->initial.ring && p->actual.npit == p->initial.npit,
          "RT copies INITIAL to ACTUAL");
    check(p->running == 1, "TPROG runs");
    at("RT TPROG", MON_COMMAND_NOT_SUPPORTED, "");   /* RT of a running program: not measured */
    /* RT of it while it waits in HOLD (104B): nd-lang probe RTWT on lane 2
     * (docs/measurements/rt-of-waiting-rt-lane2-2026-12-19.md): no message (CR LF), the wait ends at once, the program
     * goes on after its 104B, it is not started again (LAST STARTED from the first RT). */
    {
        const int starts_before = host_starts;
        p->hold = 1;
        at("RT TPROG", MON_COMMAND_DONE, NL);
        check(p->hold_cut == 1 && p->running == 1 && host_starts == starts_before,
              "RTWT: RT of a program in HOLD ends its wait and does not start it again");
        p->hold = 0;
        p->hold_cut = 0;
        p->rtwt = 1;
        at("RT TPROG", MON_COMMAND_NOT_SUPPORTED, "");   /* RT while it waits in 135B: not measured */
        p->rtwt = 0;
    }
    at("ABORT TPROG", MON_COMMAND_DONE, NL);
    check(host_aborts == 1, "ABORT asks the host to end it");
    {
        const uint16_t left[8] = {045, 011, 022, 044, 033, 064, 0, 055};
        mon_rt_ended(p, left);
    }
    check(p->running == 0 && p->state == MON_RT_PASSIVE && p->regs[1] == 011u, "the end keeps the registers");
    at("RT TPROG", MON_COMMAND_DONE, NL);
    check(host_starts == 2 && host_regs[0] == p->start_address && host_regs[1] == 011u && host_regs[2] == 022u &&
              host_regs[3] == 044u && host_regs[4] == 033u && host_regs[5] == 064u && host_regs[7] == 055u,
          "the second RT: P = START ADDRESS, the other registers as left (RTL6)");
    mon_rt_set_host(NULL);
}

/* The time queue (mon_timeq.h): SET, INTV, ABORT, CLADJ and PRIOR at the @ prompt run MON 101B, 103B, 112B and
 * 110B with a parameter list, as SINTRAN's command table has them. nd-lang run TQ2 on lane 2
 * (docs/time-manager-host-time-2026-12-19.md section 4b): SET puts the program in the time queue and it starts
 * when its time is up; INTV n then SET m: the first start m after the SET, then one every n; ABORT takes it out;
 * CLADJ 60 s does not move a SET wait; PRIOR TQA,70 gave INITIAL and ACTUAL priority 106B (70 decimal). One tick
 * is 20 ms (a second is 50 ticks, unit 2). */
/* A HOLD waits in the time queue (owner decision 2026-12-20, nd-lang docs/time-manager-host-time-2026-12-19.md
 * section 4f): the tick ends it; with no host tick the waiting call steps the queue from the host clock. */
/* An emulated clock for the test (question 24): the time a host's run library would give. */
static int64_t emulated_now;
static int64_t emulated_clock(void *ctx)
{
    (void)ctx;
    return emulated_now;
}

static void time_queue_holds(void) {
    MonSession* s = mon_session();
    MonRtProgram* p = mon_rt_find("TPROG");
    mon_timeq_reset();
    check(!mon_timeq_host_ticks(), "a new queue: the host has given no tick");
    check(mon_timeq_hold_left(s) == -1, "no HOLD: the session has no wait in the queue");
    mon_timeq_hold_begin(s, NULL, 3);
    check(mon_timeq_hold_count() == 1u && mon_timeq_hold_left(s) == 3, "HOLD 3 ticks: the program waits in the queue");
    (void)mon_timeq_tick();
    (void)mon_timeq_tick();
    check(mon_timeq_hold_left(s) == 1, "after 2 ticks: 1 tick left");
    (void)mon_timeq_tick();
    check(mon_timeq_hold_left(s) == 0 && mon_timeq_hold_count() == 0u, "after 3 ticks: its tick has come, out of the queue");
    mon_timeq_hold_end(s);
    check(mon_timeq_hold_left(s) == -1, "answered: no wait left");
    /* a new HOLD replaces the old one; an early end takes it out */
    mon_timeq_hold_begin(s, p, 10);
    mon_timeq_hold_begin(s, p, 5);
    check(mon_timeq_hold_count() == 1u && mon_timeq_hold_left(s) == 5, "a second HOLD of the session replaces the first");
    mon_timeq_hold_end(s);
    check(mon_timeq_hold_count() == 0u, "ended early: out of the queue");
    /* no host tick: steps from the host clock, one tick a whole 20 ms */
    const int64_t t0 = 1000000000LL;
    check(mon_timeq_step_host(t0) == 0, "the first step only notes the clock");
    mon_timeq_hold_begin(s, NULL, 3);
    check(mon_timeq_step_host(t0 + 39999999LL) == 1 && mon_timeq_hold_left(s) == 2, "39.99 ms: one tick");
    check(mon_timeq_step_host(t0 + 60000000LL) == 2 && mon_timeq_hold_left(s) == 0, "60 ms: three ticks, its tick has come");
    mon_timeq_hold_end(s);
    /* Ronny's answer to question 24 (2026-12-22): emulated time. A host that keeps an emulated clock gives it
     * (mon_clock_set_emulated) and the waiting call steps the queue from it, not from the host's own clock: a
     * HOLD of 60 ms under a run library ends when 60 ms of emulated time have gone, however long the host took. */
    {
        emulated_now = t0 + 60000000LL;
        mon_clock_set_emulated(emulated_clock, NULL);
        MonContext hc;
        memset(&hc, 0, sizeof hc);
        hc.waits_made = 1;
        check(mon_clock_hold_call(&hc, 60, "test HOLD") == 1 && hc.wait_requested,
              "emulated clock: a HOLD of 60 ms asks for its wait");
        check(mon_timeq_hold_left(s) == 3, "emulated clock: three ticks to go");
        emulated_now += 40000000LL;
        memset(&hc, 0, sizeof hc);
        hc.waits_made = 1;
        hc.wait_retry = 1;
        hc.wait_result = MON_WAIT_TIMEOUT;
        check(mon_clock_hold_call(&hc, 60, "test HOLD") == 1 && mon_timeq_hold_left(s) == 1,
              "emulated clock: 40 ms of emulated time gone, the wait is made again for the last "
              "tick");
        emulated_now += 20000000LL;
        memset(&hc, 0, sizeof hc);
        hc.waits_made = 1;
        hc.wait_retry = 1;
        hc.wait_result = MON_WAIT_TIMEOUT;
        check(mon_clock_hold_call(&hc, 60, "test HOLD") == 0,
              "emulated clock: 60 ms gone, the HOLD is over");
        mon_clock_set_emulated(NULL, NULL);
        mon_timeq_hold_end(s);
    }
    /* the host ticks: no stepping from the clock any more */
    (void)mon_timeq_host_tick();
    check(mon_timeq_host_ticks(), "the host's tick: the host steps the queue");
    mon_timeq_hold_begin(s, NULL, 2);
    check(mon_timeq_step_host(t0 + 1000000000LL) == 0 && mon_timeq_hold_left(s) == 2, "the host ticks: the clock makes none");
    (void)mon_timeq_host_tick();
    (void)mon_timeq_host_tick();
    check(mon_timeq_hold_left(s) == 0, "two host ticks: its tick has come");
    mon_timeq_hold_end(s);
    /* LIST-TIME-QUEUE (nd-lang run TQ6, the raw console bytes): CR LF after the command, then each name and CR LF
     * in the order they are due, no padding, then CR LF. SINTRAN's own programs (RTSLI and the rest) are not
     * here: none of them runs in ndmonlib (BUGS.md M171). */
    MonRtProgram *other = mon_rt_find("RTXA");
    check(p != NULL && other != NULL, "TPROG and RTXA are there for LIST-TIME-QUEUE");
    if (p && other)
    {
        mon_timeq_reset();
        n = 0;
        out[0] = '\0';
        /* an empty queue: never seen on real SINTRAN, whose own periodic programs are always listed (BUGS.md
         * M171), so it stops by name rather than print two empty lines */
        at("LIST-TIME-QUEUE", MON_COMMAND_NOT_SUPPORTED, "");
        mon_timeq_set(p, 5);
        mon_timeq_hold_begin(s, other, 3); /* due first */
        at("LIST-TIME-QUEUE", MON_COMMAND_DONE, NL "RTXA" NL "TPROG" NL NL);
        at("LIST-TIME-QUEUE 5", MON_COMMAND_NOT_SUPPORTED, ""); /* a parameter: not measured */
        mon_timeq_hold_end(s);
        /* a background program with no background description (no terminal): no name to list, stops by name */
        const uint16_t no = s->background_no;
        s->background_no = 0u;
        mon_timeq_hold_begin(s, NULL, 3);
        at("LIST-TIME-QUEUE", MON_COMMAND_NOT_SUPPORTED, "");
        mon_timeq_hold_end(s);
        s->background_no = no;
        mon_timeq_remove(p);
        /* a run that ends while it waits, also one the host stopped, leaves the queue: a background program at
         * its end (mon_terminal_program_end, from every end of an ND-100 run), an RT program when its run ends
         * (mon_rt_run_ended), and any wait left when the session's next program starts (mon_program_load) */
        mon_timeq_hold_begin(s, NULL, 5);
        mon_terminal_program_end();
        check(mon_timeq_hold_left(s) == -1,
              "a background run that ended while it waited: out of the queue");
        mon_timeq_hold_begin(s, other, 5);
        mon_rt_run_ended(other);
        check(mon_timeq_hold_left(s) == -1,
              "an RT run that ended while it waited: out of the queue");
        mon_timeq_hold_begin(s, NULL, 5);
        mon_program_load(MON_CPU_ND500, "TQEND", 0);
        check(mon_timeq_hold_left(s) == -1,
              "the session's next program starts: the old wait is out of the queue");
    }
    mon_timeq_reset();
    check(!mon_timeq_host_ticks(), "reset: the host has given no tick");
}

static void time_queue(void) {
    MonRtHost h = {fake_start, fake_abort, NULL};
    MonRtProgram* p = mon_rt_find("TPROG");
    static const uint16_t left[8] = {0};
    check(p != NULL, "TPROG is there for the time queue");
    if (!p) return;
    if (p->running) mon_rt_ended(p, left);
    mon_rt_set_host(&h);
    mon_timeq_reset();
    int starts = host_starts;
    n = 0;
    out[0] = '\0';
    at("SET TPROG,5,2", MON_COMMAND_DONE, NL);
    check(p->state == MON_RT_IN_TIME_QUEUE && mon_timeq_count() == 1u, "SET TPROG,5,2: TPROG is in the time queue");
    for (int i = 0; i < 249; i++) mon_timeq_tick();
    check(host_starts == starts, "SET 5 s: not started after 249 ticks");
    mon_timeq_tick();
    check(host_starts == starts + 1 && p->running == 1 && mon_timeq_count() == 0u,
          "SET 5 s: started on the 250th tick and out of the queue (TQ2 step 2)");
    mon_rt_ended(p, left);

    /* INTV 3 s, then SET 2 s: starts at 100, 250, 400 ticks; ABORT takes it out (TQ2 step 3) */
    starts = host_starts;
    at("INTV TPROG,3,2", MON_COMMAND_DONE, NL);
    check(mon_timeq_count() == 0u && host_starts == starts, "INTV alone neither queues nor starts TPROG");
    at("SET TPROG,2,2", MON_COMMAND_DONE, NL);
    int at_tick[4] = {0, 0, 0, 0}, seen = 0;
    for (int t = 1; t <= 420 && seen < 4; t++) {
        mon_timeq_tick();
        if (host_starts > starts + seen) {
            at_tick[seen++] = t;
            mon_rt_ended(p, left);
        }
    }
    check(seen == 3 && at_tick[0] == 100 && at_tick[1] == 250 && at_tick[2] == 400,
          "INTV 3 s after SET 2 s: started at 100, 250 and 400 ticks");
    check(mon_timeq_count() == 1u && mon_timeq_at(0) == p && p->state == MON_RT_IN_TIME_QUEUE,
          "an INTV program goes back into the time queue after each start, and stays IN TIME QUEUE when its run ends");
    at("ABORT TPROG", MON_COMMAND_DONE, NL);
    check(mon_timeq_count() == 0u && p->state == MON_RT_PASSIVE, "ABORT takes TPROG out of the time queue");
    starts = host_starts;
    for (int t = 0; t < 400; t++) mon_timeq_tick();
    check(host_starts == starts, "after ABORT no more starts");

    /* CLADJ moves no SET wait (TQ2 step 4) */
    at("SET TPROG,30,2", MON_COMMAND_DONE, NL);
    at("CLADJ 60,2", MON_COMMAND_DONE, NL);
    for (int t = 0; t < 1499; t++) mon_timeq_tick();
    check(host_starts == starts, "CLADJ 60 s: the SET 30 s wait is not moved");
    mon_timeq_tick();
    check(host_starts == starts + 1, "CLADJ 60 s: the SET wait ends 30 s after the SET");
    mon_rt_ended(p, left);

    /* PRIOR TQA,70: 106B in INITIAL and ACTUAL (TQ2 step 5) */
    at("PRIOR TPROG,70", MON_COMMAND_DONE, NL);
    check(p->initial.priority == 0106u && p->actual.priority == 0106u, "PRIOR TPROG,70: priority 106B, initial and actual");
    mon_rt_set_host(NULL);
}

/* RT given through 70B by an ND-100 program (UE-FUNC-C START gives "RT UEXPS"). nd-lang probe MRTC on lane 2, as
 * SYSTEM (docs/measurements/xmsg-200b-plan-2026-12-18.md section 11): every case back at P+1 with A D T X as loaded.
 * RT of a known program printed nothing (no CR LF, unlike the @ prompt); a parameter after the name (",X") made no
 * difference; RT NOSUCH printed CR LF ILLEGAL PARAMETER CR LF (one CR LF fewer than the prompt); RT with no name
 * asked RT-PROGRAM (NAME OR ADDRESS (OCT)):, not built here. */
static void rt_from_program(void) {
    char why[200];
    MonRtHost h = {fake_start, fake_abort, NULL};
    MonRtProgram* p = mon_rt_find("TPROG");
    const MonCommandFn fn = mon_command_at_door("RT", MON_DOOR_70B_ND100);
    check(fn != NULL, "MRTC: RT is open to ND-100 programs");
    if (!fn || !p) return;
    if (p->running) {
        const uint16_t left[8] = {0};
        mon_rt_ended(p, left);
    }
    mon_rt_set_host(&h);
    const int starts = host_starts;
    n = 0; out[0] = '\0';
    check(fn(" TPROG", why, sizeof why) == MON_COMMAND_DONE && out[0] == '\0' && host_starts == starts + 1 &&
              p->running == 1,
          "MRTC 01: 70B RT of a known program starts it and prints nothing");
    {
        const uint16_t left[8] = {0};
        mon_rt_ended(p, left);
    }
    n = 0; out[0] = '\0';
    check(fn(" TPROG,X", why, sizeof why) == MON_COMMAND_DONE && out[0] == '\0' && host_starts == starts + 2,
          "MRTC 04: 70B RT TPROG,X: the parameter after the name makes no difference");
    {
        const uint16_t left[8] = {0};
        mon_rt_ended(p, left);
    }
    n = 0; out[0] = '\0';
    check(fn(" NOSUCH", why, sizeof why) == MON_COMMAND_DONE && strcmp(out, NL "ILLEGAL PARAMETER" NL) == 0,
          "MRTC 02: 70B RT NOSUCH: CR LF ILLEGAL PARAMETER CR LF");
    n = 0; out[0] = '\0';
    check(fn("", why, sizeof why) == MON_COMMAND_NOT_SUPPORTED && out[0] == '\0',
          "MRTC 07: 70B RT with no name asks; not built, stops by name");
    mon_rt_set_host(NULL);
}

/* RT of a program with a segment two, as lane 2 started DSDS of DS-LOAD-SW-D04 (nd-lang
 * docs/measurements/test-content-lane2-2026-12-17.md section 8): NPIT 2B, APIT 1B, ring 1; RT started it at once
 * and LIST-RT-DESCRIPTION showed ACTUAL equal to INITIAL. RT hands it to the host with both segments in ACTUAL.
 * Other shapes with a segment two were not measured and stop by name: NPIT 1 and APIT 1, ring 2, a segment two
 * with no words, a segment with READ-PROGFILE's second bank. */
static unsigned host_seg2, host_npit, host_apit;
static int fake_start2(void* context, MonRtProgram* p, char* why, size_t why_max) {
    host_seg2 = p->actual.segment2;
    host_npit = p->actual.npit;
    host_apit = p->actual.apit;
    return fake_start(context, p, why, why_max);
}
static void rt_two_segments(void) {
    char why[200];
    MonRtHost h = {fake_start2, fake_abort, NULL};
    MonRtProgram* tp = mon_rt_find("TPROG");
    MonRtProgram* p = NULL;
    unsigned two = 0;
    check(tp != NULL && mon_rt_declare("TWOSG", &p, why, sizeof why) == 0 &&
              mon_rt_segment_new(0, 1, &two, why, sizeof why) == 0,
          "TWOSG and a segment two made");
    MonRtSegment* s2 = mon_rt_segment(two);
    if (!tp || !p || !s2) return;
    s2->image.words = calloc(0x10000u, sizeof *s2->image.words);
    check(s2->image.words != NULL, "segment two's words");
    if (!s2->image.words) return;
    s2->image.words[02003] = 0555;
    s2->image.low = s2->image.high = 02003;
    s2->image.loaded = 1;
    p->initial.segment1 = tp->initial.segment1;
    p->initial.segment2 = two;
    p->initial.npit = 2;
    p->initial.apit = 1;
    p->initial.ring = 1;
    p->initial.priority = 040;
    p->start_address = 02000;
    mon_rt_set_host(&h);
    const int starts = host_starts;
    n = 0;
    out[0] = '\0';
    at("RT TWOSG", MON_COMMAND_DONE, NL);
    check(host_starts == starts + 1 && host_seg2 == two && host_npit == 2u && host_apit == 1u && host_regs[0] == 02000u,
          "RT of DSDS's shape: the host gets segment two, NPIT 2, APIT 1, P = START ADDRESS");
    check(p->running == 1 && p->actual.segment2 == two && p->actual.ring == 1u, "ACTUAL = INITIAL, it runs");
    {
        const uint16_t left[8] = {02002, 0, 0, 0555, 0, 0, 0, 02000};
        mon_rt_ended(p, left);
    }
    p->initial.npit = 1;
    at("RT TWOSG", MON_COMMAND_NOT_SUPPORTED, "");
    p->initial.npit = 2;
    p->initial.ring = 2;
    at("RT TWOSG", MON_COMMAND_NOT_SUPPORTED, "");
    p->initial.ring = 1;
    s2->upper.loaded = 1;
    at("RT TWOSG", MON_COMMAND_NOT_SUPPORTED, "");
    s2->upper.loaded = 0;
    s2->image.loaded = 0;
    at("RT TWOSG", MON_COMMAND_NOT_SUPPORTED, "");
    s2->image.loaded = 1;
    check(host_starts == starts + 1, "the shapes not measured do not reach the host");
    mon_rt_set_host(NULL);
    (void)mon_rt_free("TWOSG");
    (void)mon_rt_segment_release(two);
}

/* RT of a program on one segment that holds READ-PROGFILE's two banks, as UEXPS on lane 2 (nd-lang
 * docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md, runs UE1 and UE3): NPIT 2B, APIT 1B, ring 0, no segment
 * two; SINTRAN started it (it then failed in the program). The host gets it with segment one only; it maps the
 * second bank in the normal page table and the first in the alternative one. Other page tables with a second bank
 * were not measured and stop by name. */
static void rt_one_segment_two_banks(void) {
    char why[200];
    MonRtHost h = {fake_start2, fake_abort, NULL};
    MonRtProgram* p = NULL;
    unsigned seg = 0;
    check(mon_rt_declare("BANKS", &p, why, sizeof why) == 0 && mon_rt_segment_new(0, 0, &seg, why, sizeof why) == 0,
          "BANKS and its segment made");
    MonRtSegment* s = mon_rt_segment(seg);
    if (!p || !s) return;
    s->image.words = calloc(0x10000u, sizeof *s->image.words);
    s->upper.words = calloc(0x10000u, sizeof *s->upper.words);
    check(s->image.words != NULL && s->upper.words != NULL, "the two banks' words");
    if (!s->image.words || !s->upper.words) return;
    s->image.loaded = s->upper.loaded = 1;
    s->image.high = 0153430u;
    s->upper.high = 076762u;
    p->initial.segment1 = seg;
    p->initial.npit = 2;
    p->initial.apit = 1;
    p->initial.ring = 0;
    p->initial.priority = 0101;
    p->start_address = 0;
    mon_rt_set_host(&h);
    const int starts = host_starts;
    n = 0;
    out[0] = '\0';
    at("RT BANKS", MON_COMMAND_DONE, NL);
    check(host_starts == starts + 1 && host_seg1 == seg && host_seg2 == 0u && host_npit == 2u && host_apit == 1u &&
              host_regs[0] == 0u,
          "RT of UEXPS's shape: the host gets segment one, NPIT 2, APIT 1, P = 0");
    check(p->running == 1 && p->actual.ring == 0u, "ACTUAL = INITIAL, it runs");
    {
        const uint16_t left[8] = {0};
        mon_rt_ended(p, left);
    }
    p->initial.npit = 1;
    p->initial.apit = 2;
    at("RT BANKS", MON_COMMAND_NOT_SUPPORTED, "");
    p->initial.npit = 1;
    p->initial.apit = 1;
    at("RT BANKS", MON_COMMAND_NOT_SUPPORTED, "");
    check(host_starts == starts + 1, "other page tables with a second bank do not reach the host");
    mon_rt_set_host(NULL);
    (void)mon_rt_free("BANKS");
    (void)mon_rt_segment_release(seg);
}

/* The RT LOADER lines of the COSMOS MODE files COS-COSP-VSX-E02, COS-FSART-E02 and COS-XFTRA-E02,
 * as lane 2 answered them typed at the * prompt as SYSTEM (nd-lang
 * docs/measurements/rt-loader-cosmos-modes-lane2-2026-12-09.md): an empty line gives the prompt
 * again; CLEAR-SEGMENT of a name no segment has: SEGMENT NAME NOT DEFINED; DELETE-PROGRAM of a
 * name no RT program has: NO SUCH RT-PROGRAM NAME; NEW-SEGMENT <name>,...: NEW SEGMENT NO:; READ-BINARY
 * and READ-PROGFILE print nothing; END-LOAD with no load operation open prints nothing;
 * parameters split by spaces as by commas; CLEAR-SEGMENT of a segment with an RT program lists it
 * and asks DELETING THIS RT-PROGRAM(S)?; READ-BINARY of a file not there: NO SUCH FILE NAME and
 * PARAMETER NO.  1 IS ILLEGAL, the loader goes on; READ-BINARY onto a segment built before asks
 * CHANGING EXISTING SEGMENT? until Y. The files here are hand-made: a BPUN with three words at
 * 100B, a one-bank :PROG with three words at 0. */
static int unfix_line(const char* line);
static void read_binary_no_segment(void);   /* below; run inside cosmos_modes, which has the test root */

/* The first RT LOADER block of (NOTIS)ID-LOAD-SW-B06:MODE, line for line (the "Y ..." text lines left out), as lane 2
 * gave it as SYSTEM (nd-lang tools/image/lane2-commands/M2IDL.cmds, MON lane high, 2026-12-22; the server file there
 * was the test root's NOTIS/ID-USSERVER-B03:PROG, here the small (COSMOS-BASIC)TP:PROG). Lane 2: NO SUCH RT-PROGRAM
 * NAME, SEGMENT NAME NOT DEFINED, YES taken, SEGMENT NAME NOT DEFINED for DELETE-SEGMENT-NAME with four empty fields
 * after the name, NEW SEGMENT NO:   132, the prompt for SET-PAGE-TABLE, READ-PROGFILE, DECLARE-PROGRAM IDMS,,,,, and
 * CHANGE-RT-DESCRIPTION IDMS,45,IDMS1SG,,0,0,1,2,,,,, (twelve fields), WRITE-SEG IDMS1SG,,,,,,, the segment's row.
 * LIST-RT-DESCRIPTION IDMS at @ then showed INITIAL 132B 0B, NPIT 1B, APIT 2B, RING 0, PRIORITY 45B, START ADDRESS 0B. */
static void id_load(void)
{
    char why[300], want[200];
    unsigned seg = 0;
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for ID-LOAD's lines");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("DELETE-PROGRAM IDMS", MON_RT_LOADER_MORE, NL "NO SUCH RT-PROGRAM NAME" NL "*");
    type("CLEAR-SEGMENT IDMS1SG", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
    type("YES", MON_RT_LOADER_MORE, NULL);
    type("DELETE-SEGMENT-NAME IDMS1SG,,,,", MON_RT_LOADER_MORE,
         NL "SEGMENT NAME NOT DEFINED" NL "*");
    check(mon_rt_segment_new(0u, 0u, &seg, why, sizeof why) == 0, "a free number for IDMS1SG");
    (void)mon_rt_segment_release(seg);
    snprintf(want, sizeof want, "NEW SEGMENT NO:%6o" NL "*", seg);
    type("NEW-BACKGROUND-SEGMENT IDMS1SG,0,DM,,,", MON_RT_LOADER_MORE, want);
    type("SET-PAGE-TABLE 1", MON_RT_LOADER_MORE, "*");
    type("READ-PROGFILE (COSMOS-BASIC)TP:PROG,IDMS1SG,1", MON_RT_LOADER_MORE, "*");
    {
        const MonRtSegment *s = mon_rt_segment(seg);
        char row[400];
        check(s != NULL, "IDMS1SG is in the RT LOADER's table");
        if (s)
        {
            snprintf(row, sizeof row,
                     NL NL "  SEG.  SEG.    LOWER  UPPER  MASS  SEG. RING PIT SEG.  SEG." NL
                           "  NO.   NAME    ADDR.  ADDR.  ADDR. FILE          PROT  TYPE" NL NL
                           "%6o %-7s%7o%7o%6o%5o%5o%4o  RFW   DEMAND" NL "*",
                     seg, "IDMS1SG", 0u, s->image.high | 01777u, s->mass, 0u, 0u, 1u);
            type("WRITE-SEG IDMS1SG,,,,,,,", MON_RT_LOADER_MORE, row);
        }
    }
    type("DECLARE-PROGRAM IDMS,,,,,", MON_RT_LOADER_MORE, "*");
    type("CHANGE-RT-DESCRIPTION IDMS,45,IDMS1SG,,0,0,1,2,,,,,", MON_RT_LOADER_MORE, "*");
    {
        const MonRtProgram *p = mon_rt_find("IDMS");
        check(p && p->initial.priority == 045u && p->initial.segment1 == seg &&
                  p->initial.segment2 == 0u && p->initial.npit == 1u && p->initial.apit == 2u &&
                  p->initial.ring == 0u && p->start_address == 0u,
              "IDMS: priority 45B, segment one IDMS1SG, NPIT 1, APIT 2, ring 0, start address 0 "
              "(M2IDL)");
    }
    type("EXIT", MON_RT_LOADER_EXIT, NULL);
}

static void cosmos_modes(void) {
    char root[] = "/tmp/ndmonlib-rtcos-XXXXXX";
    char path[600], why[300], want[200];
    unsigned seg_f = 0, seg_x = 0, seg_s = 0;
    char old_root[sizeof mon_system()->sintran_root];
    snprintf(old_root, sizeof old_root, "%s", mon_system()->sintran_root);
    check(mkdtemp(root) != NULL, "a test root");
    snprintf(path, sizeof path, "%s/SYSTEM", root);
    (void)mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/COSMOS-BASIC", root);
    (void)mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE* f = fopen(path, "w");
    if (f) {
        fputs("{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0},"
              " {\"name\": \"COSMOS-BASIC\", \"directory_index\": 0, \"user_index\": 1}]}", f);
        fclose(f);
    }
    {
        /* BPUN: a text part ending in "!", then address, count, the words, their sum (the three COSMOS
         * files have exactly this shape: nothing after the sum). */
        static const uint8_t tb[] = {'\r', '\n', '1', '!', 0, 0100, 0, 3, 0, 1, 0, 2, 0, 3, 0, 6};
        snprintf(path, sizeof path, "%s/COSMOS-BASIC/TB.BPUN", root);
        f = fopen(path, "wb");
        if (f) {
            fwrite(tb, 1, sizeof tb, f);
            fclose(f);
        }
    }
    {
        uint8_t tp[512 + 6] = {0};
        tp[6] = 0, tp[7] = 2;                /* Bank 1: 0 to 2 */
        tp[8] = 0377, tp[9] = 0377;          /* Bank 2: first 177777B, last 0: none */
        tp[12] = 0377, tp[13] = 0377;
        tp[513] = 011, tp[515] = 022, tp[517] = 033;
        snprintf(path, sizeof path, "%s/COSMOS-BASIC/TP.PROG", root);
        f = fopen(path, "wb");
        if (f) {
            fwrite(tp, 1, sizeof tp, f);
            fclose(f);
        }
    }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("SYSTEM");
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    mon_segments_forget();
    mon_rt_forget();
    {
        char hp[1024], hw[300] = "";
        const int r = mon_file_host_path_read("(COSMOS-BASIC)TB", "BPUN", hp, sizeof hp, hw, sizeof hw);
        if (r != 0) printf("  (COSMOS-BASIC)TB not found: %s\n", hw);
        check(r == 0, "(COSMOS-BASIC)TB:BPUN is found in the test root");
    }

    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for the COSMOS lines");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("CLEAR-SEGMENT COSPOOL", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
    type("DELETE-PROGRAM FSART", MON_RT_LOADER_MORE, NL "NO SUCH RT-PROGRAM NAME" NL "*");
    type("SET-PAGE-TABLE 1", MON_RT_LOADER_MORE, "*");

    /* COS-FSART-E02 */
    check(mon_rt_segment_new(0u, 0u, &seg_f, why, sizeof why) == 0, "a free number");
    (void)mon_rt_segment_release(seg_f);
    snprintf(want, sizeof want, "NEW SEGMENT NO:%6o" NL "*", seg_f);
    type("NEW-SEGMENT FSASG,,DM,,,,,", MON_RT_LOADER_MORE, want);
    type("READ-BINARY (COSMOS-BASIC)TB FSASG,,,", MON_RT_LOADER_MORE, "*");
    {
        const MonRtSegment* s = mon_rt_segment(seg_f);
        check(s && s->ring == 0u && s->image.words && s->image.words[0100] == 1u && s->image.words[0101] == 2u &&
                  s->image.words[0102] == 3u && s->image.low == 0100u && s->image.high == 0102u &&
                  s->image.next == 0103u,
              "READ-BINARY put the three words at 100B on FSASG, ring 0");
    }
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("DECLARE-PROGRAM FSART,,,", MON_RT_LOADER_MORE, "*");
    type("CHANGE-RT-DESCRIPTION FSART 40 FSASG 0 0,,,,", MON_RT_LOADER_MORE, "*");
    {
        const MonRtProgram* p = mon_rt_find("FSART");
        check(p && p->initial.priority == 040u && p->initial.segment1 == seg_f && p->initial.segment2 == 0u &&
                  p->start_address == 0u,
              "FSART: priority 40B, segment one FSASG, start address 0");
    }
    type("END-LOAD", MON_RT_LOADER_MORE, "*");

    /* COS-XFTRA-E02 */
    snprintf(want, sizeof want, "NEW SEGMENT NO:%6o" NL "*", seg_f + 1u);
    type("NEW-SEGMENT XFTRAD,2,,,,,,,,,,,,,,,", MON_RT_LOADER_MORE, want);
    seg_x = seg_f + 1u;
    type("READ-PROGFILE (COSMOS-BASIC)TP,,,,,", MON_RT_LOADER_MORE, "*");
    {
        const MonRtSegment* s = mon_rt_segment(seg_x);
        check(s && s->ring == 2u && s->image.words && s->image.words[0] == 011u && s->image.words[1] == 022u &&
                  s->image.words[2] == 033u && s->image.low == 0u && s->image.high == 2u,
              "READ-PROGFILE put Bank 1 at 0 on XFTRAD");
    }
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("DECLARE-PROGRAM XFTRAD,,", MON_RT_LOADER_MORE, "*");
    type("CHANGE-RT-DESCRIPTION XFTRAD 30 XFTRAD,,0,,,,,,", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("XFTRAD") && mon_rt_find("XFTRAD")->initial.segment1 == seg_x &&
              mon_rt_find("XFTRAD")->initial.priority == 030u,
          "XFTRAD: priority 30B on segment XFTRAD");

    /* the second run of COS-FSART-E02 and COS-XFTRA-E02 */
    type("DELETE-PROGRAM FSART", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("FSART") == NULL, "FSART deleted");
    type("CLEAR-SEGMENT FSASG", MON_RT_LOADER_MORE, "*");
    check(mon_rt_segment(seg_f) == NULL, "FSASG cleared");
    type("CLEAR-SEGMENT XFTRAD", MON_RT_LOADER_MORE,
         NL "RT-PROGRAMS ON SEGMENT:" NL NL " XFTRAD " NL NL "DELETING THIS RT-PROGRAM(S)? ");
    type("NO", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("XFTRAD") && mon_rt_segment(seg_x), "NO keeps XFTRAD and its segment");
    type("CLEAR-SEGMENT XFTRAD", MON_RT_LOADER_MORE,
         NL "RT-PROGRAMS ON SEGMENT:" NL NL " XFTRAD " NL NL "DELETING THIS RT-PROGRAM(S)? ");
    type("YES", MON_RT_LOADER_MORE, "*");
    check(!mon_rt_find("XFTRAD") && !mon_rt_segment(seg_x), "YES deletes XFTRAD and clears its segment");

    /* READ-BINARY of a file not there, outside a job: the loader goes on */
    type("READ-BINARY (COSMOS-BASIC)NOSUCHF,22", MON_RT_LOADER_MORE,
         NL "NO SUCH FILE NAME" NL NL "PARAMETER NO.  1 IS ILLEGAL" NL "*");

    /* READ-BINARY onto a segment built before: CHANGING EXISTING SEGMENT? until Y */
    type("NEW-SEGMENT COSPOOL,2,DM,,,,,,,", MON_RT_LOADER_MORE, NULL);
    seg_s = 0u;
    for (size_t i = 0; i < mon_system()->rt.segment_count; i++)
        if (strcmp(mon_system()->rt.segments[i].name, "COSPOOL") == 0) seg_s = mon_system()->rt.segments[i].number;
    check(seg_s != 0u, "NEW-SEGMENT COSPOOL made a segment");
    type("READ-BINARY (COSMOS-BASIC)TB,COSPOOL,,,", MON_RT_LOADER_MORE, "*");
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("READ-BINARY (COSMOS-BASIC)TB COSPOOL", MON_RT_LOADER_MORE, NL "CHANGING EXISTING SEGMENT? ");
    type("", MON_RT_LOADER_MORE, NL "CHANGING EXISTING SEGMENT? ");
    type("RT-LOADER", MON_RT_LOADER_MORE, NL "CHANGING EXISTING SEGMENT? ");
    type("Y", MON_RT_LOADER_MORE, "*");

    /* COS-COSP-VSX-E02's short forms on a program that is there */
    type("DECLARE-PROGRAM COSPO,,", MON_RT_LOADER_MORE, "*");
    type("CHANGE-RT-DESCRIPTION COSPO,54,COSPOOL,,,,,,,,", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("COSPO") && mon_rt_find("COSPO")->initial.segment1 == seg_s, "COSPO on COSPOOL");
    type("CHANGE-RT-DESCRIPTION COSPO,,0,,,,,,,", MON_RT_LOADER_MORE, "*");
    check(mon_rt_find("COSPO") && mon_rt_find("COSPO")->initial.segment1 == 0u &&
              mon_rt_find("COSPO")->initial.priority == 054u,
          "COSPO,,0: segment one 0, the priority kept (ND-60.051.8: a blank is the old value)");
    /* TCP-IP-LO-D02 (lane 2, nd-lang lane2-commands/TCL1.cmds): NEW-BACK-SEGMENT TCPPS,,DM,,,,, is
     * NEW-BACKGROUND-SEGMENT: NEW SEGMENT NO: and the number, as NEW-SEGMENT prints it for a name. */
    {
        unsigned seg_t = 0;
        check(mon_rt_segment_new(0u, 0u, &seg_t, why, sizeof why) == 0, "a free number");
        (void)mon_rt_segment_release(seg_t);
        snprintf(want, sizeof want, "NEW SEGMENT NO:%6o" NL "*", seg_t);
        type("NEW-BACK-SEGMENT TCPPS,,DM,,,,,", MON_RT_LOADER_MORE, want);
        const MonRtSegment* s = mon_rt_segment(seg_t);
        check(s && s->background && s->demand && s->ring == 0u && strcmp(s->name, "TCPPS") == 0,
              "NEW-BACK-SEGMENT TCPPS: a background segment, demand, ring 0, called TCPPS");
        /* READ-PROGFILE with the segment named, as TCP-IP-LO-D02 types it (TCL1): nothing printed. */
        type("READ-PROGFILE (COSMOS-BASIC)TP,TCPPS,,,,,", MON_RT_LOADER_MORE, "*");
        check(s && s->image.loaded, "READ-PROGFILE (COSMOS-BASIC)TP,TCPPS put the program on TCPPS");
        type("END-LOAD", MON_RT_LOADER_MORE, "*");
    }

    /* WRITE-SEGMENTS' MASS ADDR. is the segment's place in SINTRAN's segment file: not kept here */
    type("WRITE-SEGMENT COSPOOL,,,,", MON_RT_LOADER_STOP, "");

    /* A reentrant segment in the RT LOADER (lane 2, nd-lang docs/measurements/reentrant-other-user-define-lane2-
     * 2026-12-13.md, runs S99A to S99C, the steps of the NOTIS load mode files): DELETE-SEGMENT-NAME of a name no
     * segment has: SEGMENT NAME NOT DEFINED; CLEAR-SEGMENT of the segment of a subsystem: CLEARING
     * "REENTRANT-SUBSYSTEM" SEGMENT?, NO leaves it, YES clears it and the names stay listed; DELETE-SEGMENT-NAME then
     * takes the name off and prints nothing; the subsystem names stay. */
    {
        unsigned cct = 0;
        check(mon_segment_load("CCT", "(COSMOS-BASIC)TP", &cct, why, sizeof why) == 0, "segment CCT loaded");
        /* SINTRAN has one segment table: a segment LOAD-REENTRANT-SEGMENT makes never gets a number a loader segment
         * has (the NOTIS lane, sintranx m32, notis-lane-2026-12-23.md sue9: UE-MENU-C got 213B, which RT-LOADER.json
         * already gave an RT-loader segment) */
        check(mon_rt_segment(cct) == NULL, "LOAD-REENTRANT-SEGMENT CCT: not on a number a loader segment has");
        check(mon_reentrant_define("CONNECT-TO", 05314u, 05314u, cct, why, sizeof why) == 0, "CONNECT-TO on CCT");
        check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER for the reentrant steps");
        n = 0;
        out[0] = '\0';
        type("DELETE-SEGMENT-NAME NOSUCHS", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        type("DELETE-SEGMENT-NAME  NOSUCHS", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        /* The short form of TCP-IP-LO-D02:MODE, part by part (lane 2, nd-lang lane2-commands/TCL1.cmds): */
        type("DEL-SEG-NAME NOSUCHS", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        /* A name in small letters that no segment has (lane 2, nd-lang docs/measurements/core-round36-2026-12-14.md
         * section 2, DS-LOAD-SW-D04:MODE as SYSTEM): CLEAR-SEGMENT dsddseg and DELETE-SEGMENT-NAME dsddseg both
         * print SEGMENT NAME NOT DEFINED, as for a name in capitals. */
        type("CLEAR-SEGMENT dsddseg", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        type("DELETE-SEGMENT-NAME dsddseg", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        /* Small letters find the segment named in capitals, and N and Y answer the question (lane 2, nd-lang
         * docs/measurements/core-round37-2026-12-14.md section 3, runs lc1, lcn, lcy on the pack after
         * DS-LOAD-SW-D04:MODE): CLEAR-SEGMENT ds1d (DS1D, no subsystem name on it) and CLEAR-SEGMENT dsd (NOTIS-DS on
         * it) asked CLEARING "REENTRANT-SUBSYSTEM" SEGMENT?; DELETE-SEGMENT-NAME ds2d gave the prompt; after N NOTIS-DS
         * ran, after Y it gave ERROR 16 SEGMENT NOT LOADED. */
        type("CLEAR-SEGMENT cct", MON_RT_LOADER_MORE, NL "CLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? ");
        type("N", MON_RT_LOADER_MORE, "*");
        check(mon_segment_by_number(cct) && mon_segment_by_number(cct)->pages > 0u, "N: CCT keeps its pages");
        {
            unsigned lone = 0;
            check(mon_segment_load("LONE", "(COSMOS-BASIC)TP", &lone, why, sizeof why) == 0, "segment LONE loaded");
            type("CLEAR-SEGMENT lone", MON_RT_LOADER_MORE, NL "CLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? ");
            type("Y", MON_RT_LOADER_MORE, "*");
            check(mon_segment_by_number(lone) && mon_segment_by_number(lone)->pages == 0u,
                  "Y: LONE, no subsystem name on it, cleared");
            type("DELETE-SEGMENT-NAME lone", MON_RT_LOADER_MORE, "*");
            check(mon_segment_number("LONE", 4) == -1, "DELETE-SEGMENT-NAME lone: the name LONE is gone");
        }
        type("CLEAR-SEGMENT CCT", MON_RT_LOADER_MORE, NL "CLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? ");
        type("NO", MON_RT_LOADER_MORE, "*");
        check(mon_segment_by_number(cct) && mon_segment_by_number(cct)->pages > 0u, "NO: CCT keeps its pages");
        type("CLEAR-SEGMENT CCT", MON_RT_LOADER_MORE, NL "CLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? ");
        type("YES", MON_RT_LOADER_MORE, "*");
        type("YES", MON_RT_LOADER_MORE, "*");
        check(mon_segment_by_number(cct) && mon_segment_by_number(cct)->pages == 0u, "YES: CCT cleared");
        type("DELETE-SEGMENT-NAME CCT", MON_RT_LOADER_MORE, "*");
        check(mon_segment_number("CCT", 3) == -1, "DELETE-SEGMENT-NAME CCT: the name is gone");
        check(mon_reentrant_at(0) && strcmp(mon_reentrant_at(0)->name, "CONNECT-TO") == 0 &&
                  mon_reentrant_at(0)->segment == cct, "CONNECT-TO still listed on the segment's number");
        type("CLEAR-SEGMENT CCT", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
        type("EXIT", MON_RT_LOADER_EXIT, NULL);
    }
    mon_rt_forget();
    mon_segments_forget();
    read_binary_no_segment();
    id_load();
    mon_config_set_sintran_root(old_root);   /* the root before this test: the loader writes to the root after each line */
    snprintf(path, sizeof path, "rm -rf '%s'", root);
    if (system(path) != 0) printf("could not remove %s\n", root);
}

/* The segment that has this name, or NULL (the loader's numbers start at 132B). */
static MonRtSegment* named(const char* name) {
    for (unsigned k = 0; k < 01000u; k++) {
        MonRtSegment* g = mon_rt_segment(k);
        if (g && strcmp(g->name, name) == 0) return g;
    }
    return NULL;
}

/* SET-PAGE-TABLE 2 and the protection bits RF and NP, the lines of (NOTIS)DS-LOAD-SW-D04:MODE (nd-lang
 * docs/measurements/test-content-lane2-2026-12-17.md section 4, lane 2): DSDSSEG made after SET-PAGE-TABLE 2
 * with RF,NP had PIT 2 and protection RF; DSDDSEG after SET-PAGE-TABLE 1 with empty fields PIT 1 and RFW. */
static void page_table_two(void) {
    char why[200];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for SET-PAGE-TABLE 2");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("SET-PAGE-TABLE 2", MON_RT_LOADER_MORE, "*");
    type("NEW-BACKGROUND-SEGMENT PTDSSEG,1,DM,RF,NP", MON_RT_LOADER_MORE, NULL);
    const MonRtSegment* a = named("PTDSSEG");
    check(a && a->pit == 2u && a->read_fetch_only, "after SET-PAGE-TABLE 2: PIT 2, protection RF");
    type("SET-PAGE-TABLE 1", MON_RT_LOADER_MORE, "*");
    type("NEW-BACKGROUND-SEGMENT PTDDSEG,1,DM,,,", MON_RT_LOADER_MORE, NULL);
    const MonRtSegment* b = named("PTDDSEG");
    check(b && b->pit == 1u && !b->read_fetch_only, "after SET-PAGE-TABLE 1: PIT 1, protection RFW");
    type("SET-PAGE-TABLE 3", MON_RT_LOADER_STOP, NULL);
}

/* READ-BINARY with no segment: onto the load operation's one segment (lane 2, the DS-LOAD-SW-D04 lines,
 * the same section). The test root's (COSMOS-BASIC)TB:BPUN is the file, as in cosmos_modes. */
static void read_binary_no_segment(void) {
    char why[200];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for READ-BINARY with no segment");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("NEW-BACKGROUND-SEGMENT RBNOSEG,1,DM,,,", MON_RT_LOADER_MORE, NULL);
    {   /* TB's block with 0 bytes after its sum, as DS-DSSEG-D04:BPUN has them */
        static const uint8_t tbz[] = {'\r', '\n', '1', '!', 0, 0100, 0, 3, 0, 1, 0, 2, 0, 3, 0, 6, 0, 0, 0, 0, 0};
        char hp[1024], hw[300] = "";
        if (mon_file_host_path_read("(COSMOS-BASIC)TB", "BPUN", hp, sizeof hp, hw, sizeof hw) == 0) {
            char* dot = strrchr(hp, '/');
            if (dot) {
                snprintf(dot + 1, sizeof hp - (size_t)(dot + 1 - hp), "TBZ.BPUN");
                FILE* z = fopen(hp, "wb");
                if (z) {
                    fwrite(tbz, 1, sizeof tbz, z);
                    fclose(z);
                }
            }
        }
    }
    type("READ-BINARY (COSMOS-BASIC)TBZ,,", MON_RT_LOADER_MORE, "*");
    const MonRtSegment* a = named("RBNOSEG");
    check(a && a->image.loaded, "READ-BINARY with no segment: the words are on the one new segment");
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("NEW-BACKGROUND-SEGMENT RBNOSG2,1,DM,,,", MON_RT_LOADER_MORE, NULL);
    type("READ-BINARY (COSMOS-BASIC)TB,,", MON_RT_LOADER_MORE, "*");
    type("END-LOAD", MON_RT_LOADER_MORE, "*");
    type("DECLARE-PROGRAM RBDS,,,,", MON_RT_LOADER_MORE, "*");
    /* DS-LOAD-SW-D04's line: segment two a loader segment, alternative page table 1 */
    type("CHANGE-RT-DESCRIPTION RBDS,40,RBNOSEG,RBNOSG2,0,1,2,1", MON_RT_LOADER_MORE, "*");
    const MonRtProgram* p = mon_rt_find("RBDS");
    const MonRtSegment* b = named("RBNOSG2");
    check(p && a && b && p->initial.segment1 == a->number && p->initial.segment2 == b->number && p->initial.npit == 2u &&
              p->initial.apit == 1u && p->initial.ring == 1u && p->initial.priority == 040u,
          "CHANGE-RT-DESCRIPTION with segment two: INITIAL seg1 seg2, NPIT 2, APIT 1, RING 1, PRIORITY 40B");
    type("EXIT", MON_RT_LOADER_EXIT, NULL);
    /* A block from 0 to 177777B onto a NEW-SEGMENT segment: lane 2 refused it (VIRTUAL ADDRESS AREA IS FULL, then
     * RESET-LOADER MUST BE USED!; section 6); not built, it stops by name */
    {
        char hp[1024], hw[300] = "";
        if (mon_file_host_path_read("(COSMOS-BASIC)TB", "BPUN", hp, sizeof hp, hw, sizeof hw) == 0) {
            char* slash = strrchr(hp, '/');
            if (slash) {
                snprintf(slash + 1, sizeof hp - (size_t)(slash + 1 - hp), "TBFULL.BPUN");
                FILE* z = fopen(hp, "wb");
                if (z) {
                    static const uint8_t head[] = {0x31, 0x21, 0, 0, 0377, 0136};   /* "1!", address 0, 177536B words as DS-DDSEG-D04 */
                    fwrite(head, 1, sizeof head, z);
                    for (unsigned k = 0; k < 0177536u * 2u + 2u; k++) fputc(0, z);   /* the words 0, the sum 0 */
                    fclose(z);
                }
            }
        }
        check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for a full block");
        n = 0;
        out[0] = '\0';
        type("", MON_RT_LOADER_MORE, "*");
        type("NEW-SEGMENT FULLSEG,,DM,,,", MON_RT_LOADER_MORE, NULL);
        type("READ-BINARY (COSMOS-BASIC)TBFULL,FULLSEG,", MON_RT_LOADER_STOP, NULL);
    }
    /* READ-PROGFILE after SET-PAGE-TABLE 2, its page table given as 2: the segment kept page table 1 (lane 2,
     * QQA1 to QQA3, test-content-lane2-2026-12-17.md section 6) */
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for READ-PROGFILE after SET-PAGE-TABLE 2");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("SET-PAGE-TABLE 2", MON_RT_LOADER_MORE, "*");
    type("new-segment pfseg,,DM,,,", MON_RT_LOADER_MORE, NULL);   /* small letters: taken as PFSEG (lane 2, ueseg) */
    type("READ-PROGFILE (COSMOS-BASIC)TP,pfseg,2,", MON_RT_LOADER_MORE, "*");   /* the segment in small letters too */
    const MonRtSegment* pf = named("PFSEG");
    check(pf && pf->image.loaded && pf->pit == 1u, "READ-PROGFILE after SET-PAGE-TABLE 2: PIT 1");
    type("END-LOAD", MON_RT_LOADER_MORE, NULL);
    type("EXIT", MON_RT_LOADER_EXIT, NULL);
    /* READ-PROGFILE of a two-bank :PROG (lane 2, UE-PSERVER-C03, test-content-lane2-2026-12-17.md section 9): with
     * page table 1 Bank 1 from 0 and Bank 2 from 200000B; after SET-PAGE-TABLE 2 Bank 2 from 0 and Bank 1 from
     * 200000B. A small file of the same shape: Bank 1 0 to 2 (11 22 33), Bank 2 0 to 1 (44 55). */
    {
        char hp[1024], hw[300] = "";
        if (mon_file_host_path_read("(COSMOS-BASIC)TB", "BPUN", hp, sizeof hp, hw, sizeof hw) == 0) {
            char* slash = strrchr(hp, '/');
            if (slash) {
                snprintf(slash + 1, sizeof hp - (size_t)(slash + 1 - hp), "TWOBANK.PROG");
                static uint8_t pb[0x20200 + 4];
                memset(pb, 0, sizeof pb);
                pb[7] = 2;          /* Bank 1: first 0, last 2 */
                pb[11] = 1;         /* Bank 2: first 0, last 1; word 6 0 */
                pb[513] = 011, pb[515] = 022, pb[517] = 033;
                pb[0x20201] = 044, pb[0x20203] = 055;
                FILE* z = fopen(hp, "wb");
                if (z) {
                    fwrite(pb, 1, sizeof pb, z);
                    fclose(z);
                }
            }
        }
        for (unsigned pt = 1; pt <= 2u; pt++) {
            check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for a two-bank READ-PROGFILE");
            n = 0;
            out[0] = '\0';
            type("", MON_RT_LOADER_MORE, "*");
            type(pt == 1u ? "SET-PAGE-TABLE 1" : "SET-PAGE-TABLE 2", MON_RT_LOADER_MORE, "*");
            type(pt == 1u ? "NEW-SEGMENT TWOB1,,DM,,," : "NEW-SEGMENT TWOB2,,DM,,,", MON_RT_LOADER_MORE, NULL);
            type(pt == 1u ? "READ-PROGFILE (COSMOS-BASIC)TWOBANK,TWOB1,," : "READ-PROGFILE (COSMOS-BASIC)TWOBANK,TWOB2,,",
                 MON_RT_LOADER_MORE, "*");
            const MonRtSegment* tw = named(pt == 1u ? "TWOB1" : "TWOB2");
            const bool lowok = tw && tw->image.words &&
                               (pt == 1u ? (tw->image.words[0] == 011 && tw->image.words[2] == 033)
                                         : (tw->image.words[0] == 044 && tw->image.words[1] == 055));
            const bool upok = tw && tw->upper.words &&
                              (pt == 1u ? (tw->upper.words[0] == 044 && tw->upper.words[1] == 055)
                                        : (tw->upper.words[0] == 011 && tw->upper.words[2] == 033));
            check(lowok && upok, pt == 1u ? "two banks, page table 1: Bank 1 low, Bank 2 from 200000B"
                                          : "two banks, page table 2: Bank 2 low, Bank 1 from 200000B");
            type("END-LOAD", MON_RT_LOADER_MORE, NULL);
            type("EXIT", MON_RT_LOADER_EXIT, NULL);
        }
    }
    /* UE-LOAD's lines for UEXPS, then the name questions after it (lane 2, nd-lang runs UE1 and UE2,
     * docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md): the program's segment found by CLEAR-SEGMENT in
     * small letters and in capitals (its RT program listed), NEW-SEGMENT of the name refused as PARAMETER NO. 1,
     * and a segment with no words: SEGMENT NOT USED for WRITE-SEGMENT and CLEAR-SEGMENT, the segment kept. */
    {
        check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for UE-LOAD's lines");
        n = 0;
        out[0] = '\0';
        type("", MON_RT_LOADER_MORE, "*");
        type("new-segment ueseg,,DM,,,", MON_RT_LOADER_MORE, NULL);
        type("read-progfile (COSMOS-BASIC)TWOBANK,ueseg,,", MON_RT_LOADER_MORE, "*");
        type("declare-program uexps,,", MON_RT_LOADER_MORE, "*");
        type("end-load", MON_RT_LOADER_MORE, NULL);
        type("change-rt-descr uexps 101 ueseg,,0,,2,,,", MON_RT_LOADER_MORE, "*");
        const MonRtProgram* ue = mon_rt_find("UEXPS");
        const MonRtSegment* us = named("UESEG");
        check(ue && us && ue->initial.segment1 == us->number && ue->initial.segment2 == 0u,
              "UEXPS: INITIAL UESEG 0B (lane 2 UE1)");
        check(ue && ue->initial.npit == 2u && ue->initial.apit == 1u, "UEXPS: NPIT 2B, APIT 1B (lane 2 UE1)");
        check(ue && ue->initial.ring == 0u, "UEXPS: RING 0 (lane 2 UE1)");
        check(ue && ue->initial.priority == 0101u && ue->start_address == 0u,
              "UEXPS: PRIORITY 101B, START ADDRESS 0B (lane 2 UE1)");
        /* WRITE-SEGMENT of a segment with words: the table as lane 2 printed it (run UE1:
         * "   143 UESEG        0 277777 21214    0    0   1  RFW   DEMAND"), the MASS ADDR. sintranx's own count of
         * segment-file pages (Ronny 2026-12-18, question 11): given at END-LOAD, the next segment's is this one's
         * plus its pages, and it is kept between starts with the loader's file. TWOBANK's Bank 2 ends at 1, so the
         * upper address is 200000B + 1777B. */
        check(us && us->mass_set, "UESEG has its segment-file page after END-LOAD");
        if (us && us->mass_set) {
            char want[400];
            snprintf(want, sizeof want,
                     NL NL "  SEG.  SEG.    LOWER  UPPER  MASS  SEG. RING PIT SEG.  SEG." NL
                     "  NO.   NAME    ADDR.  ADDR.  ADDR. FILE          PROT  TYPE" NL NL
                     "%6o UESEG        0 201777%6o    0    0   1  RFW   DEMAND" NL "*",
                     us->number, us->mass);
            type("WRITE-SEGMENT UESEG,,,", MON_RT_LOADER_MORE, want);
            const unsigned ue_mass = us->mass, ue_number = us->number;
            type("NEW-SEGMENT UEONE,,DM,,,", MON_RT_LOADER_MORE, NULL);
            type("READ-PROGFILE (COSMOS-BASIC)TP,UEONE,,", MON_RT_LOADER_MORE, "*");
            type("END-LOAD", MON_RT_LOADER_MORE, NULL);
            const MonRtSegment* one = named("UEONE");
            check(one && one->mass_set && one->mass == ue_mass + 0101u,
                  "the next segment's MASS ADDR. is UESEG's plus its 101B pages (0 to 201777B)");
            type("EXIT-LOADER", MON_RT_LOADER_EXIT, NULL);
            mon_rt_forget();
            const MonRtSegment* again = named("UESEG");
            check(again && again->number == ue_number && again->mass_set && again->mass == ue_mass,
                  "UESEG's MASS ADDR. is kept between starts");
            check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins after the new start");
            n = 0;
            out[0] = '\0';
            type("", MON_RT_LOADER_MORE, "*");
        }
        type("EXIT-LOADER", MON_RT_LOADER_EXIT, NULL);
        check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again after UE-LOAD's lines");
        n = 0;
        out[0] = '\0';
        type("", MON_RT_LOADER_MORE, "*");
        const char* listed = NL "RT-PROGRAMS ON SEGMENT:" NL NL " UEXPS  " NL NL "DELETING THIS RT-PROGRAM(S)? ";
        type("clear-segment ueseg", MON_RT_LOADER_MORE, listed);
        type("NO", MON_RT_LOADER_MORE, "*");
        type("CLEAR-SEGMENT UESEG", MON_RT_LOADER_MORE, listed);
        type("NO", MON_RT_LOADER_MORE, "*");
        type("new-segment ueseg,,DM,,,", MON_RT_LOADER_MORE, NL "PARAMETER NO.  1 IS ILLEGAL" NL "*");
        type("NEW-SEGMENT UESEG,,DM,,,", MON_RT_LOADER_MORE, NL "PARAMETER NO.  1 IS ILLEGAL" NL "*");
        type("NEW-SEGMENT QQE1,,DM,,,", MON_RT_LOADER_MORE, NULL);
        type("END-LOAD", MON_RT_LOADER_MORE, NULL);
        type("WRITE-SEGMENT QQE1,,,", MON_RT_LOADER_MORE, NL "SEGMENT NOT USED" NL "*");
        type("CLEAR-SEGMENT QQE1", MON_RT_LOADER_MORE, NL "SEGMENT NOT USED" NL "*");
        type("WRITE-SEGMENT QQE1,,,", MON_RT_LOADER_MORE, NL "SEGMENT NOT USED" NL "*");
        check(named("QQE1") != NULL, "CLEAR-SEGMENT of a segment with no words keeps it");
        type("EXIT-LOADER", MON_RT_LOADER_EXIT, NULL);
    }
    /* UNFIX of the loader segment's name, typed in small letters (lane 2: unfix ueseg after UESEG was loaded) */
    check(unfix_line("unfix rbnoseg") == MON_COMMAND_DONE && n == 0,
          "UNFIX of a loader segment's name, in small letters: nothing printed");
}

/* Command names in small letters (nd-lang run of 2026-12-17 on lane 2, docs/measurements/test-content-lane2-2026-12-17.md:
 * clear-segment qqzz and delete-segment-name qqzz each SEGMENT NAME NOT DEFINED, exit back to @; the lines of
 * (SYSTEM)UE-LOAD-NO:MODE are in small letters). */
static void small_letters(void) {
    char why[200];
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for small letters");
    n = 0;
    out[0] = '\0';
    type("", MON_RT_LOADER_MORE, "*");
    type("clear-segment qqzz", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
    type("delete-segment-name qqzz", MON_RT_LOADER_MORE, NL "SEGMENT NAME NOT DEFINED" NL "*");
    type("exit", MON_RT_LOADER_EXIT, NULL);
}


/* Feeds one loader line; its console text is not compared here. */
static MonRtLoaderNext feed(const char* line) {
    char why[300] = "";
    const MonRtLoaderNext r = mon_rt_loader_line(line, why, sizeof why);
    if (r == MON_RT_LOADER_STOP) printf("  stopped at %s: %s\n", line, why);
    n = 0;
    out[0] = '\0';
    return r;
}

/* The RT LOADER's work is there after a new start (Ronny's answer to question 27 of 2026-12-18: option 1, a file
 * of ndmonlib's own under the root's SINTRANX folder, written on each change and read at start; nd-lang
 * docs/measurements/rt-loader-files-2026-12-18.md). Lane 2, runs RTP1 to RTP4 of that page: after SINTRAN III
 * was started again from the pack the loader had written, WHAT-IS still knew the declared program and the
 * segment name, LIST-RT-DESCRIPTION showed the same INITIAL line, ACTUAL 0B 0B 0B 0B 0 0B (the actual priority
 * 50B before the new start), START ADDRESS 0B, CPU time 0 and registers 0, and RT started the program. */
static void kept_between_starts(void) {
    char root[] = "/tmp/ndmon-rtkeep-XXXXXX", path[300], why[300], old_root[sizeof mon_system()->sintran_root];
    /* T2 of load_dialogue: one word, 7, at address 0, no MAIN */
    uint8_t t2[] = {017, 001, 0000, 0007, 021, 0, 0, 023};
    const unsigned c = (0u - (017u + 001u + 7u + 021u)) & 0xffffu;
    struct stat st;
    t2[5] = (uint8_t)(c >> 8);
    t2[6] = (uint8_t)c;
    snprintf(old_root, sizeof old_root, "%s", mon_system()->sintran_root);
    check(mkdtemp(root) != NULL, "a test root for the kept work");
    snprintf(path, sizeof path, "%s/SYSTEM", root);
    (void)mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE* f = fopen(path, "w");
    if (f) {
        fputs("{\"users\": [{\"name\": \"SYSTEM\", \"directory_index\": 0, \"user_index\": 0}]}", f);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/SYSTEM/T2.BRF", root);
    f = fopen(path, "wb");
    if (f) {
        fwrite(t2, 1, sizeof t2, f);
        fclose(f);
    }
    mon_config_set_sintran_root(root);
    mon_config_set_current_user("SYSTEM");
    snprintf(mon_session()->user, sizeof mon_session()->user, "%s", "SYSTEM");
    mon_segments_forget();
    mon_rt_forget();

    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for the kept work");
    n = 0;
    out[0] = '\0';
    check(feed("NEW-SEGMENT RTPSEG,2,,,") == MON_RT_LOADER_MORE, "NEW-SEGMENT RTPSEG");
    check(feed("DECLARE-PROGRAM RTPA") == MON_RT_LOADER_MORE && feed("") == MON_RT_LOADER_MORE, "DECLARE-PROGRAM RTPA");
    check(feed("LOAD T2,RTPSEG,") == MON_RT_LOADER_MORE, "LOAD T2 on RTPSEG");
    check(feed("END-LOAD") == MON_RT_LOADER_MORE, "END-LOAD");
    check(feed("CHANGE-RT-DESCRIPTION RTPA,50,RTPSEG,,,2,,") == MON_RT_LOADER_MORE, "CHANGE-RT-DESCRIPTION RTPA");
    /* declared only, as REGSA in RTP1: WHAT-IS still knew it after the new start (RTP2) */
    check(feed("DECLARE-PROGRAM RTPB") == MON_RT_LOADER_MORE && feed("") == MON_RT_LOADER_MORE, "DECLARE-PROGRAM RTPB");
    check(feed("EXIT-LOADER") == MON_RT_LOADER_EXIT, "EXIT-LOADER");

    const MonRtProgram* a = mon_rt_find("RTPA");
    const MonRtSegment* s = mon_rt_segment_named("RTPSEG");
    check(a && s, "RTPA and RTPSEG are there before the new start");
    if (!a || !s) goto done;
    const MonRtLine initial = a->initial;
    const unsigned address = a->address, start = a->start_address, number = s->number, ring = s->ring;
    const unsigned address_b = mon_rt_find("RTPB") ? mon_rt_find("RTPB")->address : 0u;
    snprintf(path, sizeof path, "%s/SINTRANX/" MON_RT_STORE_FILE, root);
    check(stat(path, &st) == 0, "the loader's work is written under the root's SINTRANX folder");

    /* RT gave it an actual line and the run state; a new start keeps none of that */
    mon_rt_find("RTPA")->actual = initial;
    mon_rt_find("RTPA")->started = 1;
    mon_rt_find("RTPA")->cpu_units = 5u;
    mon_rt_find("RTPA")->regs[0] = 1u;

    mon_rt_forget();   /* a new start: the table is read again from the root */
    a = mon_rt_find("RTPA");
    s = mon_rt_segment_named("RTPSEG");
    check(a != NULL, "RTPA is there after the new start");
    check(mon_rt_find("RTPB") && mon_rt_find("RTPB")->address == address_b, "RTPB (declared only) is there, same address");
    check(s != NULL, "RTPSEG is there after the new start");
    if (!a || !s) goto done;
    check(a->address == address, "RTPA keeps its RT description address");
    check(memcmp(&a->initial, &initial, sizeof initial) == 0, "RTPA keeps its INITIAL line");
    check(a->start_address == start, "RTPA keeps its start address");
    check(a->actual.segment1 == 0u && a->actual.segment2 == 0u && a->actual.npit == 0u && a->actual.apit == 0u &&
              a->actual.ring == 0u && a->actual.priority == 0u,
          "RTPA's ACTUAL line is 0B 0B 0B 0B 0 0B after the new start (RTP4)");
    check(a->state == MON_RT_PASSIVE && !a->started && !a->running && a->cpu_units == 0u && a->regs[0] == 0u,
          "RTPA is PASSIVE, never started, CPU time 0, registers 0 after the new start (RTP4)");
    check(s->number == number && s->ring == ring && s->brf_count == 1u && strcmp(s->brf[0], "T2") == 0,
          "RTPSEG keeps its number, ring and BRF list");
    check(s->image.words && s->image.loaded && s->image.words[0] == 7u, "RTPSEG keeps its words");
    check(mon_rt_find("RTPA")->initial.segment1 == number, "SEGMENT ONE is still RTPSEG");

done:
    mon_rt_forget();
    mon_config_set_sintran_root(old_root);
    mon_segments_forget();
    mon_rt_forget();
    snprintf(path, sizeof path, "rm -rf '%s'", root);
    if (system(path) != 0) printf("could not remove %s\n", root);
}

/* The segment file's pages are given first-fit from page 0 (lane 2, lane B 2026-12-22, WSL ~/laneB-keep/qsegfil,
 * RT-LOADER DUMP-SEGFILE-BITMAP before and after): a 2-page segment got 17763B, a 3-page one 17765B after it; after
 * CLEAR-SEGMENT of the 2-page one its pages were free again, and a 1-page segment then went into the lowest free
 * run long enough for it (the one free page at 77B), not into the freed 17763B. Here on sintranx's own count from 0
 * (Ronny, 2026-12-18, question 11). */
static void segfile_first_fit(void) {
    MonRtTable* t = &mon_system()->rt;
    mon_rt_forget();
    t->segment_count = 3;
    memset(t->segments, 0, 3u * sizeof t->segments[0]);
    t->segments[0].number = 0135u; t->segments[0].mass = 0u;  t->segments[0].mass_set = 1;
    t->segments[0].image.loaded = 1; t->segments[0].image.high = 03777u;        /* pages 0-1 */
    t->segments[1].number = 0136u; t->segments[1].mass = 3u;  t->segments[1].mass_set = 1;
    t->segments[1].image.loaded = 1; t->segments[1].image.high = 05777u;        /* pages 3-5 */
    t->segments[2].number = 0137u; t->segments[2].mass = 0u;  t->segments[2].mass_set = 0;  /* no page yet */
    check(mon_rt_segfile_first_fit(1u) == 2u, "segment file first-fit: 1 page goes into the hole at page 2");
    check(mon_rt_segfile_first_fit(2u) == 6u, "segment file first-fit: 2 pages do not fit the hole, go after page 5");
    t->segments[0].mass_set = 0;                                                /* as CLEAR-SEGMENT lets it go */
    check(mon_rt_segfile_first_fit(3u) == 0u, "segment file first-fit: the freed pages 0-2 take 3 pages");
    check(mon_rt_segfile_first_fit(4u) == 6u, "segment file first-fit: 4 pages go after the last used page");
    t->segment_count = 0;
    mon_rt_forget();
}

/* SET-SEGMENT-FILE 0 (lane 2, MON lane low's boot 244, BACKUP-SYSTEM I05's mode file (SYSTEM)BACKUP-LOAD-I:MODE, its
 * output in WSL ~/mlow-keep/b244-extract/BACKUP-LOAD-I.OUT): "*set-seg-file 0" CR LF, then the prompt "*" and
 * nothing else; NEW-SEGMENT,DMASEG,2,,,,, after it answered "NEW SEGMENT NO:   131". Segment file 0 is the one the
 * loader uses here. Other numbers stop by name (1 was silent on lane 2 only after DEFINE-SEGMENT-FILE made it; no
 * file 1 is kept here). */
static void segfile_set_0(void) {
    char why[300];
    printf("== SET-SEGMENT-FILE 0 (lane 2, boot 244) ==\n");
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for SET-SEGMENT-FILE");
    n = 0;
    out[0] = '\0';
    type("set-seg-file 0", MON_RT_LOADER_MORE, "*");
    type("SET-SEGMENT-FILE 0", MON_RT_LOADER_MORE, "*");
    type("SET-SEGMENT-FILE 1", MON_RT_LOADER_STOP, NULL);
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("SET-SEGMENT-FILE 0,5", MON_RT_LOADER_STOP, NULL);
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("SET-SEGMENT-FILE", MON_RT_LOADER_STOP, NULL);
}

/* DUMP-SEGFILE-BITMAP n,TERMINAL for segment files 3 and 4: lane 2, MON lane low's boot 2 (nd-lang
 * tools/image/lane2-commands/MLB2.cmds, as SYSTEM, a fresh log-in with 100B open; session log in WSL
 * ~/mlow-b2/run): 3 gave CR LF CR LF "SEGMENT FILE NO.   3 NOT DEFINED" CR LF CR LF and the prompt (that pack has
 * segment files 0, 1 and 2, as the NOTIS lane's run nrg3 listed them); 4 gave CR LF "PARAMETER NO.  1 IS ILLEGAL"
 * CR LF and the prompt. sintranx has no segment file 3 either. Files 0 to 2 and the other forms stay stops by name
 * (BUGS.md M220, plan-page question 70). */
static void segfile_bitmap_3_4(void) {
    char why[300];
    printf("== DUMP-SEGFILE-BITMAP 3 and 4 (lane 2, boot 2) ==\n");
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins for DUMP-SEGFILE-BITMAP");
    n = 0;
    out[0] = '\0';
    type("DUMP-SEGFILE-BITMAP 3,TERMINAL", MON_RT_LOADER_MORE, NL NL "SEGMENT FILE NO.   3 NOT DEFINED" NL NL "*");
    type("DUMP-SEGFILE-BITMAP 4,TERMINAL", MON_RT_LOADER_MORE, NL "PARAMETER NO.  1 IS ILLEGAL" NL "*");
    type("DUMP-SEGFILE-BITMAP 0,TERMINAL", MON_RT_LOADER_STOP, NULL);
    check(mon_rt_loader_begin(why, sizeof why) == 0, "RT-LOADER begins again");
    n = 0;
    out[0] = '\0';
    type("DUMP-SEGFILE-BITMAP 3", MON_RT_LOADER_STOP, NULL);
}

int main(void) {
    /* An empty root of the tests' own: the loader writes its work to the root after each line
     * (kept_between_starts), and a root that does not exist stops the line by name. */
    char root[] = "/tmp/ndmon-rtl-main-XXXXXX", rm[64];
    if (!mkdtemp(root)) {
        printf("rt_loader: no test root\n");
        return 1;
    }
    mon_init();   /* the console session is the one served */
    snprintf(mon_system()->sintran_root, sizeof mon_system()->sintran_root, "%s", root);
    mon_segments_forget();
    mon_rt_forget();
    mon_file_table_set_console(&io);
    run4();
    at_prompt();
    unmeasured();
    load_dialogue();
    rt_commands();
    rt_host();
    time_queue();
    time_queue_holds();
    rt_from_program();
    rt_two_segments();
    rt_one_segment_two_banks();
    names_rtl5();
    cosmos_modes();
    small_letters();
    unfix();
    page_table_two();
    kept_between_starts();
    segfile_first_fit();
    segfile_set_0();
    segfile_bitmap_3_4();
    mon_file_table_set_console(NULL);
    snprintf(rm, sizeof rm, "rm -rf '%s'", root);
    if (system(rm) != 0) printf("could not remove %s\n", root);
    printf("rt_loader: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
