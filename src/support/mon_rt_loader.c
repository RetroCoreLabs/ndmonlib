/*
 * mon_rt_loader.c - the RT LOADER dialogue (mon_rt_loader.h): the commands, their questions and
 * their texts as measured on lane 2. The records are mon_rt.h's. Every form that was not measured
 * stops by name.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_rt_loader.h"
#include "mon_file_table.h"
#include "mon_mode.h"   /* mon_mode_running: a LOAD error inside a job ends the loader */
#include "mon_rt.h"
#include "mon_rt_brf.h"
#include "mon_session.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The commands of the RT LOADER: the headings of its command chapter (ND-60.051.8, "COMMANDS",
 * ALLOCATE-AREA to YES). A word that is none of them: NO SUCH COMMAND (measured for
 * LIST-RT-DESCRIPTION and XYZ-NOCOMMAND). */
static const char* const commands[] = {
    "ALLOCATE-AREA",
    "BINARY-DUMP",
    "CHANGE-LOCATION",
    "CHANGE-RT-DESCRIPTION",
    "CLEAR-SEGMENT",
    "COMPARE",
    "DECLARE-PROGRAM",
    "DEFINE-COMMON-BLOCK-ADDRESS",
    "DEFINE-PROGRAM",
    "DEFINE-SEGMENT-NAME",
    "DEFINE-SYMBOL",
    "DELETE-COMMON-LABEL",
    "DELETE-NON-REENTRANT",
    "DELETE-PROGRAM",
    "DELETE-RTFIL-SYMBOL",
    "DELETE-SEGMENT-NAME",
    "DELETE-SYMBOL",
    "DUMP-SEGFILE-BITMAP",
    "END-LOAD",
    "EXIT-LOADER",
    "FIX-SYMBOLS",
    "HELP",
    "IGNORE-MAIN",
    "IMAGE-LOAD",
    "LIST-AFTER-INCREASING-ADDRESSES",
    "LIST-FREE-RT-DESCRIPTIONS",
    "LIST-FREE-SEGMENTS",
    "LIST-IN-ALPHABETICAL-ORDER",
    "LIST-REFERENCES-ADDRESS",
    "LIST-SEGMENT-NAMES",
    "LOAD",
    "NEW-BACKGROUND-SEGMENT",
    "NEW-SEGMENT",
    "NREENTRANT-LOAD",
    "OCTAL-DUMP",
    "PARTIAL-CLEAR-RTFIL",
    "PARTIAL-CLEAR-TABLE",
    "PRESET-COMMON-ADDRESS",
    "READ-BINARY",
    "READ-PROGFILE",
    "REENTRANT-LOAD",
    "REFER-SYMBOL",
    "RELEASE-SEGMENT",
    "RENAME-SYMBOL",
    "REORGANIZE-SEGMENT-FILE",
    "RESET-LOADER",
    "RESET-NEW-PAGE",
    "RESET-PROTECT-FLAG",
    "SEARCH-FOR-RTFIL-SYMBOL",
    "SET-DATA-LOAD-ADDRESS",
    "SET-DATA-SEGMENT",
    "SET-ENTRY-ADDRESS-DISPLACEMENT",
    "SET-IO-BUFFERS",
    "SET-LOAD-ADDRESS",
    "SET-NEW-PAGE",
    "SET-PAGE-TABLE",
    "SET-PROTECT-FLAG",
    "SET-RTCOMMON",
    "SET-SEGMENT-COMMON",
    "SET-SEGMENT-FILE",
    "TABLE-DUMP",
    "TERMINATE-LOAD-AND-LIST",
    "UNFIX-SYMBOLS",
    "WHAT-IS",
    "WRITE-COMMON-LABELS",
    "WRITE-LOAD-ADDRESS",
    "WRITE-NON-REENTRANT",
    "WRITE-PROGRAMS",
    "WRITE-REFERENCES",
    "WRITE-RTFIL",
    "WRITE-SEGMENTS",
    "WRITE-SYMBOLS",
    "WRITE-TABLE",
    "X-LOAD",
    "YES",
};
#define NCOMMANDS (sizeof commands / sizeof commands[0])

/* The questions of CHANGE-RT-DESCRIPTION, in the order asked (run 1, run 4). */
static const char* const change_prompts[8] = {
    "RT-PROGRAM: ", "PRIORITY: ", "SEGMENT ONE: ", "SEGMENT TWO: ",
    "START ADDRESS: ", "RING: ", "INITIAL PAGE TABLE: ", "ALTERNATIVE PAGE TABLE: ",
};

enum {
    Q_NONE = 0,
    Q_DECLARE_ADDRESS,
    Q_CHANGE,
    Q_WRITE_PROGRAMS_OUTPUT,
    Q_WRITE_REFERENCES_OUTPUT,
    Q_CLEAR_DELETE,      /* CLEAR-SEGMENT: DELETING THIS RT-PROGRAM(S)? */
    Q_CHANGING_EXISTING, /* READ-BINARY onto a segment built before: CHANGING EXISTING SEGMENT? */
    Q_CLEAR_REENTRANT    /* CLEAR-SEGMENT of a reentrant subsystem's segment: CLEARING "REENTRANT-SUBSYSTEM" SEGMENT? */
};

#define FIELD_MAX 64
#define LOAD_SEGMENTS_MAX 8
/* The most parameters a line is cut into here: COS-XFTRA-E02's NEW-SEGMENT has 17, all after the
 * second empty. */
#define FIELDS_MAX 24
/* The longest segment or RT program name the loader was seen to take (COSPOOL, 7 characters).
 * CLEAR-SEGMENT NOSUCHSG and DELETE-PROGRAM NOSUCHRT, 8 characters each, answered ILLEGAL PARAMETER
 * TYPE on lane 2 where the 7-character names not there answered SEGMENT NAME NOT DEFINED and NO
 * SUCH RT-PROGRAM NAME; that the length is the reason is not known, so a longer name stops. */
#define NAME_MAX_SEEN 7

typedef struct MonRtLoader {
    int question;
    int change_asked;                     /* Q_CHANGE: how many answers are in */
    char fields[8][FIELD_MAX];            /* Q_CHANGE: the answers; Q_DECLARE_ADDRESS: [0] the name */
    unsigned pending_segment;             /* Q_CLEAR_DELETE, Q_CHANGING_EXISTING: the segment */
    char pending_path[1024];              /* Q_CHANGING_EXISTING: the host path of the BPUN */
    char pending_file[FIELD_MAX];         /* Q_CHANGING_EXISTING: the file name as typed */
    bool load_open;                       /* a load operation is open (NEW-SEGMENT ... END-LOAD) */
    unsigned load_segments[LOAD_SEGMENTS_MAX];
    size_t load_count;
    size_t new_segment_count;
    MonRtLink* link;                      /* the linking table of the open load operation */
    unsigned page_table;                  /* SET-PAGE-TABLE: the page table of the segments made next,
                                           * 1 or 2; 0 counts as 1. END-LOAD and RESET-LOADER set it
                                           * back to 1 (ND-60.051.8 SET-PAGE-TABLE) */
} MonRtLoader;

static MonRtLoader** slot(void) {
    return &mon_session()->rt_loader;
}

static void out_text(const char* s) {
    ConsoleIO* con = mon_file_table_get_console();
    if (!con || !con->write_char) return;
    for (; *s; s++) con->write_char(con->context, (unsigned char)*s);
}

static void prompt(void) {
    out_text("*");
}

/* A refusal as the loader framed it: CR LF, the text, CR LF, then the prompt. */
static MonRtLoaderNext refuse(const char* text) {
    out_text("\r\n");
    out_text(text);
    out_text("\r\n");
    prompt();
    return MON_RT_LOADER_MORE;
}

static void end_loader(void) {
    if (*slot()) mon_rt_link_free((*slot())->link);
    free(*slot());
    *slot() = NULL;
}

static MonRtLoaderNext stop(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "RT-LOADER: %s (not measured)", text);
    end_loader();
    return MON_RT_LOADER_STOP;
}

int mon_rt_loader_running(void) {
    return mon_session() && *slot() != NULL;
}

int mon_rt_loader_begin(char* why, size_t why_max) {
    MonRtLoader* l = calloc(1, sizeof *l);
    if (!l) {
        if (why && why_max) snprintf(why, why_max, "RT-LOADER: no memory");
        return -1;
    }
    free(*slot());
    *slot() = l;
    out_text("\r\n\r\nREAL TIME LOADER,  SINTRAN III VSX - L\r\n\r\n");
    prompt();
    return 0;
}

void mon_rt_loader_session_gone(struct MonSession* s) {
    if (!s) return;
    if (s->rt_loader) mon_rt_link_free(s->rt_loader->link);
    free(s->rt_loader);
    s->rt_loader = NULL;
}

/* ---- the line cut into the command word and its parameters ---- */

/* Splits `text` into at most `max` fields; returns the count (fields past `max` are counted, not
 * kept). A comma ends a field, and so do spaces: lane 2 took "FSART 40 FSASG 0 0,,,," as FSART, 40,
 * FSASG, 0, 0 and four empty ones, and "READ-BINARY (COSMOS-BASIC)COS-FSART-E02 FSASG,,," with FSASG
 * as the segment (nd-lang docs/measurements/rt-loader-cosmos-modes-lane2-2026-12-09.md). Spaces next
 * to a comma are taken as part of that comma (no such line was measured). Text after the command
 * word starts after one separator, a space or a comma. */
static int cut(const char* text, char fields[][FIELD_MAX], int max) {
    int count = 0;
    const char* p = text;
    while (*p == ' ') p++;
    if (*p == '\0') return 0;
    for (;;) {
        const char* s = p;
        while (*p && *p != ',' && *p != ' ') p++;
        size_t len = (size_t)(p - s);
        if (count < max) {
            if (len >= FIELD_MAX) len = FIELD_MAX - 1u;
            memcpy(fields[count], s, len);
            fields[count][len] = '\0';
        }
        count++;
        const char* q = p;
        while (*q == ' ') q++;
        if (*q == ',') {
            p = q + 1;
            while (*p == ' ') p++;
        } else if (*q == '\0') {
            break;
        } else {
            p = q;   /* spaces alone end the field */
        }
    }
    return count;
}

/* 1 when fields [from, count) are all empty (count may be past max: those were not kept and are
 * taken as not empty unless count <= max). */
static bool rest_empty(char fields[][FIELD_MAX], int from, int count, int max) {
    if (count > max) return false;
    for (int i = from; i < count; i++)
        if (fields[i][0]) return false;
    return true;
}

/* A segment or RT program name as the COSMOS MODE files give them: a letter, then letters, digits
 * or hyphens, at most NAME_MAX_SEEN characters. */
static bool name_text(const char* s) {
    size_t len = strlen(s);
    if (len == 0u || len > NAME_MAX_SEEN || s[0] < 'A' || s[0] > 'Z') return false;
    for (size_t i = 1; i < len; i++)
        if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return false;
    return true;
}

/* An octal number of digits 0-7: 1 and *v. A number with an 8 or 9: 2. Anything else: 0. */
static int number(const char* s, unsigned* v) {
    unsigned x = 0;
    bool high = false;
    if (!*s) return 0;
    for (const char* p = s; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        if (*p > '7') high = true;
        x = x * 8u + (unsigned)(*p - '0');
        if (x > 0177777u) return 0;
    }
    if (high) return 2;
    *v = x;
    return 1;
}

/* A segment field: an octal number, or the text a NEW-SEGMENT with an 8 or 9 in its number was given
 * (run RTL3: NEW-SEGMENT 2529,2,,, made segment 132B, and 2529 then stood for it in LOAD and at
 * SEGMENT ONE; RELEASE-SEGMENT 2529 before that: SEGMENT NAME NOT DEFINED), or a name a NEW-SEGMENT
 * was given (NEW-SEGMENT COSPOOL,2,DM,,,,,,, then READ-BINARY ...,COSPOOL and CHANGE-RT-DESCRIPTION
 * COSPO,,COSPOOL on lane 2). 1: *seg is the number; 2: the text names the segment *seg; 3: a number
 * with an 8 or 9 that names none; 4: a name (name_text) no segment has; 0: anything else. */
static int segment_field(const char* s_typed, unsigned* seg) {
    /* A name in small letters is the segment of that name in capitals: lane 2 (nd-lang runs UE1 and UE2,
     * docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md) took "change-rt-descr uexps 101 ueseg,,0,,2,,," for
     * UESEG, and "clear-segment ueseg" listed UESEG's RT program as CLEAR-SEGMENT UESEG did. */
    char s[FIELD_MAX];
    size_t k = 0;
    for (; s_typed[k] && k + 1u < sizeof s; k++) s[k] = (char)toupper((unsigned char)s_typed[k]);
    s[k] = '\0';
    int kind = number(s, seg);
    if (kind == 0 && name_text(s)) kind = 2;
    if (kind != 2) return kind;
    const MonRtTable* t = &mon_system()->rt;
    for (size_t i = 0; i < t->segment_count; i++) {
        if (strcmp(t->segments[i].name, s) == 0) {
            *seg = t->segments[i].number;
            return 2;
        }
    }
    /* A name in small letters that no loader segment has keeps the answer it had before (0: not a name),
     * so the callers' measured forms for such names do not change. */
    if (strcmp(s, s_typed) != 0) return 0;
    return (s[0] >= '0' && s[0] <= '9') ? 3 : 4;
}

/* The segment's UPPER ADDR. as WRITE-SEGMENT prints it: the last loaded word to the end of its page; with
 * READ-PROGFILE's second bank, 200000B plus that bank's last word to its page's end. Lane 2:
 * TCPPS (one bank to 111602B) 111777B; COSPOOL 43777B; UE-PSERVER-C03 (Bank 1 to 153430B, Bank 2 to 76762B) with
 * page table 1 277777B and after SET-PAGE-TABLE 2 353777B (nd-lang test-content-lane2-2026-12-17.md section 9,
 * rt-loader-ueseg-lane2-2026-12-18.md run UE1). */
static unsigned segment_upper(const MonRtSegment* s) {
    if (s->upper.loaded) return 0200000u + (s->upper.high | 01777u);
    return s->image.high | 01777u;
}

/* Pages a segment takes in the segment file: its words from 0 to its upper address, 1K words a page (lane 2: 0 to
 * 3777B 2 pages, 0 to 5777B 3 pages; lane B qsegfil). */
static unsigned segment_pages(const MonRtSegment* s) {
    return (segment_upper(s) >> 10) + 1u;
}

/* First-fit from page 0 over the pages the segments hold (mon_rt.h). The bitmap SINTRAN keeps for this is not
 * kept: it is the same set of pages, made again here from the segments; where SINTRAN stores it on the pack was
 * not found (lane B qsegfil). The segment file's own size (10000 pages on the L pack) is not a limit here, as
 * sintranx's file is its own. */
unsigned mon_rt_segfile_first_fit(unsigned pages) {
    const MonRtTable* t = &mon_system()->rt;
    unsigned at = 0u;
    bool moved = true;
    while (moved) {
        moved = false;
        for (size_t i = 0; i < t->segment_count; i++) {
            const MonRtSegment* s = &t->segments[i];
            if (!s->mass_set) continue;
            const unsigned end = s->mass + segment_pages(s);
            if (s->mass < at + pages && at < end) {
                at = end;
                moved = true;
            }
        }
    }
    return at;
}

/* A loader segment nothing was loaded on (by LOAD, READ-BINARY or READ-PROGFILE). */
static bool empty_segment(unsigned n) {
    const MonRtSegment* s = mon_rt_segment(n);
    return s && !s->image.loaded;
}

/* ---- the commands ---- */

static MonRtLoaderNext new_segment(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    unsigned seg = 0, ring = 0, got;
    char msg[64];
    /* A third NEW-SEGMENT in one load operation (run 4: "NEW-SEGMENT,2,,,", after two): THIS COMMAND
     * IS NOT ALLOWED NOW. Whether the comma after the name made 2 its segment or its ring, the
     * answer came before either mattered; that it is the count that refuses is read from this one
     * case (BUGS.md M72). */
    if (l->new_segment_count >= 2u) return refuse("THIS COMMAND IS NOT ALLOWED NOW");
    /* Measured forms: five parameters (run 4), and more when those after the fifth are empty
     * (COS-COSP-VSX-E02 "COSPOOL,2,DM,,,,,,,", COS-XFTRA-E02 "XFTRAD,2,,,,,,,,,,,,,,,"); segment
     * type DM (WRITE-SEGMENTS then showed DEMAND); an empty ring is ring 0 (COS-FSART-E02
     * "FSASG,,DM,,,,," and WRITE-SEGMENTS FSASG showed RING 0, as ND-60.051.8 NEW-SEGMENT says). */
    /* Protection bits RF and WP/NP given as NP were measured (nd-lang test-content-lane2-2026-12-17.md
     * section 4, NEW-BACKGROUND-SEGMENT QQA to QQD): RF took the write permit away (SEG. PROT RF, no WPM);
     * NP showed no change from an empty field, and NP is the default (ND-60.051.8 NEW-SEGMENT: the
     * "written-in-page" bit not set). Other protection bits and WP were not measured. */
    if (count < 5 || (f[3][0] && strcmp(f[3], "RF") != 0) || (f[4][0] && strcmp(f[4], "NP") != 0) ||
        !rest_empty(f, 5, count, FIELDS_MAX))
        return stop(why, why_max, "NEW-SEGMENT with protection bits other than RF, with WP, or fewer than five parameters");
    if (f[2][0] && strcmp(f[2], "DM") != 0) return stop(why, why_max, "NEW-SEGMENT with a segment type other than DM");
    if (f[1][0] && number(f[1], &ring) != 1) return stop(why, why_max, "NEW-SEGMENT with a ring that is no octal number");
    if (f[0][0] == '\0') return stop(why, why_max, "NEW-SEGMENT with no segment number");
    if (l->load_count >= LOAD_SEGMENTS_MAX) return stop(why, why_max, "too many segments in one load operation");
    /* A name in small letters is taken in capitals: lane 2 made "new-segment ueseg,,DM,,," segment 132 and
     * WRITE-SEGMENT showed UESEG (nd-lang test-content-lane2-2026-12-17.md section 6, UE-LOAD-NO's line). */
    for (char* c = f[0]; *c; c++)
        if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
    int kind = number(f[0], &seg);
    if (kind == 0 && name_text(f[0])) kind = 3;   /* a name: COSPOOL, FSASG, XFTRAD */
    if (kind == 0) return stop(why, why_max, "NEW-SEGMENT with a segment that is no number and no name");
    if (kind == 1 && mon_rt_segment(seg)) return stop(why, why_max, "NEW-SEGMENT of a number the loader has already");
    if (kind != 1) {
        unsigned other;
        /* Lane 2, run UE2: NEW-SEGMENT UESEG,,DM,,, and new-segment ueseg,,DM,,, with UESEG there gave CR LF
         * "PARAMETER NO.  1 IS ILLEGAL" CR LF and the prompt. */
        if (segment_field(f[0], &other) == 2) return refuse("PARAMETER NO.  1 IS ILLEGAL");
    }
    if (mon_rt_segment_new(kind == 1 ? seg : 0u, ring, &got, why, why_max) != 0) {
        end_loader();
        return MON_RT_LOADER_STOP;
    }
    l->load_open = true;
    l->load_segments[l->load_count++] = got;
    l->new_segment_count++;
    mon_rt_segment(got)->demand = f[2][0] != '\0';
    mon_rt_segment(got)->read_fetch_only = strcmp(f[3], "RF") == 0;
    mon_rt_segment(got)->pit = l->page_table ? l->page_table : 1u;
    if (kind != 1) {
        snprintf(mon_rt_segment(got)->name, sizeof mon_rt_segment(got)->name, "%.*s", MON_RT_NAME_MAX, f[0]);
        snprintf(msg, sizeof msg, "NEW SEGMENT NO:%6o\r\n", got);
        out_text(msg);
    }
    prompt();
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext declare_done(const char* name, const char* address, char* why, size_t why_max) {
    if (address[0]) return stop(why, why_max, "DECLARE-PROGRAM with an RT description address");
    if (mon_rt_find(name)) return stop(why, why_max, "DECLARE-PROGRAM of a name declared already");
    if (mon_rt_declare(name, NULL, why, why_max) != 0) {
        end_loader();
        return MON_RT_LOADER_STOP;
    }
    prompt();
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext declare_program(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    /* "FSART,,," (COS-FSART-E02) and "XFTRAD,," (COS-XFTRA-E02): the parameters after the address
     * empty, answered with the prompt on lane 2. */
    if (count == 0 || !f[0][0] || !rest_empty(f, 2, count, FIELDS_MAX))
        return stop(why, why_max, "DECLARE-PROGRAM with no name or a third parameter that is not empty");
    /* A name in small letters is kept in capitals: lane 2 (nd-lang run UE2,
     * docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md) declared "uexps" and CLEAR-SEGMENT then listed UEXPS. */
    for (char* c = f[0]; *c; c++) *c = (char)toupper((unsigned char)*c);
    if (count >= 2) return declare_done(f[0], f[1], why, why_max);
    snprintf(l->fields[0], FIELD_MAX, "%s", f[0]);
    l->question = Q_DECLARE_ADDRESS;
    out_text("RT-DESCRIPTION ADDRESS: ");
    return MON_RT_LOADER_MORE;
}

/* CHANGE-RT-DESCRIPTION with all eight answers in. Measured: SEGMENT ONE a segment nothing was
 * loaded on gives PARAMETER NO.  3 IS ILLEGAL (run 4, inside the load operation and after it).
 * The rest (run 1 and run 3), for a program just declared: PRIORITY octal; RING blank 2; INITIAL
 * PAGE TABLE blank 1B; ALTERNATIVE PAGE TABLE blank 1B; START ADDRESS blank 0B.
 * For a program CHANGE-RT-DESCRIPTION has set before, a blank keeps the old value (ND-60.051.8
 * CHANGE-RT-DESCRIPTION: "The default values of the parameters are their old values"); lane 2 took
 * COS-COSP-VSX-E02's "COSPO,,0,,,,,,," and "COSPO,,COSPOOL,,,,,,,," with the prompt, and LIST-RT-
 * DESCRIPTION COSPO then showed its priority 54B kept. Segment one, segment two or start address 0
 * is the value 0 ("FSART 40 FSASG 0 0", "XFTRAD 30 XFTRAD,,0"; 0 as no segment two is the
 * manual's DEFINE-PROGRAM example). A program never set (NPIT still 0) with a blank priority or
 * segment one was not measured and stops. */
static MonRtLoaderNext change_done(MonRtLoader* l, char* why, size_t why_max) {
    char (*f)[FIELD_MAX] = l->fields;
    unsigned seg1 = 0, seg2 = 0, start = 0, prio = 0, ring = 2, npit = 1;
    MonRtProgram* p;
    l->question = Q_NONE;
    const int seg_kind = f[2][0] ? segment_field(f[2], &seg1) : -1;
    if ((seg_kind == 1 || seg_kind == 2) && empty_segment(seg1)) return refuse("PARAMETER NO.  3 IS ILLEGAL");
    /* The program's name in small letters finds it in capitals (lane 2, run UE2: change-rt-descr uexps ...). */
    for (char* c = f[0]; *c; c++) *c = (char)toupper((unsigned char)*c);
    p = mon_rt_find(f[0]);
    if (!p) return stop(why, why_max, "CHANGE-RT-DESCRIPTION of an RT program that is not there (NO SUCH RT-PROGRAM NAME, its framing not kept)");
    if (l->load_open) return stop(why, why_max, "CHANGE-RT-DESCRIPTION inside a load operation (THIS COMMAND IS NOT ALLOWED NOW, its framing not kept)");
    const bool fresh = p->initial.npit == 0u;
    if (fresh && (!f[1][0] || !f[2][0]))
        return stop(why, why_max, "CHANGE-RT-DESCRIPTION of a program never set, with a blank priority or segment one");
    if (f[1][0] && number(f[1], &prio) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a priority that is no octal number");
    if (seg_kind != -1 && !(seg_kind == 1 && seg1 == 0u) && ((seg_kind != 1 && seg_kind != 2) || !mon_rt_segment(seg1)))
        return stop(why, why_max, "CHANGE-RT-DESCRIPTION with segment one not 0 and not a loader segment");
    /* Segment two a loader segment with words on it and ALTERNATIVE PAGE TABLE 1: (NOTIS)DS-LOAD-SW-D04:MODE's
     * "CHANGE-RT-DESCRIPTION DSDS,40,DSDSSEG,DSDDSEG,0,1,2,1" was answered with the prompt on lane 2 and
     * LIST-RT-DESCRIPTION DSDS then showed INITIAL 132B 133B, NPIT 2B, APIT 1B, RING 1, PRIORITY 40B (nd-lang
     * test-content-lane2-2026-12-17.md section 4). Starting such a program is not built (RT stops by name,
     * mon_command_line.c). Another alternative page table was not measured. */
    int seg2_set = 0;
    if (f[3][0]) {
        const int k2 = segment_field(f[3], &seg2);
        if (k2 == 1 && seg2 == 0u) seg2_set = 1;
        else if ((k2 == 1 || k2 == 2) && mon_rt_segment(seg2) && !empty_segment(seg2)) seg2_set = 1;
        if (!seg2_set) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a segment two not 0 and not a loader segment with words");
    }
    if (f[4][0] && number(f[4], &start) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a start address that is no octal number");
    /* The alternative page table: 1, and 2 from ID-LOAD-SW-B06:MODE's "CHANGE-RT-DESCRIPTION IDMS,45,IDMS1SG,,0,0,1,2,,,,,"
     * (lane 2, nd-lang tools/image/lane2-commands/M2IDL.cmds, 2026-12-22: the prompt, then LIST-RT-DESCRIPTION IDMS
     * showed INITIAL NPIT 1B APIT 2B). Other values were not measured. */
    if (f[7][0] && strcmp(f[7], "1") != 0 && strcmp(f[7], "2") != 0)
        return stop(why, why_max,
                    "CHANGE-RT-DESCRIPTION with an alternative page table other than 1 or 2");
    if (f[5][0] && number(f[5], &ring) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a ring that is no octal number");
    /* A blank ring for a program never set takes segment one's ring. Read from two lane-2 cases: runs 1 and 3
     * (segments made with ring 2) gave RING 2; run UE1 (nd-lang docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md:
     * NEW-SEGMENT UESEG,,DM,,, ring 0, then CHANGE-RT-DESCR UEXPS 101 UESEG,,0,,2,,,) gave RING 0. */
    if (!f[5][0] && fresh && f[2][0]) {
        const MonRtSegment* s1 = (seg_kind == 1 || seg_kind == 2) ? mon_rt_segment(seg1) : NULL;
        if (s1) ring = s1->ring;
    }
    if (f[6][0] && number(f[6], &npit) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with an initial page table that is no octal number");
    if (f[1][0]) {
        p->initial.priority = prio;
        p->actual.priority = prio;
    }
    if (f[2][0]) p->initial.segment1 = seg1;
    if (f[3][0] || fresh) p->initial.segment2 = seg2;
    if (f[4][0]) p->start_address = start;
    if (f[5][0] || fresh) p->initial.ring = ring;
    if (f[6][0] || fresh) p->initial.npit = npit;
    if (fresh || f[7][0])
        p->initial.apit = (f[7][0] == '2') ? 2u : 1u;
    prompt();
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext change_rt(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    /* Eight parameters, or more with those after the eighth empty (COS-FSART-E02 has nine,
     * COS-COSP-VSX-E02 ten and eleven, COS-XFTRA-E02 ten; all answered with the prompt). */
    if (count >= 8) {
        if (!rest_empty(f, 8, count, FIELDS_MAX))
            return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a ninth parameter that is not empty");
        for (int i = 0; i < 8; i++) memcpy(l->fields[i], f[i], FIELD_MAX);
        l->change_asked = 8;
        return change_done(l, why, why_max);
    }
    if (count != 0) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with some of its eight parameters on the line");
    l->question = Q_CHANGE;
    l->change_asked = 0;
    out_text(change_prompts[0]);
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext release_segment(const char* params, char* why, size_t why_max) {
    unsigned seg = 0;
    const int kind = segment_field(params, &seg);
    if (kind == 3) return refuse("SEGMENT NAME NOT DEFINED");   /* run RTL3, RELEASE-SEGMENT 2529 */
    if (kind == 2) return stop(why, why_max, "RELEASE-SEGMENT of a segment by the text it was made with");
    if (kind != 1) return stop(why, why_max, "RELEASE-SEGMENT with no octal number");
    if (!mon_rt_segment(seg)) return refuse("SEGMENT NOT USED");
    return stop(why, why_max, "RELEASE-SEGMENT of a segment in use");
}

/* Closes the open load operation as END-LOAD does: each segment with words gets its first page in the segment file in
 * load order, first-fit from page 0 (mon_rt_segfile_first_fit; MonRtSegment.mass, sintranx's own count, Ronny
 * 2026-12-18), and the load's segments and links are let go. mass_next keeps the end of the highest page given.
 * The page table is left as it is (END-LOAD itself sets it back to 1). */
static void finish_load(MonRtLoader *l)
{
    for (size_t i = 0; i < l->load_count; i++)
    {
        MonRtSegment *s = mon_rt_segment(l->load_segments[i]);
        if (!s || !s->image.loaded || s->mass_set)
            continue;
        MonRtTable *t = &mon_system()->rt;
        s->mass = mon_rt_segfile_first_fit(segment_pages(s));
        s->mass_set = 1;
        if (s->mass + segment_pages(s) > t->mass_next) t->mass_next = s->mass + segment_pages(s);
    }
    l->load_open = false;
    l->load_count = 0;
    l->new_segment_count = 0;
    mon_rt_link_free(l->link);
    l->link = NULL;
}

static MonRtLoaderNext end_load(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    if (params[0]) return stop(why, why_max, "END-LOAD with parameters");
    if (!l->load_open) {
        /* COS-FSART-E02's second END-LOAD, after DECLARE-PROGRAM and CHANGE-RT-DESCRIPTION: only the
         * prompt on lane 2. */
        prompt();
        return MON_RT_LOADER_MORE;
    }
    /* Run RTL2 ended with nothing undefined; what END-LOAD says and leaves in the reference words
     * otherwise is not measured (BUGS.md M73). */
    if (mon_rt_link_undefined_count(l->link) != 0u) return stop(why, why_max, "END-LOAD with undefined symbols");
    for (size_t i = 0; i < l->load_count; i++) {
        if (empty_segment(l->load_segments[i])) out_text("\r\nWARNING;  ALLOCATING AN EMPTY SEGMENT!\r\n");
    }
    /* END-LOAD moves the segments to the segment file (ND-60.051.8 END-LOAD) */
    finish_load(l);
    l->page_table = 1u;   /* END-LOAD sets the page table back to 1 (ND-60.051.8 SET-PAGE-TABLE) */
    prompt();
    return MON_RT_LOADER_MORE;
}

/* A segment of the open load operation. */
static bool in_load(const MonRtLoader* l, unsigned seg) {
    for (size_t i = 0; i < l->load_count; i++)
        if (l->load_segments[i] == seg) return true;
    return false;
}

/* LOAD <file>,<load segment>,<link segment> (ND-60.051.8 LOAD). Measured (run RTL2, nd-lang
 * docs/measurements/rt-brf-load-lane2-2026-12-06.md): the file's default type :BRF; nothing
 * printed, or for a MAIN that makes a new RT program CR LF "NO PRIORITY IN:  <name>" CR LF. The
 * words and the linking table: mon_rt_brf.c. A link segment, no load segment, a file not found
 * and a MAIN of an RT program already there were not measured and stop by name. */
static MonRtLoaderNext load(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[3][FIELD_MAX] = {{0}};
    const int count = cut(params, f, 3);
    unsigned seg = 0;
    char path[1024], text[300], m[400];
    uint8_t* data = NULL;
    size_t len = 0;
    MonRtBrfResult res;
    if (count < 1 || !f[0][0] || count > 3) return stop(why, why_max, "LOAD with no file or more than three parameters");
    text[0] = '\0';
    if (mon_file_host_path(f[0], "BRF", path, sizeof path, text, sizeof text) != 0) {
        /* Run RTL6 (nd-lang docs/measurements/rt-start-lane2-2026-12-06.md, RTERRA:MODE): LOAD
         * NOSUCHF,2540, inside a job, with no NEW-SEGMENT 2540 made, answered with the file's error
         * before any segment check, and the loader ended: the job's next line went to the command
         * processor. Outside a job, and whether every "file cannot be found" reason gives that
         * text, was not measured. */
        if (!mon_mode_running()) {
            snprintf(m, sizeof m, "LOAD of a file that cannot be found (%s) outside a job: the loader's answer",
                     text[0] ? text : f[0]);
            return stop(why, why_max, m);
        }
        out_text("\r\nNO SUCH FILE NAME\r\n\r\nPARAMETER NO.  1 IS ILLEGAL\r\n\r\n");
        end_loader();
        return MON_RT_LOADER_EXIT;
    }
    const int seg_kind = count < 2 ? 0 : segment_field(f[1], &seg);
    if (seg_kind != 1 && seg_kind != 2) return stop(why, why_max, "LOAD with no load segment, or one that is no octal number nor the text of a NEW-SEGMENT");
    if (count == 3 && f[2][0]) return stop(why, why_max, "LOAD with a link segment");
    if (!l->load_open || !in_load(l, seg)) return stop(why, why_max, "LOAD to a segment not made by NEW-SEGMENT in this load operation");
    MonRtSegment* s = mon_rt_segment(seg);
    if (!s) return stop(why, why_max, "LOAD to a segment the loader does not have");
    if (mon_file_host_load(path, 4u * 1024u * 1024u, &data, &len) != 0) return stop(why, why_max, "LOAD of a file that cannot be read");
    if (!l->link && !(l->link = mon_rt_link_new())) {
        free(data);
        return stop(why, why_max, "no memory for the linking table");
    }
    text[0] = '\0';
    const int r = mon_rt_brf_load(l->link, &s->image, data, len, &res, text, sizeof text);
    free(data);
    if (r != 0) return stop(why, why_max, text);
    if (mon_rt_segment_add_brf(seg, f[0], text, sizeof text) != 0) return stop(why, why_max, text);
    s->pages = (s->image.next + 01777u) / 02000u;   /* 1K-word pages */
    if (res.has_main) {
        MonRtProgram* p = NULL;
        if (mon_rt_find(res.main_name)) return stop(why, why_max, "LOAD of a MAIN whose RT program is there already (REPLACING?)");
        if (mon_rt_declare(res.main_name, &p, text, sizeof text) != 0) return stop(why, why_max, text);
        p->start_address = res.main_address;
        snprintf(m, sizeof m, "\r\nNO PRIORITY IN:  %s\r\n", res.main_name);
        out_text(m);
    }
    prompt();
    return MON_RT_LOADER_MORE;
}

/* ---- COS-COSP-VSX-E02, COS-FSART-E02, COS-XFTRA-E02 (nd-lang
 * docs/measurements/rt-loader-cosmos-modes-lane2-2026-12-09.md, lane 2, typed as SYSTEM) ---- */

#define SEGMENT_WORDS 0200000u   /* 64K words, as mon_rt_brf.c's image */

/* Puts `count` words from `from` (big-endian bytes) on the image at `address`. */
/* A stop by name from a helper that answers 0 or -1. */
static int fail(char* why, size_t why_max, const char* text) {
    (void)stop(why, why_max, text);
    return -1;
}

static int put_words(MonRtImage* im, unsigned address, const uint8_t* from, unsigned count, char* why, size_t why_max) {
    if (count == 0u || (size_t)address + count > SEGMENT_WORDS) return fail(why, why_max, "words outside 0 to 177777B");
    if (!im->words && !(im->words = calloc(SEGMENT_WORDS, sizeof *im->words)))
        return fail(why, why_max, "no memory for the segment's words");
    for (unsigned i = 0; i < count; i++)
        im->words[address + i] = (uint16_t)((from[2u * i] << 8) | from[2u * i + 1u]);
    const unsigned last = address + count - 1u;
    if (!im->loaded || address < im->low) im->low = address;
    if (!im->loaded || last > im->high) im->high = last;
    /* READ-BINARY: "the load address on this segment will be set equal to the last address loaded
     * into plus one" (ND-60.051.8). */
    im->next = last + 1u;
    im->loaded = 1;
    return 0;
}

/* The binary block of a BPUN onto segment `seg`. The shape is that of the three COSMOS files
 * (COS-COSP-VSX-E02, COS-FSART-E02, COS-FAU-VSX-E03, each checked byte for byte): a text part read
 * with parity masked, up to the first '!'; then the address, the word count, the words, and their
 * sum modulo 2^16, all big-endian, and nothing after it. WRITE-SEGMENTS after the load showed the
 * segment's lower address 0 and upper address the block's last word rounded up to its page end
 * (COSPOOL 0 to 43777B from address 0 count 44000B; FSASG 0 to 101777B from count 100122B): only the
 * binary block is put, not the bootstrap the text part deposits. Another shape stops by name. */
static int load_bpun(unsigned seg, const char* file, const char* path, char* why, size_t why_max) {
    uint8_t* d = NULL;
    size_t n = 0, i = 0;
    MonRtSegment* s = mon_rt_segment(seg);
    if (!s) return fail(why, why_max, "READ-BINARY onto a segment the loader does not have");
    if (mon_file_host_load(path, 4u * 1024u * 1024u, &d, &n) != 0) return fail(why, why_max, "READ-BINARY of a file that cannot be read");
    while (i < n && (d[i] & 0177u) != '!') i++;
    if (i + 5u > n) {
        free(d);
        return fail(why, why_max, "READ-BINARY of a BPUN with no '!' or no block header");
    }
    const unsigned address = (unsigned)((d[i + 1u] << 8) | d[i + 2u]);
    const unsigned count = (unsigned)((d[i + 3u] << 8) | d[i + 4u]);
    const size_t body = i + 5u;
    /* Bytes after the sum that are all 0: (NOTIS)DS-DSSEG-D04:BPUN has 105 of them after its one block
     * (address 0, 164615B words), and lane 2 loaded it with nothing printed (DSDSSEG upper address 165777B,
     * length 73B pages; nd-lang test-content-lane2-2026-12-17.md section 4). Any other byte there was not
     * measured and stops. */
    size_t tail = body + 2u * (size_t)count + 2u;
    while (tail < n && d[tail] == 0u) tail++;
    if (body + 2u * (size_t)count + 2u > n || tail != n) {
        free(d);
        return fail(why, why_max, "READ-BINARY of a BPUN with more or fewer bytes than one block and its sum");
    }
    unsigned sum = 0;
    for (unsigned k = 0; k < count; k++) sum += (unsigned)((d[body + 2u * k] << 8) | d[body + 2u * k + 1u]);
    const size_t at = body + 2u * (size_t)count;   /* the sum, after the words (0 bytes may follow) */
    const unsigned given = (unsigned)((d[at] << 8) | d[at + 1u]);
    if ((sum & 0177777u) != given) {
        free(d);
        return fail(why, why_max, "READ-BINARY of a BPUN whose sum is wrong (the loader's answer)");
    }
    /* A block that ends in the last 1K page onto a segment NEW-SEGMENT made (not NEW-BACKGROUND-SEGMENT): lane 2 answered
     * "SE; VIRTUAL ADDRESS AREA IS FULL SEGMENT:    132" and then RESET-LOADER MUST BE USED! to every command;
     * its block, 0 to 177535B, ends in the last 1K page, 176000B up
     * (DS-DDSEG-D04:BPUN, 0 to 177777B; nd-lang test-content-lane2-2026-12-17.md sections 4 and 6). Why, and where
     * the limit is, was not measured: it stops by name (BUGS.md M158). */
    if (!s->background && count != 0u && address + count - 1u >= 0176000u) {
        free(d);
        return fail(why, why_max, "READ-BINARY of a block ending in the last page onto a NEW-SEGMENT segment (SINTRAN answers VIRTUAL ADDRESS AREA IS FULL)");
    }
    const int r = put_words(&s->image, address, d + body, count, why, why_max);
    free(d);
    if (r != 0) return -1;
    s->pages = (s->image.high + 02000u) / 02000u;   /* 1K-word pages up to the highest word */
    char t[120];
    (void)mon_rt_segment_add_brf(seg, file, t, sizeof t);
    return 0;
}

/* READ-BINARY <file> <segment> (ND-60.051.8 READ-BINARY). Measured: onto a segment NEW-SEGMENT made
 * in this load operation, nothing printed; onto a segment that was there before (22 in
 * COS-FAU-VSX-E03) CR LF "CHANGING EXISTING SEGMENT? ", asked again for every answer but Y (an empty
 * line, RT-LOADER and a READ-BINARY line were each answered so); a file not there, outside a job:
 * CR LF "NO SUCH FILE NAME" CR LF CR LF "PARAMETER NO.  1 IS ILLEGAL" CR LF and the prompt, the
 * loader going on (its next line RT-LOADER gave NO SUCH COMMAND). A segment ndmonlib has no words
 * for (SINTRAN III's own, such as 22) stops by name. */
static MonRtLoaderNext read_binary(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    char path[1024], text[300], m[400];
    unsigned seg = 0;
    /* No segment given (the lines of (NOTIS)DS-LOAD-SW-D04:MODE, "READ-BINARY (notis)DS-DSSEG-d04:BPUN,,"):
     * on lane 2, after NEW-BACKGROUND-SEGMENT DSDSSEG alone in the load operation, nothing was printed and
     * DSDSSEG then had the file's words (WRITE-SEGMENT upper address 165777B, LIST-SEGMENT length 73B;
     * nd-lang test-content-lane2-2026-12-17.md section 4). So it goes onto the load operation's one segment;
     * with no or several segments in the load operation it was not measured and stops. */
    if (count >= 1 && f[0][0] && (count < 2 || !f[1][0]) && rest_empty(f, 2, count, FIELDS_MAX) &&
        l->load_open && l->load_count == 1u)
        snprintf(f[1], FIELD_MAX, "%o", l->load_segments[0]);
    if (count < 1 || !f[0][0] || !f[1][0] || !rest_empty(f, 2, count, FIELDS_MAX))
        return stop(why, why_max, "READ-BINARY without both its file and its segment, or with a third parameter");
    text[0] = '\0';
    if (mon_file_host_path_read(f[0], "BPUN", path, sizeof path, text, sizeof text) != 0) {
        if (mon_mode_running()) {
            snprintf(m, sizeof m, "READ-BINARY of a file that cannot be found (%s) inside a job", text[0] ? text : f[0]);
            return stop(why, why_max, m);
        }
        out_text("\r\nNO SUCH FILE NAME\r\n\r\nPARAMETER NO.  1 IS ILLEGAL\r\n");
        prompt();
        return MON_RT_LOADER_MORE;
    }
    const int kind = segment_field(f[1], &seg);
    if (kind != 1 && kind != 2) return stop(why, why_max, "READ-BINARY onto a segment that is no number and no segment's name");
    if (seg == 0u) return stop(why, why_max, "READ-BINARY onto RTCOMMON (segment 0)");
    if (!mon_rt_segment(seg)) {
        snprintf(m, sizeof m, "READ-BINARY onto segment %oB, which this RT LOADER did not build (a SINTRAN III "
                              "segment: its words are not kept here)", seg);
        return stop(why, why_max, m);
    }
    if (l->load_open && in_load(l, seg)) {
        if (load_bpun(seg, f[0], path, why, why_max) != 0) return MON_RT_LOADER_STOP;
        prompt();
        return MON_RT_LOADER_MORE;
    }
    l->question = Q_CHANGING_EXISTING;
    l->pending_segment = seg;
    snprintf(l->pending_path, sizeof l->pending_path, "%s", path);
    snprintf(l->pending_file, sizeof l->pending_file, "%s", f[0]);
    out_text("\r\nCHANGING EXISTING SEGMENT? ");
    return MON_RT_LOADER_MORE;
}

/* READ-PROGFILE <file> (<segment>) (<initial page table>) (ND-60.051.8 READ-PROGFILE). Measured:
 * COS-XFTRA-E02's "READ-PROGFILE (COSMOS-BASIC)COS-XFTRA-E02,,,,," after one NEW-SEGMENT, nothing
 * printed; END-LOAD after it, nothing. The :PROG header as mon_segments.c reads it (nd100x
 * load_prog.c): Bank 1 first and last address in words 2 and 3, Bank 2's in words 4 and 5, Bank 1's
 * words from byte 512. COS-XFTRA-E02 is one bank, 0 to 77000B, and its file ends with that bank's
 * last word. Its words are put from address 0 on. A two-bank file, a Bank 1 not from 0, a segment or
 * page table given, and a second segment in the load operation were not measured and stop. */
static MonRtLoaderNext read_progfile(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    char path[1024], text[300];
    uint8_t* d = NULL;
    size_t n = 0;
    /* The initial page table given as 2 (lane 2, QQA3: "READ-PROGFILE (SYSTEM)UE-PSERVER-C03,QQA3,2," after
     * SET-PAGE-TABLE 2) was taken with nothing printed, and WRITE-SEGMENT showed PIT 1, as for an empty field
     * (QQA1, and QQA2 made by NEW-BACKGROUND-SEGMENT); nd-lang test-content-lane2-2026-12-17.md section 6.
     * Given as 1 after SET-PAGE-TABLE 1 (lane 2, nd-lang tools/image/lane2-commands/M2IDL.cmds, the line
     * "READ-PROGFILE (NOTIS)ID-USSERVER-B:PROG,IDMS1SG,1" of ID-LOAD-SW-B06:MODE, 2026-12-22): taken with nothing
     * printed, WRITE-SEG then showed PIT 1 and 0 to 327777B, the file's Bank 2 (0 to 126676B) from 200000B to its
     * page's end, as below for page table 1. So both measured cases gave the same page table as SET-PAGE-TABLE; a
     * value other than that was not measured. */
    if (count < 1 || !f[0][0] ||
        (count >= 3 && f[2][0] && !(strcmp(f[2], "2") == 0 && l->page_table == 2u) &&
         !(strcmp(f[2], "1") == 0 && l->page_table == 1u)) ||
        !rest_empty(f, 3, count, FIELDS_MAX))
        return stop(
            why, why_max,
            "READ-PROGFILE with no file, or with a page table other than SET-PAGE-TABLE's given");
    if (!l->load_open || l->load_count != 1u || l->new_segment_count != 1u)
        return stop(why, why_max, "READ-PROGFILE without exactly one NEW-SEGMENT in the load operation");
    const unsigned seg = l->load_segments[0];
    /* The segment given: measured only as the load operation's one segment, by its name -
     * "READ-PROGFILE (SYSTEM)TCPP-D02,TCPPS,,,,," after NEW-BACK-SEGMENT TCPPS printed nothing, and
     * WRITE-SEGMENT TCPPS then showed 0 to 111777B, TCPP-D02's Bank 1 (0 to 111602B) to its page's end
     * (lane 2, nd-lang lane2-commands/TCL1.cmds, the line of TCP-IP-LO-D02:MODE). Another segment stops. */
    if (count >= 2 && f[1][0]) {
        unsigned given = 0;
        /* in small letters it is the segment in capitals (lane 2: "read-progfile (user-environment)ue-pserver-b,ueseg,,"
         * shape, measured with UE-PSERVER-C03 onto ueseg, made as UESEG; test-content-lane2-2026-12-17.md section 6) */
        for (char* c = f[1]; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
        const int kind = segment_field(f[1], &given);
        if ((kind != 1 && kind != 2) || given != seg)
            return stop(why, why_max, "READ-PROGFILE onto another segment than the load operation's one");
    }
    MonRtSegment* s = mon_rt_segment(seg);
    if (!s || s->image.loaded) return stop(why, why_max, "READ-PROGFILE onto a segment that holds words already");
    text[0] = '\0';
    if (mon_file_host_path_read(f[0], "PROG", path, sizeof path, text, sizeof text) != 0)
        return stop(why, why_max, "READ-PROGFILE of a file that cannot be found (the loader's answer)");
    if (mon_file_host_load(path, 8u * 1024u * 1024u, &d, &n) != 0 || n < 512u) {
        free(d);
        return stop(why, why_max, "READ-PROGFILE of a file that cannot be read or is shorter than its header");
    }
    const unsigned f1 = (unsigned)((d[4] << 8) | d[5]), l1 = (unsigned)((d[6] << 8) | d[7]);
    const unsigned f2 = (unsigned)((d[8] << 8) | d[9]), l2 = (unsigned)((d[10] << 8) | d[11]);
    const unsigned w6 = (unsigned)((d[12] << 8) | d[13]);
    if (l2 >= f2 && w6 == 0u) {   /* Bank 2 there (mon_segments.c build_pages) */
        /* Lane 2, UE-PSERVER-C03 (Bank 1 0 to 153430B, Bank 2 0 to 76762B) onto a NEW-SEGMENT segment
         * (nd-lang test-content-lane2-2026-12-17.md section 9): with page table 1 WRITE-SEGMENT showed 0 to 277777B
         * and BINARY-DUMP of 0 to 77777B gave Bank 1's words; after SET-PAGE-TABLE 2 it showed 0 to 353777B and the
         * dump from 0 gave Bank 2's words. So the bank SET-PAGE-TABLE names goes from 0 and the other from 200000B
         * (that one read from the upper address only: BINARY-DUMP takes no address above 177777B). PIT stayed 1.
         * Bank 2's words are in the file from byte 20200H (nd100x load_prog.c). Measured with both banks from 0
         * only; other first addresses stop. */
        if (f1 != 0u || f2 != 0u || 512u + 2u * (size_t)(l1 + 1u) > 0x20200u || 0x20200u + 2u * (size_t)(l2 + 1u) > n) {
            free(d);
            return stop(why, why_max, "READ-PROGFILE of a two-bank :PROG with a bank not from 0 or past the file's end");
        }
        const bool swap = l->page_table == 2u;
        const uint8_t* b1 = d + 512;
        const uint8_t* b2 = d + 0x20200;
        if (put_words(&s->image, 0u, swap ? b2 : b1, (swap ? l2 : l1) + 1u, why, why_max) != 0 ||
            put_words(&s->upper, 0u, swap ? b1 : b2, (swap ? l1 : l2) + 1u, why, why_max) != 0) {
            free(d);
            return MON_RT_LOADER_STOP;
        }
        free(d);
        s->pages = 0100u + (s->upper.high + 02000u) / 02000u;
        s->pit = 1u;
        (void)mon_rt_segment_add_brf(seg, f[0], text, sizeof text);
        finish_load(l); /* "No END-LOAD command is needed" (ND-60.051.8 READ-PROGFILE), see below */
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (f1 != 0u || l1 < f1 || 512u + 2u * (size_t)(l1 - f1 + 1u) > n) {
        free(d);
        return stop(why, why_max, "READ-PROGFILE of a :PROG whose Bank 1 does not start at 0 or is past the file's end");
    }
    const int r = put_words(&s->image, 0u, d + 512, l1 + 1u, why, why_max);
    free(d);
    if (r != 0) return MON_RT_LOADER_STOP;
    s->pages = (s->image.high + 02000u) / 02000u;
    s->pit = 1u;   /* READ-PROGFILE: PIT 1 whatever SET-PAGE-TABLE said (lane 2, QQA1 to QQA3, see above) */
    (void)mon_rt_segment_add_brf(seg, f[0], text, sizeof text);
    /* "Only one NEW-SEGMENT or NEW-BACKGROUND-SEGMENT command is legal before the READ-PROGFILE command. No END-LOAD
     * command is needed." (ND-60.051.8 READ-PROGFILE). Lane 2 agrees (nd-lang tools/image/lane2-commands/M2IDL.cmds,
     * the lines of ID-LOAD-SW-B06:MODE, 2026-12-22): with no END-LOAD, WRITE-SEG IDMS1SG,,,,,,, after READ-PROGFILE
     * printed the segment's row with its MASS ADDR., DECLARE-PROGRAM and CHANGE-RT-DESCRIPTION were taken, EXIT ended
     * the loader, and LIST-SEGMENT IDMS1SG at @ showed it in the segment file; COS-XFTRA-E02's END-LOAD after
     * READ-PROGFILE printed nothing (the closed-load answer of end_load). So the load operation ends here. Whether it
     * also sets the page table back to 1, as END-LOAD does, is not measured: it is left as it was. */
    finish_load(l);
    prompt();
    return MON_RT_LOADER_MORE;
}

/* DELETE-PROGRAM <rt program>. Measured: a name no RT program has: CR LF "NO SUCH RT-PROGRAM NAME"
 * CR LF (FSART on a fresh pack); one that is there: the prompt only, and LIST-RT-DESCRIPTION of it
 * after the loader answered ILLEGAL PARAMETER. */
static MonRtLoaderNext delete_program(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    if (count != 1 || !f[0][0]) return stop(why, why_max, "DELETE-PROGRAM without exactly one parameter");
    if (strlen(f[0]) > NAME_MAX_SEEN)
        return stop(why, why_max, "DELETE-PROGRAM of a name longer than 7 characters");
    if (l->load_open) return stop(why, why_max, "DELETE-PROGRAM inside a load operation");
    MonRtProgram* p = mon_rt_find(f[0]);
    if (!p) return refuse("NO SUCH RT-PROGRAM NAME");
    if (p->running) return stop(why, why_max, "DELETE-PROGRAM of an active RT program");
    (void)mon_rt_free(f[0]);
    prompt();
    return MON_RT_LOADER_MORE;
}

/* The RT programs whose segment one or two is `seg`: how many, the first in *first. */
static size_t programs_on(unsigned seg, MonRtProgram** first, bool* running) {
    size_t c = 0;
    *running = false;
    for (size_t i = 0;; i++) {
        MonRtProgram* p = mon_rt_at(i);
        if (!p) break;
        if (p->initial.segment1 != seg && p->initial.segment2 != seg) continue;
        if (c++ == 0u) *first = p;
        if (p->running) *running = true;
    }
    return c;
}

/* CLEAR-SEGMENT <segment>. Measured: a name no segment has: CR LF "SEGMENT NAME NOT DEFINED" CR LF
 * (COSPOOL, FSASG, XFTRAD on a fresh pack); a segment no RT program is on: the prompt only; one with
 * RT program XFTRAD (or COSPO) on it: CR LF "RT-PROGRAMS ON SEGMENT:" CR LF CR LF " XFTRAD " CR LF
 * CR LF "DELETING THIS RT-PROGRAM(S)? ", the name in seven places after a space; YES: the prompt,
 * and LIST-RT-DESCRIPTION XFTRAD then answered ILLEGAL PARAMETER; NO: the prompt, and COSPO was
 * still there on its segment. That NO leaves the segment as well is read from ND-60.051.8
 * CLEAR-SEGMENT (the programs are deleted "before the segment is cleared" when the answer is YES).
 * Two programs on one segment, a number in place of a name, and a segment of the open load
 * operation were not measured and stop. */
/* CLEAR-SEGMENT of a segment of the reentrant table (mon_segments.h), lane 2 (nd-lang
 * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, runs S99B and S99C, CCT of CONNECT-TO and
 * LIST-SYSTEMS): CR LF CLEARING "REENTRANT-SUBSYSTEM" SEGMENT? ; NO: the prompt, the segment kept; YES: the prompt,
 * the segment cleared (mon_segment_clear), the subsystem names still listed. A segment no subsystem name is on (one
 * LOAD-REENTRANT-SEGMENT made) asks the same (lane 2, nd-lang docs/measurements/core-round37-2026-12-14.md section 3,
 * run lc1: CLEAR-SEGMENT ds1d with DS1D loaded by DS-LOAD-SW-D04:MODE and no subsystem name on it). */
static MonRtLoaderNext clear_reentrant(MonRtLoader* l, unsigned seg, char* why, size_t why_max) {
    (void)why;
    (void)why_max;
    out_text("\r\nCLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? ");
    l->question = Q_CLEAR_REENTRANT;
    l->pending_segment = seg;
    return MON_RT_LOADER_MORE;
}

/* A segment name with small letters in it, as DS-LOAD-SW-D04:MODE gives them (dsddseg, dsbsseg): a letter, then
 * letters, digits or hyphens, at most NAME_MAX_SEEN characters, one of them a small letter. */
static bool small_name_text(const char* s) {
    size_t len = strlen(s);
    bool small = false;
    if (len == 0u || len > NAME_MAX_SEEN) return false;
    if (!isalpha((unsigned char)s[0])) return false;
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '-')) return false;
        if (c >= 'a' && c <= 'z') small = true;
    }
    return small;
}

/* A name in small letters that a reentrant segment has in capitals: the name turned to capitals, true (see small_name
 * below for the measurement); false and the name as it was otherwise. */
static bool to_capitals_if_named(char* name) {
    char up[FIELD_MAX];
    size_t i = 0;
    for (; name[i] && i + 1u < sizeof up; i++) up[i] = (char)toupper((unsigned char)name[i]);
    up[i] = '\0';
    if (mon_segment_number(up, strlen(up)) < 0) return false;   /* the table not read: the caller's lookup stops */
    memcpy(name, up, i + 1u);
    return true;
}

/* CLEAR-SEGMENT or DELETE-SEGMENT-NAME of a name in small letters. Lane 2 (nd-lang
 * docs/measurements/core-round36-2026-12-14.md section 2, DS-LOAD-SW-D04:MODE as SYSTEM on a pack with no such
 * segment): CLEAR-SEGMENT dsddseg and DELETE-SEGMENT-NAME dsddseg print CR LF "SEGMENT NAME NOT DEFINED" CR LF, as
 * for a name in capitals no segment has. A name in small letters that a reentrant segment has in capitals finds it
 * (core-round37-2026-12-14.md section 3, runs lc1, lcy: CLEAR-SEGMENT ds1d and dsd asked the question for DS1D and DSD,
 * Y then cleared DSD, DELETE-SEGMENT-NAME ds2d gave the prompt): the caller goes on with the name in capitals. Not
 * measured, so stopped: small letters for a segment of the RT LOADER's own table. */
static MonRtLoaderNext small_name(const char* command, const char* name, char* why, size_t why_max) {
    char up[FIELD_MAX];
    unsigned seg = 0;
    size_t i = 0;
    for (; name[i] && i + 1u < sizeof up; i++) up[i] = (char)toupper((unsigned char)name[i]);
    up[i] = '\0';
    if (segment_field(up, &seg) == 2) {
        char text[120];
        snprintf(text, sizeof text, "%s of a name in small letters that names a segment in capitals", command);
        return stop(why, why_max, text);
    }
    return refuse("SEGMENT NAME NOT DEFINED");
}

/* DELETE-SEGMENT-NAME <segment>, lane 2 (same page, runs S99A to S99C): a name no segment has, also after two blanks:
 * CR LF "SEGMENT NAME NOT DEFINED" CR LF; the name of a reentrant segment: the prompt, the name gone
 * (mon_segment_delete_name), the subsystem names on its number still listed. Empty fields after the name are taken:
 * "DELETE-SEGMENT-NAME IDMS1SG,,,," (the line of (NOTIS)ID-LOAD-SW-B06:MODE) and NOSUCH,,,, gave SEGMENT NAME NOT
 * DEFINED, and the name of a segment just made by NEW-BACKGROUND-SEGMENT printed nothing (nd-lang
 * tools/image/lane2-commands/M2IDL.cmds and lane B's run of the same day, 2026-12-22). Not measured, so stopped: a
 * segment of the RT LOADER's own table, a number, a second parameter that is not empty, a name over 7 characters. */
static MonRtLoaderNext delete_segment_name(const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    unsigned seg = 0;
    if (count < 1 || !f[0][0] || !rest_empty(f, 1, count, FIELDS_MAX))
        return stop(why, why_max, "DELETE-SEGMENT-NAME without exactly one parameter");
    if (strlen(f[0]) > NAME_MAX_SEEN)
        return stop(why, why_max, "DELETE-SEGMENT-NAME of a name longer than 7 characters");
    if (small_name_text(f[0])) {
        if (!to_capitals_if_named(f[0])) return small_name("DELETE-SEGMENT-NAME", f[0], why, why_max);
    }
    const int kind = segment_field(f[0], &seg);
    if (kind == 2) return stop(why, why_max, "DELETE-SEGMENT-NAME of a segment of the RT LOADER's table (not measured)");
    if (kind != 4) return stop(why, why_max, "DELETE-SEGMENT-NAME of a segment number (only names were measured)");
    const int rs = mon_segment_number(f[0], strlen(f[0]));
    if (rs == MON_SEGMENT_TABLE_NOT_READ) return stop(why, why_max, mon_segments_problem());
    if (rs < 0) return refuse("SEGMENT NAME NOT DEFINED");
    if (mon_segment_delete_name((unsigned)rs, why, why_max) != 0) return MON_RT_LOADER_STOP;
    prompt();
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext clear_segment(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[FIELDS_MAX][FIELD_MAX] = {{0}};
    const int count = cut(params, f, FIELDS_MAX);
    unsigned seg = 0;
    char line[128];
    if (count != 1 || !f[0][0]) return stop(why, why_max, "CLEAR-SEGMENT without exactly one parameter");
    if (strlen(f[0]) > NAME_MAX_SEEN)
        return stop(why, why_max, "CLEAR-SEGMENT of a name longer than 7 characters");
    if (small_name_text(f[0]) && segment_field(f[0], &seg) != 2) {
        if (!to_capitals_if_named(f[0])) return small_name("CLEAR-SEGMENT", f[0], why, why_max);
    }
    const int kind = segment_field(f[0], &seg);
    if (kind == 4) {
        const int rs = mon_segment_number(f[0], strlen(f[0]));
        if (rs == MON_SEGMENT_TABLE_NOT_READ) return stop(why, why_max, mon_segments_problem());
        if (rs >= 0) return clear_reentrant(l, (unsigned)rs, why, why_max);
        return refuse("SEGMENT NAME NOT DEFINED");
    }
    if (kind != 2) return stop(why, why_max, "CLEAR-SEGMENT of a segment number (only names were measured)");
    if (l->load_open && in_load(l, seg)) return stop(why, why_max, "CLEAR-SEGMENT of a segment of the open load operation");
    /* A segment with no words after END-LOAD (lane 2, run UE2: QQE1): CR LF "SEGMENT NOT USED" CR LF and the
     * prompt; WRITE-SEGMENT QQE1 then still answered SEGMENT NOT USED, so the segment is kept. */
    if (empty_segment(seg)) return refuse("SEGMENT NOT USED");
    MonRtProgram* first = NULL;
    bool running = false;
    const size_t on = programs_on(seg, &first, &running);
    if (running) return stop(why, why_max, "CLEAR-SEGMENT of a segment an active RT program is on");
    if (on == 0u) {
        (void)mon_rt_segment_release(seg);
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (on > 1u) return stop(why, why_max, "CLEAR-SEGMENT of a segment with more than one RT program on it (their list form)");
    snprintf(line, sizeof line, "\r\nRT-PROGRAMS ON SEGMENT:\r\n\r\n %-7s\r\n\r\nDELETING THIS RT-PROGRAM(S)? ", first->name);
    out_text(line);
    l->question = Q_CLEAR_DELETE;
    l->pending_segment = seg;
    return MON_RT_LOADER_MORE;
}

/* SET-PAGE-TABLE 1 and 2: the prompt only (COS-COSP-VSX-E02; lane 2 for 2, nd-lang
 * test-content-lane2-2026-12-17.md section 4). The segments made after it use that page table: after
 * SET-PAGE-TABLE 2, NEW-BACKGROUND-SEGMENT DSDSSEG showed PIT 2 (WRITE-SEGMENT) and FIRST PAGE 200B
 * (LIST-SEGMENT), the next one after SET-PAGE-TABLE 1 PIT 1. Page table 1 is the default and END-LOAD sets
 * it back (ND-60.051.8 SET-PAGE-TABLE). Page tables 0 and 3 were not measured and stop. */
static MonRtLoaderNext set_page_table(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    if (strcmp(params, "1") != 0 && strcmp(params, "2") != 0)
        return stop(why, why_max, "SET-PAGE-TABLE other than 1 and 2");
    l->page_table = params[0] == '2' ? 2u : 1u;
    prompt();
    return MON_RT_LOADER_MORE;
}

/* WRITE-LOAD-ADDRESS <segment> (run RTL2): for a segment of the open load operation
 * CR LF "L.ADR:%7o  U.ADR:%7o  C.LADR:%7o" CR LF (0 0 0 before any LOAD); for that segment after
 * END-LOAD CR LF "ILLEGAL SEGMENT NUMBER" CR LF. Without a segment it asks (manual): not
 * measured. */
static MonRtLoaderNext write_load_address(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    unsigned seg = 0;
    char line[96];
    if (number(params, &seg) != 1) return stop(why, why_max, "WRITE-LOAD-ADDRESS with no octal segment number");
    const MonRtSegment* s = mon_rt_segment(seg);
    if (!s) return stop(why, why_max, "WRITE-LOAD-ADDRESS of a number no loader segment has");
    if (!l->load_open || !in_load(l, seg)) return refuse("ILLEGAL SEGMENT NUMBER");
    snprintf(line, sizeof line, "\r\nL.ADR:%7o  U.ADR:%7o  C.LADR:%7o\r\n", s->image.low, s->image.high, s->image.next);
    out_text(line);
    prompt();
    return MON_RT_LOADER_MORE;
}

static void write_programs(void) {
    char line[96];
    out_text("\r\n");
    for (size_t i = 0;; i++) {
        const MonRtProgram* p = mon_rt_at(i);
        if (!p) break;
        if (p->initial.segment1 == 0u)
            snprintf(line, sizeof line, " %-8s %5o ??????\r\n", p->name, p->address);
        else
            snprintf(line, sizeof line, " %-8s %5o %5o %5o\r\n", p->name, p->address, p->initial.segment1,
                     p->initial.segment2);
        out_text(line);
    }
    out_text("\r\n");
}

/* ---- one line ---- */

static MonRtLoaderNext answer(MonRtLoader* l, const char* line, char* why, size_t why_max) {
    char f[1][FIELD_MAX];
    switch (l->question) {
    case Q_DECLARE_ADDRESS:
        l->question = Q_NONE;
        (void)cut(line, f, 1);
        if (!line[0]) f[0][0] = '\0';
        return declare_done(l->fields[0], f[0], why, why_max);
    case Q_CHANGE:
        if (strchr(line, ',')) return stop(why, why_max, "more than one parameter in an answer to CHANGE-RT-DESCRIPTION");
        if (!line[0]) f[0][0] = '\0';
        else (void)cut(line, f, 1);
        snprintf(l->fields[l->change_asked], FIELD_MAX, "%s", f[0]);
        l->change_asked++;
        if (l->change_asked < 8) {
            out_text(change_prompts[l->change_asked]);
            return MON_RT_LOADER_MORE;
        }
        return change_done(l, why, why_max);
    case Q_WRITE_PROGRAMS_OUTPUT:
        l->question = Q_NONE;
        if (strcmp(line, "TERMINAL") != 0) return stop(why, why_max, "WRITE-PROGRAMS to an output file other than TERMINAL");
        write_programs();
        prompt();
        return MON_RT_LOADER_MORE;
    case Q_WRITE_REFERENCES_OUTPUT:
        /* Run RTL2: TERMINAL with nothing undefined gives CR LF CR LF. The line of an undefined
         * symbol was not seen, so that case stops by name. */
        l->question = Q_NONE;
        if (strcmp(line, "TERMINAL") != 0) return stop(why, why_max, "WRITE-REFERENCES to an output file other than TERMINAL");
        if (mon_rt_link_undefined_count(l->link) != 0u) return stop(why, why_max, "WRITE-REFERENCES with undefined symbols (their line form)");
        out_text("\r\n\r\n");
        prompt();
        return MON_RT_LOADER_MORE;
    case Q_CLEAR_DELETE:
        l->question = Q_NONE;
        if (strcmp(line, "YES") == 0) {
            MonRtProgram* first = NULL;
            bool running = false;
            while (programs_on(l->pending_segment, &first, &running) > 0u && !running) (void)mon_rt_free(first->name);
            (void)mon_rt_segment_release(l->pending_segment);
        } else if (strcmp(line, "NO") != 0) {
            return stop(why, why_max, "an answer to DELETING THIS RT-PROGRAM(S)? other than YES or NO");
        }
        prompt();
        return MON_RT_LOADER_MORE;
    case Q_CLEAR_REENTRANT:
        l->question = Q_NONE;
        /* Y and N as YES and NO: lane 2, core-round37-2026-12-14.md section 3 (runs lcy, lcn: after Y NOTIS-DS gave
         * ERROR 16 SEGMENT NOT LOADED, after N it ran) */
        if (strcmp(line, "YES") == 0 || strcmp(line, "Y") == 0) {
            if (mon_segment_clear(l->pending_segment, why, why_max) != 0) return MON_RT_LOADER_STOP;
        } else if (strcmp(line, "NO") != 0 && strcmp(line, "N") != 0) {
            return stop(why, why_max, "an answer to CLEARING \"REENTRANT-SUBSYSTEM\" SEGMENT? other than YES, Y, NO or N");
        }
        prompt();
        return MON_RT_LOADER_MORE;
    case Q_CHANGING_EXISTING:
        /* Y went on; an empty line, RT-LOADER and a READ-BINARY line each got the question again
         * (COS-FAU-VSX-E03 on lane 2). YES is the manual's answer. An answer starting with N was not
         * measured. */
        if (strcmp(line, "Y") == 0 || strcmp(line, "YES") == 0) {
            l->question = Q_NONE;
            if (load_bpun(l->pending_segment, l->pending_file, l->pending_path, why, why_max) != 0)
                return MON_RT_LOADER_STOP;
            prompt();
            return MON_RT_LOADER_MORE;
        }
        if (line[0] == 'N') return stop(why, why_max, "an answer to CHANGING EXISTING SEGMENT? starting with N");
        out_text("\r\nCHANGING EXISTING SEGMENT? ");
        return MON_RT_LOADER_MORE;
    default:
        return stop(why, why_max, "an answer with no question open");
    }
}

/* Each hyphen part of w is the start of the same part of the command c (WR-LO and WRITE-LOAD-ADDRESS). */
static bool part_start(const char* w, const char* c) {
    for (;;) {
        while (*w && *w != '-') {
            if (*w != *c) return false;
            w++;
            c++;
        }
        if (!*w) return true;
        while (*c && *c != '-') c++;   /* the rest of c's part */
        if (!*c) return false;         /* w has more parts than c */
        w++;
        c++;
    }
}

static MonRtLoaderNext line_once(const char* line, char* why, size_t why_max) {
    MonRtLoader* l = mon_session() ? *slot() : NULL;
    char word[64];
    size_t len = 0;
    const char* params;
    if (!l) {
        if (why && why_max) snprintf(why, why_max, "RT-LOADER: not running");
        return MON_RT_LOADER_STOP;
    }
    if (l->question != Q_NONE) return answer(l, line, why, why_max);
    while (*line == ' ') line++;
    /* The command name in capitals: lane 2 took clear-segment, delete-segment-name and exit in small
     * letters as the commands (nd-lang docs/measurements/test-content-lane2-2026-12-17.md; the lines of
     * (SYSTEM)UE-LOAD-NO:MODE are in small letters). Only the name: the parameters are left as typed. */
    while (line[len] && line[len] != ' ' && line[len] != ',' && len + 1u < sizeof word) {
        const char ch = line[len];
        word[len] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') : ch;
        len++;
    }
    word[len] = '\0';
    params = line + len;
    if (*params == ' ' || *params == ',') params++;   /* one separator */
    if (len == 0u && *params == '\0') {
        /* An empty line: the prompt again (lane 2, COS-FAU-VSX-E03 and by hand). */
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (len == 0u) return stop(why, why_max, "a line at the * prompt that starts with a separator");
    /* The name (run RTL5, nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md section 5): a
     * whole name is that command; a start of one name only is that command (WRITE-L asked SEGMENT:,
     * as WRITE-LOAD-ADDRESS does); a start of several (N, W, E, L): AMBIGUOUS COMMAND; of none (Q, Z,
     * XYZ-NOCOMMAND, LIST-RT-DESCRIPTION): NO SUCH COMMAND. Whether a name with a hyphen is matched
     * as one start or part by part (WR-LO) was not measured: where the two ways differ, it stops. */
    const char* hit = NULL;
    const char* parts_hit = NULL;
    size_t plain = 0, parts = 0;
    for (size_t i = 0; i < NCOMMANDS; i++) {
        if (strcmp(word, commands[i]) == 0) {
            hit = commands[i];
            plain = parts = 1;
            break;
        }
        if (strncmp(word, commands[i], len) == 0) {
            plain++;
            hit = commands[i];
        }
        if (part_start(word, commands[i])) {
            parts++;
            parts_hit = commands[i];
        }
    }
    /* A name with a hyphen that starts no command as a whole but fits one command part by part is
     * that command: DEL-SEG-NAME TCPPS was DELETE-SEGMENT-NAME on lane 2 (SEGMENT NAME NOT DEFINED
     * for a name no segment has, nothing for the name NEW-BACKGROUND-SEGMENT had just given; nd-lang
     * lane2-commands/TCL1.cmds, round 27 of docs/measurements/test-system-layout-2026-12-13.md; the
     * line of (TCP-IP)TCP-IP-LO-D02:MODE). A name that fits several, or fits one way as a whole and
     * another part by part, was not measured and still stops below. */
    if (strchr(word, '-') && plain == 0u && parts == 1u) {
        hit = parts_hit;
        plain = 1u;
    }
    if (strchr(word, '-') && (plain != parts || (plain == 1u && !part_start(word, hit))))
        return stop(why, why_max, "a shortened command name with a hyphen that fits by its parts otherwise than as one start");
    if (plain == 0u) {
        out_text("NO SUCH COMMAND\r\n");
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (plain > 1u) {
        out_text("AMBIGUOUS COMMAND\r\n");
        prompt();
        return MON_RT_LOADER_MORE;
    }
    snprintf(word, sizeof word, "%s", hit);
    if (strcmp(word, "YES") == 0) {
        /* No question is open here (an open one takes the line in answer() above): ignored, as Y and
         * YES were in RTL3 and RTL5 (and ND-60.051.8 YES). Text after it is ignored too: the NOTIS load mode files'
         * comment lines "Y  The message "Segment Name Not Defined" can be ignored", "Y Removing old server",
         * "Y -----..." each gave only the * prompt on lane 2 (nd-lang docs/measurements/notis-load-lines-lane2-2026-12-13.md,
         * run NTS). */
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (strcmp(word, "NEW-SEGMENT") == 0) return new_segment(l, params, why, why_max);
    if (strcmp(word, "NEW-BACKGROUND-SEGMENT") == 0) {
        /* ND-60.051.8: as NEW-SEGMENT, except that the segment's addresses may overlap RTCOMMON. Lane 2
         * (nd-lang lane2-commands/TCL1.cmds, the line of TCP-IP-LO-D02:MODE): NEW-BACK-SEGMENT TCPPS,,DM,,,,,
         * printed NEW SEGMENT NO:   132, the form NEW-SEGMENT prints for a name, and WRITE-SEGMENT TCPPS then
         * showed RING 0 and DEMAND. The segment is marked; ndmonlib keeps no RTCOMMON, so the overlap is not
         * checked for either kind. */
        const size_t before = l->load_count;
        const MonRtLoaderNext r = new_segment(l, params, why, why_max);
        if (l->load_count > before) mon_rt_segment(l->load_segments[l->load_count - 1u])->background = 1;
        return r;
    }
    if (strcmp(word, "DECLARE-PROGRAM") == 0) return declare_program(l, params, why, why_max);
    if (strcmp(word, "CHANGE-RT-DESCRIPTION") == 0) return change_rt(l, params, why, why_max);
    if (strcmp(word, "RELEASE-SEGMENT") == 0) return release_segment(params, why, why_max);
    if (strcmp(word, "END-LOAD") == 0) return end_load(l, params, why, why_max);
    if (strcmp(word, "WRITE-PROGRAMS") == 0) {
        if (params[0]) return stop(why, why_max, "WRITE-PROGRAMS with its output file on the line");
        l->question = Q_WRITE_PROGRAMS_OUTPUT;
        out_text("OUTPUT FILE: ");
        return MON_RT_LOADER_MORE;
    }
    if (strcmp(word, "EXIT-LOADER") == 0) {
        if (params[0] || l->load_open) return stop(why, why_max, "EXIT-LOADER with parameters or a load operation open");
        out_text("\r\n");
        end_loader();
        return MON_RT_LOADER_EXIT;
    }
    if (strcmp(word, "LOAD") == 0) return load(l, params, why, why_max);
    if (strcmp(word, "READ-BINARY") == 0) return read_binary(l, params, why, why_max);
    if (strcmp(word, "READ-PROGFILE") == 0) return read_progfile(l, params, why, why_max);
    if (strcmp(word, "DELETE-PROGRAM") == 0) return delete_program(l, params, why, why_max);
    if (strcmp(word, "CLEAR-SEGMENT") == 0) return clear_segment(l, params, why, why_max);
    if (strcmp(word, "DELETE-SEGMENT-NAME") == 0) return delete_segment_name(params, why, why_max);
    if (strcmp(word, "SET-PAGE-TABLE") == 0) return set_page_table(l, params, why, why_max);
    if (strcmp(word, "WRITE-SEGMENTS") == 0) {
        /* A segment with no words, after END-LOAD (lane 2, runs UE1 and UE2: UESEG2, QQE1): CR LF
         * "SEGMENT NOT USED" CR LF and the prompt. */
        char f[FIELDS_MAX][FIELD_MAX] = {{0}};
        unsigned seg = 0;
        const int count = cut(params, f, FIELDS_MAX);
        if (count >= 1 && rest_empty(f, 1, count, FIELDS_MAX) && segment_field(f[0], &seg) == 2 && empty_segment(seg) &&
            !(l->load_open && in_load(l, seg)))
            return refuse("SEGMENT NOT USED");
    }
    if (strcmp(word, "WRITE-SEGMENTS") == 0) {
        /* One segment with words after END-LOAD: the table as lane 2 printed it (COSPOOL, TCPPS, UESEG; nd-lang
         * rt-loader-cosmos-modes-lane2-2026-12-09.md section 2), MASS ADDR. sintranx's own count (MonRtSegment.mass).
         * Measured: lower address 0, protection RFW, DEMAND and NON DEMAND (TCPS0B0), SEG. FILE 0. */
        char f[FIELDS_MAX][FIELD_MAX] = {{0}};
        unsigned seg = 0;
        const int count = cut(params, f, FIELDS_MAX);
        const MonRtSegment* s = NULL;
        if (count >= 1 && rest_empty(f, 1, count, FIELDS_MAX) && segment_field(f[0], &seg) == 2) s = mon_rt_segment(seg);
        if (s && s->mass_set && s->image.low == 0u && !s->read_fetch_only && !(l->load_open && in_load(l, seg))) {
            char line[160];
            out_text("\r\n\r\n  SEG.  SEG.    LOWER  UPPER  MASS  SEG. RING PIT SEG.  SEG.\r\n"
                     "  NO.   NAME    ADDR.  ADDR.  ADDR. FILE          PROT  TYPE\r\n\r\n");
            snprintf(line, sizeof line, "%6o %-7s%7o%7o%6o%5o%5o%4o  RFW   %s\r\n", s->number, s->name, 0u,
                     segment_upper(s), s->mass, 0u, s->ring, s->pit, s->demand ? "DEMAND" : "NON DEMAND");
            out_text(line);
            prompt();
            return MON_RT_LOADER_MORE;
        }
    }
    if (strcmp(word, "WRITE-SEGMENTS") == 0)
        /* Lane 2 printed the table (COSPOOL: "   132 COSPOOL      0  43777 17763    0    2   1  RFW   DEMAND");
         * its MASS ADDR. is the segment's page in SINTRAN III's segment file, which ndmonlib does not
         * have, so the line cannot be printed true. */
        return stop(why, why_max, "WRITE-SEGMENTS: its MASS ADDR. column is the segment's place in SINTRAN III's segment file, which is not kept here");
    if (strcmp(word, "WRITE-LOAD-ADDRESS") == 0) return write_load_address(l, params, why, why_max);
    if (strcmp(word, "WRITE-REFERENCES") == 0) {
        if (params[0]) return stop(why, why_max, "WRITE-REFERENCES with its output file on the line");
        if (!l->load_open) return stop(why, why_max, "WRITE-REFERENCES with no load operation open");
        l->question = Q_WRITE_REFERENCES_OUTPUT;
        out_text("OUTPUT FILE: ");
        return MON_RT_LOADER_MORE;
    }
    if (strcmp(word, "SET-SEGMENT-FILE") == 0) {
        /* SET-SEGMENT-FILE 0: nothing printed, the prompt (lane 2, MON lane low's boot 244, BACKUP-SYSTEM I05's
         * BACKUP-LOAD-I:MODE, ~/mlow-keep/b244-extract/BACKUP-LOAD-I.OUT). The loader here keeps one segment file,
         * the one segment file 0 stands for, so loads go on there as before. Any other number, more parameters or
         * none stop by name: file 1 answered silently on lane 2 only after DEFINE-SEGMENT-FILE made it, and no
         * other file is kept here. */
        char f[FIELDS_MAX][FIELD_MAX] = {{0}};
        const int count = cut(params, f, FIELDS_MAX);
        if (count >= 1 && rest_empty(f, 1, count, FIELDS_MAX) && strcmp(f[0], "0") == 0) {
            prompt();
            return MON_RT_LOADER_MORE;
        }
    }
    if (strcmp(word, "DUMP-SEGFILE-BITMAP") == 0) {
        /* Segment files 3 and 4 with the output on TERMINAL, as lane 2 answered them (MON lane low's boot 2, nd-lang
         * tools/image/lane2-commands/MLB2.cmds): 3 is not defined on that pack (files 0, 1 and 2 are, run nrg3),
         * and sintranx has no segment file 3 either; 4 is refused as a parameter. The bitmaps of files 0 to 2
         * and the other forms stay stops by name: what sintranx should print for them is plan-page question 70
         * (BUGS.md M220). */
        char f[FIELDS_MAX][FIELD_MAX] = {{0}};
        const int count = cut(params, f, FIELDS_MAX);
        if (count >= 2 && rest_empty(f, 2, count, FIELDS_MAX) && strcmp(f[1], "TERMINAL") == 0) {
            if (strcmp(f[0], "3") == 0) {
                out_text("\r\n\r\nSEGMENT FILE NO.   3 NOT DEFINED\r\n\r\n");
                prompt();
                return MON_RT_LOADER_MORE;
            }
            if (strcmp(f[0], "4") == 0) return refuse("PARAMETER NO.  1 IS ILLEGAL");
        }
    }
    if (why && why_max) snprintf(why, why_max, "RT-LOADER: the command %s is not built", word);
    end_loader();
    return MON_RT_LOADER_STOP;
}

/* One line, then the loader's work written to the root (mon_rt_store_save): SINTRAN III has it on its pack
 * after each change, and it is there after a new start (lane 2, nd-lang
 * docs/measurements/rt-loader-files-2026-12-18.md; Ronny's answer to question 27 of 2026-12-18, option 1). A
 * line whose work cannot be written stops by name. */
MonRtLoaderNext mon_rt_loader_line(const char* line, char* why, size_t why_max) {
    char err[200] = "";
    const MonRtLoaderNext r = line_once(line, why, why_max);
    if (mon_rt_store_save(err, sizeof err) == 0) return r;
    if (r == MON_RT_LOADER_STOP) return r;   /* why says why the line stopped */
    if (why && why_max) snprintf(why, why_max, "RT-LOADER: %s", err);
    if (r != MON_RT_LOADER_EXIT) end_loader();
    return MON_RT_LOADER_STOP;
}
