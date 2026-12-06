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

enum { Q_NONE = 0, Q_DECLARE_ADDRESS, Q_CHANGE, Q_WRITE_PROGRAMS_OUTPUT, Q_WRITE_REFERENCES_OUTPUT };

#define FIELD_MAX 64
#define LOAD_SEGMENTS_MAX 8

typedef struct MonRtLoader {
    int question;
    int change_asked;                     /* Q_CHANGE: how many answers are in */
    char fields[8][FIELD_MAX];            /* Q_CHANGE: the answers; Q_DECLARE_ADDRESS: [0] the name */
    bool load_open;                       /* a load operation is open (NEW-SEGMENT ... END-LOAD) */
    unsigned load_segments[LOAD_SEGMENTS_MAX];
    size_t load_count;
    size_t new_segment_count;
    MonRtLink* link;                      /* the linking table of the open load operation */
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

/* Splits `text` at commas into at most `max` fields (spaces around a field dropped); returns the
 * count. Text after the command word starts after one separator, a space or a comma. */
static int cut(const char* text, char fields[][FIELD_MAX], int max) {
    int count = 0;
    const char* p = text;
    if (*p == '\0') return 0;
    for (;;) {
        const char* e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        while (len && *p == ' ') { p++; len--; }
        while (len && p[len - 1u] == ' ') len--;
        if (count < max) {
            if (len >= FIELD_MAX) len = FIELD_MAX - 1u;
            memcpy(fields[count], p, len);
            fields[count][len] = '\0';
        }
        count++;
        if (!e) break;
        p = e + 1;
    }
    return count;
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
 * SEGMENT ONE; RELEASE-SEGMENT 2529 before that: SEGMENT NAME NOT DEFINED). 1: *seg is the number;
 * 2: the text names the segment *seg; 3: a number with an 8 or 9 that names none; 0: anything else. */
static int segment_field(const char* s, unsigned* seg) {
    const int kind = number(s, seg);
    if (kind != 2) return kind;
    const MonRtTable* t = &mon_system()->rt;
    for (size_t i = 0; i < t->segment_count; i++) {
        if (strcmp(t->segments[i].name, s) == 0) {
            *seg = t->segments[i].number;
            return 2;
        }
    }
    return 3;
}

/* A segment of the open load operation nothing was loaded on. */
static bool empty_segment(unsigned n) {
    const MonRtSegment* s = mon_rt_segment(n);
    return s && s->brf_count == 0u;
}

/* ---- the commands ---- */

static MonRtLoaderNext new_segment(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    char f[5][FIELD_MAX] = {{0}};
    const int count = cut(params, f, 5);
    unsigned seg = 0, ring = 0, got;
    char msg[64];
    /* A third NEW-SEGMENT in one load operation (run 4: "NEW-SEGMENT,2,,,", after two): THIS COMMAND
     * IS NOT ALLOWED NOW. Whether the comma after the name made 2 its segment or its ring, the
     * answer came before either mattered; that it is the count that refuses is read from this one
     * case (BUGS.md M72). */
    if (l->new_segment_count >= 2u) return refuse("THIS COMMAND IS NOT ALLOWED NOW");
    if (count != 5 || f[2][0] || f[3][0] || f[4][0])
        return stop(why, why_max, "NEW-SEGMENT with a segment type, protection bits or WP/NP, or not five parameters");
    if (number(f[1], &ring) != 1) return stop(why, why_max, "NEW-SEGMENT with no ring or a ring that is no octal number");
    if (f[0][0] == '\0') return stop(why, why_max, "NEW-SEGMENT with no segment number");
    if (l->load_count >= LOAD_SEGMENTS_MAX) return stop(why, why_max, "too many segments in one load operation");
    const int kind = number(f[0], &seg);
    if (kind == 0) return stop(why, why_max, "NEW-SEGMENT with a segment that is no number");
    if (kind == 1 && mon_rt_segment(seg)) return stop(why, why_max, "NEW-SEGMENT of a number the loader has already");
    if (mon_rt_segment_new(kind == 1 ? seg : 0u, ring, &got, why, why_max) != 0) {
        end_loader();
        return MON_RT_LOADER_STOP;
    }
    l->load_open = true;
    l->load_segments[l->load_count++] = got;
    l->new_segment_count++;
    if (kind == 2) {
        snprintf(mon_rt_segment(got)->name, sizeof mon_rt_segment(got)->name, "%s", f[0]);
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
    char f[2][FIELD_MAX] = {{0}};
    const int count = cut(params, f, 2);
    if (count == 0 || !f[0][0] || count > 2) return stop(why, why_max, "DECLARE-PROGRAM with no name or more than two parameters");
    if (count == 2) return declare_done(f[0], f[1], why, why_max);
    snprintf(l->fields[0], FIELD_MAX, "%s", f[0]);
    l->question = Q_DECLARE_ADDRESS;
    out_text("RT-DESCRIPTION ADDRESS: ");
    return MON_RT_LOADER_MORE;
}

/* CHANGE-RT-DESCRIPTION with all eight answers in. Measured: SEGMENT ONE a segment nothing was
 * loaded on gives PARAMETER NO.  3 IS ILLEGAL (run 4, inside the load operation and after it).
 * The rest (run 1 and run 3): PRIORITY octal; RING blank 2; INITIAL PAGE TABLE blank 1B;
 * ALTERNATIVE PAGE TABLE blank 1B; START ADDRESS blank 0B. */
static MonRtLoaderNext change_done(MonRtLoader* l, char* why, size_t why_max) {
    char (*f)[FIELD_MAX] = l->fields;
    unsigned seg1 = 0, prio = 0, ring = 2, npit = 1;
    MonRtProgram* p;
    l->question = Q_NONE;
    const int seg_kind = segment_field(f[2], &seg1);
    if ((seg_kind == 1 || seg_kind == 2) && empty_segment(seg1)) return refuse("PARAMETER NO.  3 IS ILLEGAL");
    p = mon_rt_find(f[0]);
    if (!p) return stop(why, why_max, "CHANGE-RT-DESCRIPTION of an RT program that is not there (NO SUCH RT-PROGRAM NAME, its framing not kept)");
    if (l->load_open) return stop(why, why_max, "CHANGE-RT-DESCRIPTION inside a load operation (THIS COMMAND IS NOT ALLOWED NOW, its framing not kept)");
    if (number(f[1], &prio) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a priority that is no octal number");
    if ((seg_kind != 1 && seg_kind != 2) || !mon_rt_segment(seg1)) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with segment one not a loader segment");
    if (f[3][0] || f[4][0] || f[7][0]) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with segment two, a start address or an alternative page table");
    if (f[5][0] && number(f[5], &ring) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with a ring that is no octal number");
    if (f[6][0] && number(f[6], &npit) != 1) return stop(why, why_max, "CHANGE-RT-DESCRIPTION with an initial page table that is no octal number");
    p->initial.priority = prio;
    p->initial.segment1 = seg1;
    p->initial.segment2 = 0;
    p->initial.ring = ring;
    p->initial.npit = npit;
    p->initial.apit = 1;
    p->actual.priority = prio;
    prompt();
    return MON_RT_LOADER_MORE;
}

static MonRtLoaderNext change_rt(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    const int count = cut(params, l->fields, 8);
    if (count == 8) {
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

static MonRtLoaderNext end_load(MonRtLoader* l, const char* params, char* why, size_t why_max) {
    if (params[0]) return stop(why, why_max, "END-LOAD with parameters");
    if (!l->load_open) return stop(why, why_max, "END-LOAD with no load operation open");
    /* Run RTL2 ended with nothing undefined; what END-LOAD says and leaves in the reference words
     * otherwise is not measured (BUGS.md M73). */
    if (mon_rt_link_undefined_count(l->link) != 0u) return stop(why, why_max, "END-LOAD with undefined symbols");
    for (size_t i = 0; i < l->load_count; i++) {
        if (empty_segment(l->load_segments[i])) out_text("\r\nWARNING;  ALLOCATING AN EMPTY SEGMENT!\r\n");
    }
    l->load_open = false;
    l->load_count = 0;
    l->new_segment_count = 0;
    mon_rt_link_free(l->link);
    l->link = NULL;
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

MonRtLoaderNext mon_rt_loader_line(const char* line, char* why, size_t why_max) {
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
    while (line[len] && line[len] != ' ' && line[len] != ',' && len + 1u < sizeof word) {
        word[len] = line[len];
        len++;
    }
    word[len] = '\0';
    params = line + len;
    if (*params == ' ' || *params == ',') params++;   /* one separator */
    if (len == 0u) return stop(why, why_max, "an empty line at the * prompt");
    /* The name (run RTL5, nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md section 5): a
     * whole name is that command; a start of one name only is that command (WRITE-L asked SEGMENT:,
     * as WRITE-LOAD-ADDRESS does); a start of several (N, W, E, L): AMBIGUOUS COMMAND; of none (Q, Z,
     * XYZ-NOCOMMAND, LIST-RT-DESCRIPTION): NO SUCH COMMAND. Whether a name with a hyphen is matched
     * as one start or part by part (WR-LO) was not measured: where the two ways differ, it stops. */
    const char* hit = NULL;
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
        if (part_start(word, commands[i])) parts++;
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
         * YES were in RTL3 and RTL5 (and ND-60.051.8 YES). Text after YES was not measured. */
        if (params[0]) return stop(why, why_max, "YES with text after it");
        prompt();
        return MON_RT_LOADER_MORE;
    }
    if (strcmp(word, "NEW-SEGMENT") == 0) return new_segment(l, params, why, why_max);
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
    if (strcmp(word, "WRITE-LOAD-ADDRESS") == 0) return write_load_address(l, params, why, why_max);
    if (strcmp(word, "WRITE-REFERENCES") == 0) {
        if (params[0]) return stop(why, why_max, "WRITE-REFERENCES with its output file on the line");
        if (!l->load_open) return stop(why, why_max, "WRITE-REFERENCES with no load operation open");
        l->question = Q_WRITE_REFERENCES_OUTPUT;
        out_text("OUTPUT FILE: ");
        return MON_RT_LOADER_MORE;
    }
    if (why && why_max) snprintf(why, why_max, "RT-LOADER: the command %s is not built", word);
    end_loader();
    return MON_RT_LOADER_STOP;
}
