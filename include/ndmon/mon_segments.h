/*
 * mon_segments.h - the named segments and the reentrant subsystems of the emulated SINTRAN III.
 *
 * SINTRAN III keeps a name for a segment in its segment table and a list of reentrant subsystems
 * (name, start address, restart address, segment). The RT LOADER and the commands
 * LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT make them (ND-60.128.5 SINTRAN III Reference
 * Manual); MON 322B GetSegmentNo finds a segment by its name. Measured on lane 2 (SINTRAN III
 * VSX/500 L on nd100x, nd-lang docs/measurements/reentrant-segments-2026-12-04.md):
 *   - LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 DS1D, then DS2D, then DUMP-PROGRAM-REENTRANT
 *     NOTIS-DS (SYSTEM)NOTIS-DS-NO-D04 DSD, as SYSTEM: nothing printed; the segments were 132B,
 *     133B and 134B, the three lowest numbers of LIST-FREE-SEGMENTS from 132B on (32B, 33B and 34B
 *     were listed free too and were not taken: why is not known, BUGS.md M64);
 *   - LIST-REENTRANT then had NOTIS-DS, start 0B, restart 1B, segment 134B; LOAD-REENTRANT-SEGMENT
 *     adds no line there;
 *   - the names were there after a new start of SINTRAN (they live in the segment file), and 322B
 *     matched them exactly: 'ds1d' and 'S3CP ' found nothing (probes MONSG2, MONSG3).
 * The table lives in MonSystem and is kept in SEGMENTS.JSON in the SINTRAN root, so it is there
 * after a new start as on the real system.
 *
 * What a segment holds: its pages, as the segment file on the real disc holds them, in
 * SEGMENTS/<number in octal>.SEG in the SINTRAN root (big-endian words, whole pages of 1024 words).
 * Measured on lane 2 (the three commands above as SYSTEM, then ndtool --export-segment; nd-lang
 * docs/measurements/reentrant-segments-2026-12-04.md section 4):
 *   - Bank 1 of the :PROG (file words from byte 512 on) from segment page 0; a two-bank :PROG
 *     (DUMP-PROGRAM-REENTRANT of NOTIS-DS-NO-D04) has its Bank 2 from segment page 100B, Bank 2's
 *     virtual 0 there (page 100B all 0, Bank 2 starting at virtual 2000B on page 101B). The same
 *     when Bank 1 is shorter than 64 pages: the pages after it up to 77B are all 0, and the segment
 *     ends with Bank 2's last page (2026-12-09: WP-PRM-M08 78 pages, TF-MAIN-N09 128, WP-PRINT-N09
 *     125, nd-lang docs/measurements/reentrant-segments-short-bank1-2026-12-09.md);
 *   - the words after a bank's last word up to the end of its page are what the loader's buffer
 *     held there: the bank is moved through a buffer of 140000B words (48 pages), each piece from
 *     buffer word 0 (a bank whose first address is not on a page from buffer word first AND
 *     1777B: TF-MAIN-N09's Bank 2 from 073000B, so segment words 272000B-272777B are buffer words
 *     0-777B), and whole pages are written. DS1D (56333 words): its last 1011 words of page
 *     are its own words 140000B earlier; DS2D (42678 words, loaded next): its 330 are DS1D's words
 *     at the same addresses; DSD Bank 1 (65217): 140000B earlier; DSD Bank 2 (virtual 2000B on, 78
 *     words): Bank 1's words at buffer address (virtual - 2000B). The buffer's place in the RT
 *     LOADER is not carved; the rule is read from these four cases. What the buffer holds before
 *     the first load after a start is not known: a load that needs such a word stops by name;
 *   - the segment table entry: LOGAD 000100B (page table 1, page 0) and SGSTA 160000B for all three
 *     (ndtool --segments -v).
 * MON 323B SegmentOverlay maps these pages into the program's page tables (mon_323B).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_SEGMENTS_H
#define NDMON_MON_SEGMENTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The file in the SINTRAN root that keeps the table. */
#define MON_SEGMENTS_FILE "SEGMENTS.JSON"

/* Longest name kept. The longest names the NOTIS-DS installer gives are 7 characters (DSDS5SG,
 * DSBS5SG in DS-INSTALL-D:XCOM); the RT LOADER's own limit was not measured. */
#define MON_SEGMENT_NAME_MAX 16
/* Longest reentrant subsystem name: 17 characters. Lane 2, DUMP-PROGRAM-REENTRANT: NOTIS-CALC-SW-D03 (17, the NOTIS
 * load mode file NCALC-DMP-SW-D03) was listed; NOTIS-CALC-SW-D03X (18) gave CR LF "TOO LONG SUBSYSTEM NAME" CR LF CR LF
 * and nothing was made (nd-lang docs/measurements/notis-load-lines-lane2-2026-12-13.md, run NTS). */
#define MON_REENTRANT_NAME_MAX 17
/* SGMAX (DPIT 004015B): the highest segment number SINTRAN III's segment table has, 3261B (1713) on the live L07
 * system (NDInsight SINTRAN/OS/22-READING-RT-AND-SEGMENT-TABLES-FROM-MEMORY.md 3.1; set at the start from the table's
 * size, PH-P2-OPPSTART 055501 "A-1=:SGMAX"). Numbers 0 to SGMAX, so at most SGMAX + 1 segments. The lane-2 pack
 * wp1w-dsid-rg names 111. */
#define MON_SEGMENT_NUMBER_MAX 03261u
#define MON_SEGMENTS_MAX (MON_SEGMENT_NUMBER_MAX + 1u)
/* A lookup's answer while SEGMENTS.JSON could not be taken whole: mon_segments_problem() says why. */
#define MON_SEGMENT_TABLE_NOT_READ (-2)
#define MON_REENTRANT_MAX 64
#define MON_SEGMENT_FILE_MAX 80

/* The first number LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT take when SEGMENTS.JSON gives
 * none: 132B, as on the lane-2 pack (see above and BUGS.md M64). */
#define MON_SEGMENT_FIRST_FREE_DEFAULT 0132

/* The folder in the SINTRAN root that holds the segments' pages. */
#define MON_SEGMENTS_PAGES_DIR "SEGMENTS"
#define MON_SEGMENT_PAGE_WORDS 1024u
/* The most pages a segment of LOAD-REENTRANT-SEGMENT / DUMP-PROGRAM-REENTRANT has: two banks of
 * 64 pages (page table 1 and page table 2). */
#define MON_SEGMENT_PAGES_MAX 128u
/* The loader's buffer (measured, see above): 140000B words, 48 pages. */
#define MON_SEGMENT_LOAD_BUFFER_WORDS 0140000u
/* The segment table words of a segment the two commands made (lane 2, all three segments). */
#define MON_SEGMENT_LOGAD_LOADED 0100u
#define MON_SEGMENT_SGSTA_LOADED 0160000u

typedef struct MonSegment {
    char name[MON_SEGMENT_NAME_MAX + 1];
    unsigned number;
    char file[MON_SEGMENT_FILE_MAX];   /* the :PROG file it was loaded from, as typed */
    unsigned pages;                    /* pages in SEGMENTS/<number>.SEG; 0: none kept */
    unsigned logad;                    /* segment table LOGAD: page table << 6 | first page */
    unsigned sgsta;                    /* segment table SGSTA: the protect bits of its pages */
} MonSegment;

typedef struct MonReentrant {
    char name[MON_REENTRANT_NAME_MAX + 1];
    unsigned start;
    unsigned restart;
    unsigned segment;
} MonReentrant;

typedef struct MonSegmentTable {
    char root[256];   /* the SINTRAN root the table was read from; "" when not read */
    unsigned first_free;
    MonSegment segments[MON_SEGMENTS_MAX];
    size_t segment_count;
    MonReentrant reentrant[MON_REENTRANT_MAX];
    size_t reentrant_count;
    char problem[200];   /* why SEGMENTS.JSON was not taken whole; "" when it was */
    /* The loader's buffer and which of its words are known (set by a load since the start). */
    uint16_t load_buffer[MON_SEGMENT_LOAD_BUFFER_WORDS];
    uint8_t load_known[MON_SEGMENT_LOAD_BUFFER_WORDS / 8u];
} MonSegmentTable;

/* The number of the segment called `name` (`len` characters, not ended by NUL), matched exactly;
 * -1 when no segment has that name. Reads SEGMENTS.JSON the first time in a SINTRAN root. */
int mon_segment_number(const char* name, size_t len);

/* The same, the name compared the way SINTRAN III's GetSegmentNo (322B) compares it: each character AND 77B, base 64,
 * at most 8 characters, so bytes 0 in front add nothing (nd-lang probes MONSG4, MONSG5 on lane 2). A name of more than
 * 8 characters is matched exactly (only one such case was measured: three words 0 before 'S3CP', not found). */
int mon_segment_number_sixbit(const char* name, size_t len);

/* Gives segment `number` the name, in memory only (a front end's or a test's table); 0, or -1 when
 * the table is full or the name too long. */
int mon_segment_set(const char* name, unsigned number);

/* Why SEGMENTS.JSON could not be taken whole (more segments than SGMAX allows, a number past SGMAX, a name too long,
 * too many reentrant subsystems); NULL when it was. While it is set every lookup answers MON_SEGMENT_TABLE_NOT_READ. */
const char* mon_segments_problem(void);

/* Forgets the table in memory; the next lookup reads SEGMENTS.JSON again (a new start). */
void mon_segments_forget(void);

/* The reentrant subsystem at `index` in the order made; NULL past the end. */
const MonReentrant* mon_reentrant_at(size_t index);

/* LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT once their parameters are checked: the name
 * gets the lowest free number from first_free on, and (dump) the subsystem a line in the list with
 * start 0B and restart 1B. SEGMENTS.JSON is written. 0 and the number in *number; -1 and why set
 * when it cannot be done (the table full, SEGMENTS.JSON not written). */
int mon_segment_load(const char* name, const char* file, unsigned* number, char* why, size_t why_max);
int mon_segment_dump_program(const char* subsystem, const char* name, const char* file, unsigned* number,
                             char* why, size_t why_max);

/* DUMP-REENTRANT from a :BPUN (mon_segments.c has the lane-2 rules): the pages from the block's first page to its last,
 * through the loader's buffer, a segment called `name` ("" for none) and the subsystem with start and restart as
 * given (177777B for -1). 0 and the number in *number; -1 and why set. */
int mon_segment_dump_binary(const char* subsystem, unsigned start, unsigned restart, const char* file, const char* name,
                            unsigned* number, char* why, size_t why_max);

/* DEFINE-REENTRANT-PROGRAM: one more name in the list on a segment there, with its own start and restart (lane 2,
 * nd-lang docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md: LIST-SYSTEMS 2 3 CCT was listed 2B 3B
 * on CCT's segment). SEGMENTS.JSON is written. 0, or -1 with why set. */
int mon_reentrant_define(const char* name, unsigned start, unsigned restart, unsigned segment, char* why,
                         size_t why_max);

/* DELETE-REENTRANT of a name in the list: every name on its segment and the segment's name go (lane 2, same page:
 * DELETE-REENTRANT LIST-SYSTEMS took CONNECT-TO and the segment name CCT off with it; CCT was free for the next
 * DUMP-PROGRAM-REENTRANT, which got the same number). SEGMENTS.JSON is written. 0, or -1 with why set. */
int mon_reentrant_delete(const char* name, char* why, size_t why_max);

/* The RT LOADER's CLEAR-SEGMENT of a reentrant segment answered YES: its pages are gone, its name and the subsystem
 * names on it stay (lane 2, nd-lang docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, run S99C).
 * SEGMENTS.JSON is written. 0, or -1 with why set. */
int mon_segment_clear(unsigned number, char* why, size_t why_max);

/* The RT LOADER's DELETE-SEGMENT-NAME of a reentrant segment: the segment's name goes, printed nothing; the subsystem
 * names on its number stay listed (lane 2, same page, run S99C: CONNECT-TO then gave ERROR 16 SEGMENT NOT LOADED).
 * SEGMENTS.JSON is written. 0, or -1 with why set. */
int mon_segment_delete_name(unsigned number, char* why, size_t why_max);

/* The first number LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT look from (first_free of SEGMENTS.JSON). */
unsigned mon_segment_first_free(void);

/* The segment with that number; NULL when the table has none. */
const MonSegment* mon_segment_by_number(unsigned number);

/* The pages of segment `number` (seg->pages * 1024 words, in memory the caller frees). 0, or -1
 * with why set (no such segment, no pages kept, the file not read). */
int mon_segment_pages(unsigned number, uint16_t** words, const MonSegment** seg, char* why, size_t why_max);

#ifdef __cplusplus
}
#endif

#endif
