/*
 * mon_segments.c - the named segments and the reentrant subsystems (mon_segments.h), kept in
 * MonSystem and in SEGMENTS.JSON in the SINTRAN root.
 *
 * SEGMENTS.JSON:
 *   {"first_free": 90,
 *    "segments":  [{"name": "DS1D", "number": 90, "file": "(SYSTEM)DS-SEG1-D04"}, ...],
 *    "reentrant": [{"name": "NOTIS-DS", "start": 0, "restart": 1, "segment": 92}, ...]}
 * Numbers are written in decimal, as JSON has it (90 = 132B).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_segments.h"
#include "mon_rt.h"        /* mon_rt_segment: the RT loader's segments share the numbers */
#include "mon_host_files.h" /* the host's file entry */
#include "mon_session.h"
#include "mon_xat.h"   /* mon_json_load_file, mon_json_save_file */
#include "cJSON.h"
#include "mon_file_table.h"
#include "mon_path.h"

#include <stdlib.h>

#include <stdio.h>
#include <string.h>

static MonSegmentTable* table(void) {
    return &mon_system()->segment_table;
}

static void copy(char* dst, size_t size, const char* src) {
    size_t n = strlen(src);
    if (n >= size) n = size - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void file_path(char* path, size_t size) {
    snprintf(path, size, "%s/" MON_SEGMENTS_FILE, mon_system()->sintran_root);
}

static unsigned json_number(const cJSON* o, const char* key, unsigned fallback) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0.0 || v->valuedouble > 65535.0) return fallback;
    return (unsigned)v->valuedouble;
}

static const char* json_text(const cJSON* o, const char* key) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

/* The table of the present SINTRAN root, read from SEGMENTS.JSON the first time. */
static MonSegmentTable* ready(void) {
    MonSegmentTable* t = table();
    const char* root = mon_system()->sintran_root;
    char path[sizeof mon_system()->sintran_root + 32];
    cJSON* doc;
    const cJSON* e;
    if (t->root[0] && strcmp(t->root, root) == 0) return t;
    memset(t, 0, sizeof *t);
    /* The loader's buffer after a start holds 0 in every word: lane 2, the first load after the boot, WPPRMM (85 words
     * after Bank 1) and WPNOM (21 words after Bank 1, 162 after Bank 2) read 0 there (nd-lang
     * docs/measurements/reentrant-segments-short-bank1-2026-12-09.md, reentrant-subsystem-start-2026-12-09.md). */
    memset(t->load_known, 0xFF, sizeof t->load_known);
    copy(t->root, sizeof t->root, root);
    t->first_free = MON_SEGMENT_FIRST_FREE_DEFAULT;
    file_path(path, sizeof path);
    doc = mon_json_load_file(path, NULL);
    if (!doc) return t;
    t->first_free = json_number(doc, "first_free", MON_SEGMENT_FIRST_FREE_DEFAULT);
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "segments")) {
        const char* name = json_text(e, "name");
        /* an empty name: a segment of DUMP-REENTRANT with no name typed */
        const unsigned number = json_number(e, "number", 0u);
        if (t->problem[0]) break;
        if (t->segment_count >= MON_SEGMENTS_MAX)
            snprintf(t->problem, sizeof t->problem, "%s holds more than %u segments, more than SINTRAN III's segment "
                     "table (SGMAX %oB)", MON_SEGMENTS_FILE, (unsigned)MON_SEGMENTS_MAX, MON_SEGMENT_NUMBER_MAX);
        else if (number > MON_SEGMENT_NUMBER_MAX)
            snprintf(t->problem, sizeof t->problem, "%s gives segment %s the number %oB, past SGMAX %oB",
                     MON_SEGMENTS_FILE, name, number, MON_SEGMENT_NUMBER_MAX);
        else if (strlen(name) > MON_SEGMENT_NAME_MAX)
            snprintf(t->problem, sizeof t->problem, "%s has a segment name longer than %d characters (not measured)",
                     MON_SEGMENTS_FILE, MON_SEGMENT_NAME_MAX);
        if (t->problem[0]) break;
        MonSegment* s = &t->segments[t->segment_count++];
        copy(s->name, sizeof s->name, name);
        s->number = number;
        copy(s->file, sizeof s->file, json_text(e, "file"));
        s->pages = json_number(e, "pages", 0u);
        s->logad = json_number(e, "logad", 0u);
        s->sgsta = json_number(e, "sgsta", 0u);
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "reentrant")) {
        const char* name = json_text(e, "name");
        if (t->problem[0]) break;
        if (t->reentrant_count >= MON_REENTRANT_MAX || !name[0] || strlen(name) > MON_REENTRANT_NAME_MAX) {
            snprintf(t->problem, sizeof t->problem, "%s has more than %d reentrant subsystems, one with no name or "
                     "one with a name longer than %d characters (not measured)", MON_SEGMENTS_FILE, MON_REENTRANT_MAX,
                     MON_REENTRANT_NAME_MAX);
            break;
        }
        MonReentrant* r = &t->reentrant[t->reentrant_count++];
        copy(r->name, sizeof r->name, name);
        r->start = json_number(e, "start", 0u);
        r->restart = json_number(e, "restart", 0u);
        r->segment = json_number(e, "segment", 0u);
    }
    cJSON_Delete(doc);
    return t;
}

/* Writes the table to SEGMENTS.JSON in one step; 1 when written. */
static int save(const MonSegmentTable* t) {
    if (t->problem[0]) return 0;   /* never write back a table that was not read whole */
    char path[sizeof mon_system()->sintran_root + 32];
    char tmp[sizeof path + 8];
    cJSON* doc = cJSON_CreateObject();
    cJSON* segs = cJSON_AddArrayToObject(doc, "segments");
    cJSON* reent = cJSON_AddArrayToObject(doc, "reentrant");
    int ok;
    cJSON_AddNumberToObject(doc, "first_free", t->first_free);
    for (size_t i = 0; i < t->segment_count; i++) {
        cJSON* e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "name", t->segments[i].name);
        cJSON_AddNumberToObject(e, "number", t->segments[i].number);
        cJSON_AddStringToObject(e, "file", t->segments[i].file);
        if (t->segments[i].pages) {
            cJSON_AddNumberToObject(e, "pages", t->segments[i].pages);
            cJSON_AddNumberToObject(e, "logad", t->segments[i].logad);
            cJSON_AddNumberToObject(e, "sgsta", t->segments[i].sgsta);
        }
        cJSON_AddItemToArray(segs, e);
    }
    for (size_t i = 0; i < t->reentrant_count; i++) {
        cJSON* e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "name", t->reentrant[i].name);
        cJSON_AddNumberToObject(e, "start", t->reentrant[i].start);
        cJSON_AddNumberToObject(e, "restart", t->reentrant[i].restart);
        cJSON_AddNumberToObject(e, "segment", t->reentrant[i].segment);
        cJSON_AddItemToArray(reent, e);
    }
    file_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    ok = mon_json_save_file(path, tmp, doc);
    cJSON_Delete(doc);
    return ok;
}

const char* mon_segments_problem(void) {
    const MonSegmentTable* t = ready();
    return t->problem[0] ? t->problem : NULL;
}

int mon_segment_number(const char* name, size_t len) {
    const MonSegmentTable* t = ready();
    if (t->problem[0]) return MON_SEGMENT_TABLE_NOT_READ;
    if (len == 0u) return -1;   /* a segment DUMP-REENTRANT made with no name has none: no name finds it */
    for (size_t i = 0; i < t->segment_count; i++) {
        if (strlen(t->segments[i].name) == len && memcmp(t->segments[i].name, name, len) == 0)
            return (int)t->segments[i].number;
    }
    return -1;
}

/* The name as the RT loader's "DEFINED SEGMENT NAME" record keeps it (NDInsight SINTRAN/OS/11): each character AND
 * 77B, right-justified base 64, in three words (at most 8 characters). -1 when longer. */
static int64_t sixbit_value(const char* name, size_t len) {
    if (len > 8u) return -1;
    int64_t v = 0;
    for (size_t i = 0; i < len; i++) v = (v << 6) | ((unsigned char)name[i] & 077u);
    return v;
}

/* SINTRAN III's own named segments, as LIST-SEGMENT-NAMES (RT LOADER) printed them on lane 2, SINTRAN III VSX/500 L
 * (nd-lang docs/measurements/test-content-lane2-2026-12-17.md section 7), in its order. Two numbers carry two names
 * each (76B: S3XMSGP and S3XMK; 77B: S3XMSGD and S3XROU), as printed. Read only when the root's table has no such
 * name. */
static const struct {
    const char* name;
    unsigned number;
} k_sintran_segments[] = {
    {"S3IMAGE", 02u},
    {"S3CP", 03u},
    {"S3RTL", 04u},
    {"S3ERRS", 05u},
    {"S3FS", 06u},
    {"S3DMAC", 07u},
    {"S3RTFIL", 010u},
    {"S3ERRL", 011u},
    {"S3SFS", 012u},
    {"S3SCP", 013u},
    {"S3ERRP", 014u},
    {"S3BFLY", 015u},
    {"S3SRPIT", 016u},
    {"S3SMPIT", 017u},
    {"S3SDT5", 020u},
    {"S3NMS5", 021u},
    {"S3RFAC", 022u},
    {"S3DPIT", 023u},
    {"S3SSGT", 024u},
    {"S3IRPIT", 025u},
    {"S3IMPIT", 026u},
    {"S3ISGT", 027u},
    {"S3SM5", 030u},
    {"S3SSPD", 031u},
    {"S3RTACC", 032u},
    {"S3XMSGP", 076u},
    {"S3XMSGD", 077u},
    {"S3MPIT", 035u},
    {"S3TAD", 036u},
    {"S3RTD", 037u},
    {"S3FUDRT", 040u},
    {"S3IMED", 041u},
    {"S3ED", 042u},
    {"S3PATCH", 043u},
    {"S3IDPIT", 044u},
    {"S3ISYS", 045u},
    {"S3S5PIT", 046u},
    {"S3RPIT", 047u},
    {"S3I5PIT", 050u},
    {"S35PIT", 051u},
    {"S3SAVE", 052u},
    {"S3SDPIT", 053u},
    {"S3SSYS", 054u},
    {"S3SERRP", 055u},
    {"S3SRTC", 056u},
    {"S3SRTD", 057u},
    {"S3SECOM", 060u},
    {"S3IECOM", 061u},
    {"S3SSM5", 062u},
    {"S3MEMTF", 063u},
    {"S3ECOM", 064u},
    {"S3SIPIT", 065u},
    {"S3IIPIT", 066u},
    {"S3IPIT", 067u},
    {"S3SSM", 070u},
    {"S3SM", 071u},
    {"S3SDMWD", 072u},
    {"S3IDMWD", 073u},
    {"S3SXMK", 074u},
    {"S3SXROU", 075u},
    {"S3XMK", 076u},
    {"S3XROU", 077u},
    {"S3SDNAM", 0100u},
    {"S3DNAM", 0101u},
    {"S3SXMFI", 0102u},
    {"S3XMFI", 0103u},
    {"S3SNKSE", 0104u},
    {"S3INKSE", 0105u},
    {"S3SNKNA", 0106u},
    {"S3INKNA", 0107u},
    {"S3SU110", 0110u},
    {"S3IU110", 0111u},
    {"S3SU120", 0112u},
    {"S3IU120", 0113u},
    {"S3SERWC", 0114u},
    {"S3IERWC", 0115u},
    {"S3SERWD", 0116u},
    {"S3IERWD", 0117u},
    {"S3SPRMA", 0120u},
    {"S3IPRMA", 0121u},
    {"S3SEVMS", 0122u},
    {"S3IEVMS", 0123u},
    {"S3SBOPC", 0124u},
    {"S3IBOPC", 0125u},
    {"S3SMTSE", 0126u},
    {"S3IMTSE", 0127u},
    {"DMASEG", 0131u},
};

int mon_segment_number_sixbit(const char* name, size_t len) {
    const int64_t want = sixbit_value(name, len);
    if (want < 0) return mon_segment_number(name, len); /* more than 8 characters: matched exactly, as before */
    if (want == 0) return -1;                           /* no characters: a name no segment has (MONSG 4, MONSG4 4) */
    const MonSegmentTable* t = ready();
    if (t->problem[0]) return MON_SEGMENT_TABLE_NOT_READ;
    for (size_t i = 0; i < t->segment_count; i++) {
        const size_t n = strlen(t->segments[i].name);
        if (n > 0u && sixbit_value(t->segments[i].name, n) == want) return (int)t->segments[i].number;
    }
    for (size_t i = 0; i < sizeof k_sintran_segments / sizeof k_sintran_segments[0]; i++) {
        const char* s = k_sintran_segments[i].name;
        if (sixbit_value(s, strlen(s)) == want) return (int)k_sintran_segments[i].number;
    }
    return -1;
}

/* A number a named segment has, or an RT-loader segment (mon_rt.h): SINTRAN keeps one segment table, so the two
 * kinds never share a number (sintranx m32 gave UE-MENU-C 213B, an RT-loader segment's number; the NOTIS lane's
 * notis-lane-2026-12-23.md, sue9). */
static bool number_used(const MonSegmentTable* t, unsigned n) {
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number == n) return true;
    return mon_rt_segment(n) != NULL;
}

static int add(MonSegmentTable* t, const char* name, unsigned number, const char* file) {
    if (t->segment_count >= MON_SEGMENTS_MAX || strlen(name) > MON_SEGMENT_NAME_MAX) return -1;
    MonSegment* s = &t->segments[t->segment_count++];
    copy(s->name, sizeof s->name, name);
    s->number = number;
    copy(s->file, sizeof s->file, file ? file : "");
    return 0;
}

int mon_segment_set(const char* name, unsigned number) {
    return add(ready(), name, number, NULL);
}

void mon_segments_forget(void) {
    memset(table(), 0, sizeof *table());
}

const MonReentrant* mon_reentrant_at(size_t index) {
    const MonSegmentTable* t = ready();
    return index < t->reentrant_count ? &t->reentrant[index] : NULL;
}

static int no(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return -1;
}

/* ---- the pages of a segment (mon_segments.h: measured on lane 2) ---- */

#define PAGE MON_SEGMENT_PAGE_WORDS
#define BUFW MON_SEGMENT_LOAD_BUFFER_WORDS

static unsigned word_at(const uint8_t* p, size_t n, size_t byte) {
    return byte + 1u < n ? (unsigned)((p[byte] << 8) | p[byte + 1u]) : 0u;
}

/* One bank through the loader's buffer: `count` file words from byte `from`, onto the segment from
 * page `page0`. Each piece of at most BUFW words goes to buffer word 0 on, except that a bank whose
 * first address is not on a page goes in from buffer word `skip` (first address AND 1777B), so the
 * words below it in its first page are what the buffer held (lane 2, TF-MAIN-N09: Bank 2 from 073000B,
 * nd-lang docs/measurements/reentrant-segments-short-bank1-2026-12-09.md). The piece's whole pages are
 * written, the words past it being what the buffer held. A bank not on a page that needs more than one piece: its
 * first piece is the BUFW - skip words from buffer word skip on, every later piece BUFW words from buffer word 0 on
 * the page after (lane 2, IR-UPDATE-SW-G03: Bank 2 from 005000B, 62332 words, every one of the segment's 128 pages
 * equal to this rule; with every piece from word skip, 508 words differed; nd-lang
 * docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md, run NTS). The same buffer carries a :BPUN block of
 * DUMP-REENTRANT (run SHB: the words of DRA's page outside its block were COS-CONN-TO-E02's, loaded just before).
 * 0, or -1 with why. */
static int bank_through_buffer(MonSegmentTable* t, const uint8_t* p, size_t n, size_t from, unsigned count,
                               unsigned skip, uint16_t* seg, unsigned page0, char* why, size_t why_max) {
    /* at: the bank word the piece starts with; s: the buffer word it goes to; off: the segment word of buffer word 0 */
    for (unsigned at = 0, s = skip; at < count; s = 0) {
        const unsigned len = count - at < BUFW - s ? count - at : BUFW - s;
        const unsigned pages = (s + len + PAGE - 1u) / PAGE;
        const size_t off = (size_t)page0 * PAGE + skip + at - s;
        for (unsigned i = 0; i < len; i++) {
            t->load_buffer[s + i] = (uint16_t)word_at(p, n, from + 2u * (size_t)(at + i));
            t->load_known[(s + i) / 8u] |= (uint8_t)(1u << ((s + i) % 8u));
        }
        for (unsigned i = 0; i < pages * PAGE; i++) {
            if (!(t->load_known[i / 8u] & (1u << (i % 8u)))) {
                if (why && why_max)
                    snprintf(why, why_max, "the loader's buffer word %oB before any load since the start "
                                           "(the words after the file's end; not known)", i);
                return -1;
            }
            seg[off + i] = t->load_buffer[i];
        }
        at += len;
    }
    return 0;
}

/* Builds the pages of `file` (a :PROG of the logged-in user, as typed); *pages and the words in
 * memory the caller frees. 0, or -1 with why. */
static int build_pages(MonSegmentTable* t, const char* file, uint16_t** out, unsigned* out_pages, char* why,
                       size_t why_max) {
    char path[MON_ROOT_PATH_MAX + 128];
    uint8_t* p = NULL;
    size_t n = 0;
    *out = NULL;
    /* A file of another user is read when its access gives the logged-in user R, SYSTEM too (lane 2, nd-lang
     * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md); the command checked that before. */
    if (mon_file_host_path_read(file, "PROG", path, sizeof path, why, why_max) != 0)
        return no(why, why_max, "the :PROG file was not found (not measured)");
    if (mon_file_host_load(path, 8u * 1024u * 1024u, &p, &n) != 0 || n < 512u) {
        free(p);
        return no(why, why_max, "the :PROG file is shorter than its header (not measured)");
    }
    const unsigned f1 = word_at(p, n, 4), l1 = word_at(p, n, 6), f2 = word_at(p, n, 8), l2 = word_at(p, n, 10);
    /* Bank 2 only when Last >= First and word 6 is 0 (nd100x load_prog.c, from SINTRAN's loader). */
    const int two = l2 >= f2 && word_at(p, n, 12) == 0u;
    const unsigned c1 = l1 >= f1 ? l1 - f1 + 1u : 0u;
    const unsigned p1 = (c1 + PAGE - 1u) / PAGE;
    const unsigned c2 = two ? l2 - f2 + 1u : 0u;
    unsigned pages = p1;
    if (f1 != 0u || c1 == 0u) {
        free(p);
        return no(why, why_max, "a :PROG whose Bank 1 does not start at 0 (not measured)");
    }
    /* A two-bank :PROG: Bank 2 from segment page 100B + its first address, whatever Bank 1's length; the
     * pages after Bank 1 up to 77B and Bank 2's pages below its first are 0 (lane 2: DSD, Bank 1 64
     * pages; WP-PRM-M08 30, TF-MAIN-N09 61, WP-PRINT-N09 1 page: 78, 128 and 125 pages, nd-lang
     * docs/measurements/reentrant-segments-short-bank1-2026-12-09.md). */
    if (two) pages = 0100u + (f2 + c2 + PAGE - 1u) / PAGE;
    if (pages > MON_SEGMENT_PAGES_MAX || (size_t)512u + 2u * c1 > n) {
        free(p);
        return no(why, why_max, "the :PROG file is shorter than its banks (not measured)");
    }
    uint16_t* seg = calloc((size_t)pages * PAGE, sizeof *seg);  /* Bank 2's pages below its first: 0 */
    if (!seg) {
        free(p);
        return no(why, why_max, "no memory for the segment's pages");
    }
    int r = bank_through_buffer(t, p, n, 512u, c1, 0u, seg, 0u, why, why_max);
    /* Bank 2 from byte 0x20200 (nd100x load_prog.c, measured), onto segment page 100B + its first page */
    if (r == 0 && two)
        r = bank_through_buffer(t, p, n, 0x20200u, c2, f2 % PAGE, seg, 0100u + f2 / PAGE, why, why_max);
    free(p);
    if (r != 0) {
        free(seg);
        return -1;
    }
    *out = seg;
    *out_pages = pages;
    return 0;
}

static void pages_path(char* path, size_t size, unsigned number) {
    snprintf(path, size, "%s/" MON_SEGMENTS_PAGES_DIR "/%o.SEG", mon_system()->sintran_root, number);
}

/* Writes the pages as big-endian words; 1 when written. */
static int save_pages(unsigned number, const uint16_t* seg, unsigned pages) {
    char dir[MON_ROOT_PATH_MAX + 32];
    char path[MON_ROOT_PATH_MAX + 64];
    snprintf(dir, sizeof dir, "%s/" MON_SEGMENTS_PAGES_DIR, mon_system()->sintran_root);
    if (mon_ensure_directory(dir) != 0) return 0;
    pages_path(path, sizeof path, number);
    MonHostFile* f = NULL;
    if (mon_hf_open(path, "wb", &f) != 0) return 0;
    int ok = 1;
    uint64_t at = 0;
    for (size_t i = 0; i < (size_t)pages * PAGE && ok; i++) {
        const uint8_t b[2] = {(uint8_t)(seg[i] >> 8), (uint8_t)seg[i]};
        ok = mon_hf_pwrite(f, at, b, 2) == 2;
        at += 2;
    }
    return mon_hf_close(f) == 0 && ok;
}

int mon_segment_load(const char* name, const char* file, unsigned* number, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    unsigned n = t->first_free;
    uint16_t* seg = NULL;
    unsigned pages = 0;
    while (n < 0177777u && number_used(t, n)) n++;
    if (t->segment_count >= MON_SEGMENTS_MAX) return no(why, why_max, "the segment table is full");
    if (build_pages(t, file, &seg, &pages, why, why_max) != 0) return -1;
    const int written = save_pages(n, seg, pages);
    free(seg);
    if (!written) return no(why, why_max, "the segment's pages could not be written");
    if (add(t, name, n, file) != 0) return no(why, why_max, "the segment table is full");
    MonSegment* s = &t->segments[t->segment_count - 1u];
    s->pages = pages;
    s->logad = MON_SEGMENT_LOGAD_LOADED;
    s->sgsta = MON_SEGMENT_SGSTA_LOADED;
    if (!save(t)) {
        t->segment_count--;
        return no(why, why_max, "SEGMENTS.JSON could not be written");
    }
    if (number) *number = n;
    return 0;
}

int mon_segment_dump_program(const char* subsystem, const char* name, const char* file, unsigned* number,
                             char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    unsigned n;
    if (t->reentrant_count >= MON_REENTRANT_MAX || strlen(subsystem) > MON_REENTRANT_NAME_MAX)
        return no(why, why_max, "the reentrant list is full, or the name is too long");
    /* START and RESTART are the :PROG header's words 0 and 1 (nd100x load_prog.c reads them as start and restart).
     * Lane 2 (nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md section 5): REGSUB from PREGSA,
     * header 0B 0B, was listed 0B 0B; WP-MAIN-NO-M08, OEB-FIRE1-A00, PG-BATCH-1-K66 and NOTIS-DS-NO-D04, header
     * 0B 1B, were listed 0B 1B. Read before the load, which checks the file the same way. */
    char path[MON_ROOT_PATH_MAX + 128];
    uint8_t* p = NULL;
    size_t len = 0;
    /* A file of another user is read when its access gives the logged-in user R, SYSTEM too (lane 2, nd-lang
     * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md); the command checked that before. */
    if (mon_file_host_path_read(file, "PROG", path, sizeof path, why, why_max) != 0)
        return no(why, why_max, "the :PROG file was not found (not measured)");
    if (mon_file_host_load(path, 8u * 1024u * 1024u, &p, &len) != 0 || len < 4u) {
        free(p);
        return no(why, why_max, "the :PROG file is shorter than its header (not measured)");
    }
    const unsigned start = word_at(p, len, 0), restart = word_at(p, len, 2);
    free(p);
    if (mon_segment_load(name, file, &n, why, why_max) != 0) return -1;
    MonReentrant* r = &t->reentrant[t->reentrant_count++];
    copy(r->name, sizeof r->name, subsystem);
    r->start = start;
    r->restart = restart;
    r->segment = n;
    if (!save(t)) {
        t->reentrant_count--;
        return no(why, why_max, "SEGMENTS.JSON could not be written");
    }
    if (number) *number = n;
    return 0;
}

/* DUMP-REENTRANT from a :BPUN, measured on lane 2 as SYSTEM (nd-lang docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md,
 * runs DRB, NTS, SHB, probes of tools/image/nd100-probes/make-dump-reentrant-bpun.py; segments read with ndtool
 * --export-segment):
 *  - the segment holds the pages from the block's first page to its last one, no more: DRA (002100B-002111B) one page
 *    based 002000B, LOGAD 101B; DRH (012345B-012347B) one page based 012000B, LOGAD 105B; DRC (003770B-004007B) two
 *    pages from 002000B; BACKUP-SYSTEM-B (0, 65536 words) 64 pages;
 *  - the block goes through the RT LOADER's buffer (the one of DUMP-PROGRAM-REENTRANT, bank_through_buffer) from buffer
 *    word (first address AND 1777B), and whole pages are written: words of those pages outside the block are what the
 *    buffer held, never the terminal's memory (DRF, 055555B in pages 0-1 by PLACE-BINARY, showed nowhere);
 *  - no segment name typed: the segment has none ("-" in ndtool's list) and is not found by name;
 *  - the start and restart are kept as typed, -1 as 177777B (LIST-REENTRANT 177777B 177777B).
 * Only the block after '!' is read: the preamble is not used (where a start -1 starts was not measured). A count word
 * of 0 is 65536 words, as LOAD-BINARY reads it (mon_binary.c). */
int mon_segment_dump_binary(const char* subsystem, unsigned start, unsigned restart, const char* file, const char* name,
                            unsigned* number, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    char path[MON_ROOT_PATH_MAX + 128];
    uint8_t* p = NULL;
    size_t len = 0, at = 0;
    unsigned n = t->first_free;
    if (t->reentrant_count >= MON_REENTRANT_MAX || strlen(subsystem) > MON_REENTRANT_NAME_MAX)
        return no(why, why_max, "the reentrant list is full, or the name is too long");
    if (t->segment_count >= MON_SEGMENTS_MAX) return no(why, why_max, "the segment table is full");
    if (mon_file_host_path_read(file, "BPUN", path, sizeof path, why, why_max) != 0)
        return no(why, why_max, "the :BPUN file was not found (not measured)");
    if (mon_file_host_load(path, 1u << 20, &p, &len) != 0)
        return no(why, why_max, "a :BPUN file the file layer could not read");
    while (at < len && (p[at] & 0177u) != '!') at++;
    if (at + 5u > len) {
        free(p);
        return no(why, why_max, "a :BPUN with no block after '!' (not measured)");
    }
    const unsigned address = word_at(p, len, at + 1u), count_word = word_at(p, len, at + 3u);
    const unsigned count = count_word ? count_word : 0200000u;
    const size_t first = at + 5u;
    if (first + 2u * (size_t)count + 2u > len) {
        free(p);
        return no(why, why_max, "a :BPUN that ends inside its block or before its checksum (not measured)");
    }
    uint16_t sum = 0;
    for (unsigned i = 0; i < count; i++) sum = (uint16_t)(sum + word_at(p, len, first + 2u * i));
    if (sum != word_at(p, len, first + 2u * count)) {
        free(p);
        return no(why, why_max, "a :BPUN whose checksum differs (not measured)");
    }
    if ((unsigned long)address + count > 0200000u) {
        free(p);
        return no(why, why_max, "a :BPUN block past address 177777B (not measured)");
    }
    const unsigned page0 = address / PAGE, pages = (address + count - 1u) / PAGE - page0 + 1u;
    uint16_t* seg = calloc((size_t)pages * PAGE, sizeof *seg);
    if (!seg) {
        free(p);
        return no(why, why_max, "no memory for the segment's pages");
    }
    const int r = bank_through_buffer(t, p, len, first, count, address % PAGE, seg, 0u, why, why_max);
    free(p);
    while (n < 0177777u && number_used(t, n)) n++;
    if (r != 0 || !save_pages(n, seg, pages)) {
        free(seg);
        return r != 0 ? -1 : no(why, why_max, "the segment's pages could not be written");
    }
    free(seg);
    if (add(t, name, n, file) != 0) return no(why, why_max, "the segment table is full");
    MonSegment* s = &t->segments[t->segment_count - 1u];
    s->pages = pages;
    s->logad = MON_SEGMENT_LOGAD_LOADED + page0;   /* 101B for page 1, 105B for page 5 (DRA, DRH) */
    s->sgsta = MON_SEGMENT_SGSTA_LOADED;           /* 160000B, as the segments of DUMP-PROGRAM-REENTRANT */
    MonReentrant* e = &t->reentrant[t->reentrant_count++];
    copy(e->name, sizeof e->name, subsystem);
    e->start = start;
    e->restart = restart;
    e->segment = n;
    if (!save(t)) {
        t->reentrant_count--;
        t->segment_count--;
        return no(why, why_max, "SEGMENTS.JSON could not be written");
    }
    if (number) *number = n;
    return 0;
}

int mon_reentrant_define(const char* name, unsigned start, unsigned restart, unsigned segment, char* why,
                         size_t why_max) {
    MonSegmentTable* t = ready();
    if (t->reentrant_count >= MON_REENTRANT_MAX || strlen(name) > MON_REENTRANT_NAME_MAX)
        return no(why, why_max, "the reentrant list is full, or the name is too long");
    MonReentrant* r = &t->reentrant[t->reentrant_count++];
    copy(r->name, sizeof r->name, name);
    r->start = start;
    r->restart = restart;
    r->segment = segment;
    if (!save(t)) {
        t->reentrant_count--;
        return no(why, why_max, "SEGMENTS.JSON could not be written");
    }
    return 0;
}

int mon_reentrant_delete(const char* name, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    size_t at = t->reentrant_count;
    for (size_t i = 0; i < t->reentrant_count; i++)
        if (strcmp(t->reentrant[i].name, name) == 0) at = i;
    if (at == t->reentrant_count) return no(why, why_max, "no subsystem has that name");
    const unsigned seg = t->reentrant[at].segment;
    size_t k = 0;
    for (size_t i = 0; i < t->reentrant_count; i++)
        if (t->reentrant[i].segment != seg) t->reentrant[k++] = t->reentrant[i];
    t->reentrant_count = k;
    k = 0;
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number != seg) t->segments[k++] = t->segments[i];
    t->segment_count = k;
    if (!save(t)) return no(why, why_max, "SEGMENTS.JSON could not be written");
    return 0;
}

int mon_segment_clear(unsigned number, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    for (size_t i = 0; i < t->segment_count; i++) {
        if (t->segments[i].number != number) continue;
        const MonSegment keep = t->segments[i];
        t->segments[i].pages = 0u;
        t->segments[i].logad = 0u;
        t->segments[i].sgsta = 0u;
        if (!save(t)) {
            t->segments[i] = keep;
            return no(why, why_max, "SEGMENTS.JSON could not be written");
        }
        return 0;
    }
    return no(why, why_max, "no segment has that number");
}

int mon_segment_delete_name(unsigned number, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    size_t k = 0;
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number != number) t->segments[k++] = t->segments[i];
    if (k == t->segment_count) return no(why, why_max, "no segment has that number");
    t->segment_count = k;
    if (!save(t)) return no(why, why_max, "SEGMENTS.JSON could not be written");
    return 0;
}

unsigned mon_segment_first_free(void)
{
    return ready()->first_free;
}

const MonSegment* mon_segment_by_number(unsigned number) {
    const MonSegmentTable* t = ready();
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number == number) return &t->segments[i];
    return NULL;
}

int mon_segment_pages(unsigned number, uint16_t** words, const MonSegment** seg, char* why, size_t why_max) {
    char path[MON_ROOT_PATH_MAX + 64];
    const MonSegment* s = mon_segment_by_number(number);
    uint8_t* p = NULL;
    size_t n = 0;
    *words = NULL;
    if (seg) *seg = s;
    if (!s) return no(why, why_max, "no segment has that number");
    if (s->pages == 0u) return no(why, why_max, "no pages are kept for that segment");
    pages_path(path, sizeof path, number);
    if (mon_file_host_load(path, (size_t)s->pages * PAGE * 2u, &p, &n) != 0 || n != (size_t)s->pages * PAGE * 2u) {
        free(p);
        return no(why, why_max, "the segment's pages file could not be read");
    }
    uint16_t* w = malloc((size_t)s->pages * PAGE * sizeof *w);
    if (!w) {
        free(p);
        return no(why, why_max, "no memory for the segment's pages");
    }
    for (size_t i = 0; i < (size_t)s->pages * PAGE; i++) w[i] = (uint16_t)((p[2u * i] << 8) | p[2u * i + 1u]);
    free(p);
    *words = w;
    return 0;
}
