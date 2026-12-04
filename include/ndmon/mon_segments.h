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
 * after a new start as on the real system. What a segment holds (the pages of the program) is not
 * kept yet: a program that attaches or jumps to a named segment stops by name in that call.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_SEGMENTS_H
#define NDMON_MON_SEGMENTS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The file in the SINTRAN root that keeps the table. */
#define MON_SEGMENTS_FILE "SEGMENTS.JSON"

/* Longest name kept. The longest names the NOTIS-DS installer gives are 7 characters (DSDS5SG,
 * DSBS5SG in DS-INSTALL-D:XCOM); the RT LOADER's own limit was not measured. */
#define MON_SEGMENT_NAME_MAX 16
#define MON_SEGMENTS_MAX 64
#define MON_REENTRANT_MAX 64
#define MON_SEGMENT_FILE_MAX 80

/* The first number LOAD-REENTRANT-SEGMENT and DUMP-PROGRAM-REENTRANT take when SEGMENTS.JSON gives
 * none: 132B, as on the lane-2 pack (see above and BUGS.md M64). */
#define MON_SEGMENT_FIRST_FREE_DEFAULT 0132

typedef struct MonSegment {
    char name[MON_SEGMENT_NAME_MAX + 1];
    unsigned number;
    char file[MON_SEGMENT_FILE_MAX];   /* the :PROG file it was loaded from, as typed */
} MonSegment;

typedef struct MonReentrant {
    char name[MON_SEGMENT_NAME_MAX + 1];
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
} MonSegmentTable;

/* The number of the segment called `name` (`len` characters, not ended by NUL), matched exactly;
 * -1 when no segment has that name. Reads SEGMENTS.JSON the first time in a SINTRAN root. */
int mon_segment_number(const char* name, size_t len);

/* Gives segment `number` the name, in memory only (a front end's or a test's table); 0, or -1 when
 * the table is full or the name too long. */
int mon_segment_set(const char* name, unsigned number);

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

#ifdef __cplusplus
}
#endif

#endif
