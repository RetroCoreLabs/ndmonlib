/*
 * mon_rt_brf.h - the RT LOADER's LOAD: BRF units put on a loader segment (mon_rt.h), with the
 * linking table of the load operation.
 *
 * Where the rules come from:
 *   - The BRF groups and what each one does: ND Relocating Loader ND-60.066.04 chapter 2, as
 *     written up in NDInsight SINTRAN/File-Formats/BRF-FILE-FORMAT.md and nd-lang src/brf/brf.h
 *     (the group shapes, the six-bit names, the checksum, relative words counting the unit's
 *     first word as 1).
 *   - The linking table (defined and referenced symbols, a list of reference addresses per
 *     symbol, a new element put first): SINTRAN III Real Time Loader System Documentation
 *     ND-60.072.02 sections 2.1 to 2.1.7 (NDInsight Reference-Manuals).
 *   - Measured on lane 2 (nd-lang docs/measurements/rt-brf-load-lane2-2026-12-06.md, run RTL2):
 *     CHATSV, CHATLIB, XMP-100-1-B02, MON-CALL-1B-A00 and PLANC-1BANK-I01 loaded in that order
 *     onto a new segment 134. WRITE-LOAD-ADDRESS after each LOAD: 0 0 0 before the first, then
 *     U.ADR 44200, 45432, 50571, 54104, 60103 with C.LADR one more each time (each file starts at
 *     the address after the last one loaded; the first at 0); WRITE-REFERENCES empty; the whole
 *     segment's words (OCTAL-DUMP) and the 124 defined symbols (WRITE-SYMBOLS), which
 *     test_rt_brf_real compares word for word with what is loaded here.
 *
 * A group, a case or a file shape not met in that run stops the load by name (-1, why says
 * which); nothing is guessed. Known stops: LC, STAMP and the groups not in the five files in a
 * loaded unit; an AFR onto a reference whose symbol is not yet defined (the RT loader keeps
 * references in its linking table, not in the loaded words as the BRF-LINKER does, and what it
 * does then was not measured); a REF to an RT program name (the manual gives it the RT
 * description address; not measured); a symbol defined twice; a bad checksum.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_RT_BRF_H
#define NDMON_MON_RT_BRF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Seven characters a BRF symbol has at most (six-bit code, 6 bytes after LONGF). */
#define MON_RT_SYMBOL_MAX 7

/* The words of a loader segment and its load addresses, as WRITE-LOAD-ADDRESS shows them. */
typedef struct MonRtImage {
    uint16_t* words;     /* 64K words once anything is loaded; NULL before */
    unsigned low;        /* L.ADR: the lowest address loaded (0 when nothing is) */
    unsigned high;       /* U.ADR: the highest address loaded (0 when nothing is) */
    unsigned next;       /* C.LADR: where the next file starts */
    int loaded;          /* 1 once a word was put on the segment */
} MonRtImage;

/* The linking table of one load operation (ND-60.072.02 section 2.1). */
typedef struct MonRtLink MonRtLink;

MonRtLink* mon_rt_link_new(void);
void mon_rt_link_free(MonRtLink* link);

/* 1 and *value when `name` is defined; 0 when it is only referenced; -1 when it is not there. */
int mon_rt_link_find(const MonRtLink* link, const char* name, unsigned* value);

/* The defined symbols, newest first (WRITE-SYMBOLS listed the last one defined first). index
 * past the end: NULL. */
const char* mon_rt_link_defined(const MonRtLink* link, size_t index, unsigned* value);

/* How many symbols are referenced and not defined (WRITE-REFERENCES lists them). */
size_t mon_rt_link_undefined_count(const MonRtLink* link);

/* What one LOAD found besides the words. */
typedef struct MonRtBrfResult {
    int has_main;                           /* a MAIN group was loaded */
    char main_name[MON_RT_SYMBOL_MAX + 1];  /* its symbol: the RT program's name */
    unsigned main_address;                  /* the load address at the MAIN group */
} MonRtBrfResult;

/* Loads one BRF file (`data`, `len` bytes) onto `image` at image->next, with `link` the load
 * operation's linking table. A unit with LIBR groups is loaded only when one of its LIBR
 * symbols is referenced and not defined at that moment; one pass through the file. On return
 * image->next is the address after the highest one loaded. 0; -1 with why (a stop by name: the
 * image and the table may hold part of the file). */
int mon_rt_brf_load(MonRtLink* link, MonRtImage* image, const uint8_t* data, size_t len,
                    MonRtBrfResult* result, char* why, size_t why_max);

/* Frees the words of an image and zeroes it. */
void mon_rt_image_free(MonRtImage* image);

#ifdef __cplusplus
}
#endif

#endif
