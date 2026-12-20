/*
 * mon_rt.c - the RT LOADER's segments and the RT descriptions of RT programs (mon_rt.h), kept in
 * MonSystem.rt and, between starts, in the root's SINTRANX folder (BUGS.md M71, M158):
 *
 * SINTRANX/RT-LOADER.json:
 *   {"programs": [{"place": 0, "name": "RTPA", "address": 32768, "start_address": 0,
 *                  "initial": {"segment1": 90, "segment2": 0, "npit": 1, "apit": 1, "ring": 2, "priority": 40}}],
 *    "segments": [{"number": 90, "ring": 2, "pages": 1, "name": "RTPSEG", "demand": 0, "background": 0,
 *                  "pit": 1, "read_fetch_only": 0, "mass": 0, "mass_set": 1, "brf": ["T2"],
 *                  "image": {"loaded": 1, "low": 0, "high": 0, "next": 1}, "upper": {...}}],
 *    "mass_next": 1}
 * mass is WRITE-SEGMENT's MASS ADDR., sintranx's own segment-file page count (mass_next the next free page).
 * Numbers in decimal, as JSON has it. SINTRANX/RT-LOADER/<number in octal>.WORDS and <number>-UPPER.WORDS:
 * the segment's 0200000 words (MonRtImage.words), big-endian, for each image that has words.
 *
 * Real SINTRAN III keeps the same things on its pack (lane 2, nd-lang docs/measurements/rt-loader-files-2026-12-18.md):
 * the segment's pages in SEGFIL0:DATA, its segment-table entry in the image copy S3ISGT, the RT description in
 * the image data page S3IDPIT, and an 8-word name record per RT program and segment name in RTFIL:DATA. That
 * layout is not copied here (Ronny chose option 1 of question 27).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_timeq.h"
#include "mon_rt.h"
#include "mon_segments.h"
#include "mon_session.h"
#include "mon_xmsg.h"

#include "cJSON.h"
#include "mon_file_table.h"   /* mon_file_host_load */
#include "mon_host_files.h"
#include "mon_path.h"         /* mon_ensure_directory */
#include "mon_xat.h"          /* mon_json_load_file, mon_json_save_file */
#include "mon_wait.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The words of one MonRtImage, as IMAGE_WORDS in mon_rt_brf.c (its calloc). */
#define IMAGE_WORDS 0200000u

static void store_read(MonRtTable* t);

/* The table; its first use after a start reads what the root keeps (store_read), once. The root must
 * be set by then: sintranx sets it before mon_init and before any call (src/core/core.c
 * core_start_call). A root set later is not read until the next start (mon_rt_forget); the root that
 * was read is kept in store_root. Setting the host (mon_rt_set_host) is not a use and reads nothing. */
static MonRtTable* rt(void) {
    MonRtTable* t = &mon_system()->rt;
    const char* root = mon_system()->sintran_root;
    if (root[0] && !t->store_root[0]) {
        snprintf(t->store_root, sizeof t->store_root, "%s", root);
        store_read(t);
    }
    return t;
}

static int no(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return -1;
}

/* ---- RT descriptions ---- */

MonRtProgram* mon_rt_find(const char* name) {
    MonRtTable* t = rt();
    for (size_t i = 0; i < MON_RT_PROGRAMS_MAX; i++)
        if (t->used[i] && strcmp(t->programs[i].name, name) == 0) return &t->programs[i];
    return NULL;
}

int mon_rt_declare(const char* name, MonRtProgram** out, char* why, size_t why_max) {
    MonRtTable* t = rt();
    const size_t len = strlen(name);
    if (len == 0u || len > MON_RT_NAME_MAX) return no(why, why_max, "RT program name empty or too long");
    if (mon_rt_find(name)) return no(why, why_max, "an RT program of that name is there already");
    for (size_t i = 0; i < MON_RT_PROGRAMS_MAX; i++) {
        if (t->used[i]) continue;
        MonRtProgram* p = &t->programs[i];
        memset(p, 0, sizeof *p);
        memcpy(p->name, name, len + 1u);
        p->address = MON_RT_TABLE_BASE + (unsigned)i * MON_RT_DESCRIPTION_WORDS;
        p->state = MON_RT_PASSIVE;
        t->used[i] = 1u;
        if (out) *out = p;
        return 0;
    }
    return no(why, why_max, "the RT description table is full");
}

MonRtProgram* mon_rt_by_address(unsigned address) {
    MonRtTable* t = rt();
    if (address == 0u) return NULL;
    for (size_t i = 0; i < MON_RT_PROGRAMS_MAX; i++)
        if (t->used[i] && t->programs[i].address == address) return &t->programs[i];
    return NULL;
}

MonRtProgram* mon_rt_at(size_t index) {
    MonRtTable* t = rt();
    for (size_t i = 0; i < MON_RT_PROGRAMS_MAX; i++) {
        if (!t->used[i]) continue;
        if (index == 0u) return &t->programs[i];
        index--;
    }
    return NULL;
}

int mon_rt_free(const char* name) {
    MonRtProgram* p = mon_rt_find(name);
    if (!p) return -1;
    rt()->used[p - rt()->programs] = 0u;
    memset(p, 0, sizeof *p);
    return 0;
}

/* ---- loader segments ---- */

MonRtSegment* mon_rt_segment(unsigned number) {
    MonRtTable* t = rt();
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number == number) return &t->segments[i];
    return NULL;
}

MonRtSegment* mon_rt_segment_named(const char* name) {
    MonRtTable* t = rt();
    if (!name || !name[0]) return NULL;
    for (size_t i = 0; i < t->segment_count; i++)
        if (strcmp(t->segments[i].name, name) == 0) return &t->segments[i];
    return NULL;
}

/* A number used by a loader segment or a named segment. */
static int number_used(unsigned n) {
    return mon_rt_segment(n) != NULL || mon_segment_by_number(n) != NULL;
}

int mon_rt_segment_new(unsigned number, unsigned ring, unsigned* out_number, char* why, size_t why_max) {
    MonRtTable* t = rt();
    if (t->segment_count >= MON_RT_SEGMENTS_MAX) return no(why, why_max, "the loader's segment table is full");
    if (number == 0u) {
        (void)mon_segment_by_number(0u);   /* reads SEGMENTS.JSON: first_free is the root's */
        number = mon_system()->segment_table.first_free;
        while (number_used(number) && number < 0177777u) number++;
        if (number_used(number)) return no(why, why_max, "no free segment number");
    } else if (number_used(number)) {
        return no(why, why_max, "the segment number is in use");
    }
    MonRtSegment* s = &t->segments[t->segment_count++];
    memset(s, 0, sizeof *s);
    s->number = number;
    s->ring = ring;
    if (out_number) *out_number = number;
    return 0;
}

int mon_rt_segment_add_brf(unsigned number, const char* file, char* why, size_t why_max) {
    MonRtSegment* s = mon_rt_segment(number);
    const size_t len = strlen(file);
    if (!s) return no(why, why_max, "no loader segment of that number");
    if (s->brf_count >= MON_RT_BRF_MAX) return no(why, why_max, "too many BRF files on the segment");
    if (len >= MON_RT_FILE_MAX) return no(why, why_max, "BRF file name too long");
    memcpy(s->brf[s->brf_count++], file, len + 1u);
    return 0;
}

int mon_rt_segment_release(unsigned number) {
    MonRtTable* t = rt();
    for (size_t i = 0; i < t->segment_count; i++) {
        if (t->segments[i].number != number) continue;
        mon_rt_image_free(&t->segments[i].image);
        mon_rt_image_free(&t->segments[i].upper);
        memmove(&t->segments[i], &t->segments[i + 1u], (t->segment_count - i - 1u) * sizeof t->segments[0]);
        t->segment_count--;
        return 0;
    }
    return -1;
}

/* Empties the table but for its host; store_root too, so the next use reads the root again. */
static void drop(MonRtTable* t) {
    const MonRtHost host = t->host;
    for (size_t i = 0; i < t->segment_count; i++) {
        mon_rt_image_free(&t->segments[i].image);
        mon_rt_image_free(&t->segments[i].upper);
    }
    memset(t, 0, sizeof *t);
    t->host = host;
}

void mon_rt_forget(void) {
    /* not rt(): that would read the root's file only to forget it */
    drop(&mon_system()->rt);
}

/* ---- kept between starts (SINTRANX/RT-LOADER.json) ---- */

static void store_path(char* path, size_t size, const char* tail) {
    snprintf(path, size, "%s/SINTRANX%s%s", mon_system()->sintran_root, tail[0] ? "/" : "", tail);
}

static void words_path(char* path, size_t size, unsigned number, int upper) {
    char tail[64];
    snprintf(tail, sizeof tail, MON_RT_STORE_DIR "/%o%s.WORDS", number, upper ? "-UPPER" : "");
    store_path(path, size, tail);
}

/* FNV-1a over the words: only to see whether they changed since they were written. */
static uint64_t words_sum(const uint16_t* w) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < IMAGE_WORDS; i++) {
        h = (h ^ (uint64_t)(w[i] >> 8)) * 1099511628211ull;
        h = (h ^ (uint64_t)(w[i] & 0xffu)) * 1099511628211ull;
    }
    return h ? h : 1u;
}

static unsigned json_unsigned(const cJSON* o, const char* key) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    return (cJSON_IsNumber(v) && v->valuedouble >= 0.0 && v->valuedouble <= 4294967295.0) ? (unsigned)v->valuedouble : 0u;
}

static void json_copy(char* dst, size_t size, const cJSON* o, const char* key) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    snprintf(dst, size, "%s", cJSON_IsString(v) ? v->valuestring : "");
}

static cJSON* image_json(const MonRtImage* im) {
    cJSON* e = cJSON_CreateObject();
    cJSON_AddNumberToObject(e, "loaded", im->loaded);
    cJSON_AddNumberToObject(e, "low", im->low);
    cJSON_AddNumberToObject(e, "high", im->high);
    cJSON_AddNumberToObject(e, "next", im->next);
    cJSON_AddNumberToObject(e, "words", im->words != NULL);
    return e;
}

/* Reads one image: its numbers from the JSON and, when it had words, its .WORDS file. */
static void image_read(MonRtImage* im, uint64_t* sum, const cJSON* e, unsigned number, int upper) {
    char path[MON_ROOT_PATH_MAX + 96];
    uint8_t* p = NULL;
    size_t len = 0;
    if (!cJSON_IsObject(e)) return;
    im->loaded = (int)json_unsigned(e, "loaded");
    im->low = json_unsigned(e, "low");
    im->high = json_unsigned(e, "high");
    im->next = json_unsigned(e, "next");
    if (!json_unsigned(e, "words")) return;
    words_path(path, sizeof path, number, upper);
    if (mon_file_host_load(path, (size_t)IMAGE_WORDS * 2u + 1u, &p, &len) != 0 || len != (size_t)IMAGE_WORDS * 2u) {
        /* the JSON says it had words and they are not there whole: said, not filled with zeros */
        fprintf(stderr, "ndmonlib: %s is missing or not %u words; segment %o is kept without its words\n", path,
                IMAGE_WORDS, number);
        free(p);
        im->loaded = 0;
        return;
    }
    im->words = calloc(IMAGE_WORDS, sizeof *im->words);
    if (im->words) {
        for (size_t i = 0; i < IMAGE_WORDS; i++) im->words[i] = (uint16_t)((p[2u * i] << 8) | p[2u * i + 1u]);
        *sum = words_sum(im->words);
    }
    free(p);
}

static void store_read(MonRtTable* t) {
    char path[MON_ROOT_PATH_MAX + 64];
    int missing = 0;
    const cJSON* e;
    store_path(path, sizeof path, MON_RT_STORE_FILE);
    cJSON* doc = mon_json_load_file(path, &missing);
    if (!doc) {
        if (!missing) fprintf(stderr, "ndmonlib: %s could not be read; the RT LOADER's work starts empty\n", path);
        return;
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "programs")) {
        const unsigned place = json_unsigned(e, "place");
        const cJSON* in = cJSON_GetObjectItemCaseSensitive(e, "initial");
        if (place >= MON_RT_PROGRAMS_MAX || t->used[place]) continue;
        MonRtProgram* p = &t->programs[place];
        memset(p, 0, sizeof *p);
        json_copy(p->name, sizeof p->name, e, "name");
        if (!p->name[0]) continue;
        p->address = json_unsigned(e, "address");
        p->start_address = json_unsigned(e, "start_address");
        p->initial.segment1 = json_unsigned(in, "segment1");
        p->initial.segment2 = json_unsigned(in, "segment2");
        p->initial.npit = json_unsigned(in, "npit");
        p->initial.apit = json_unsigned(in, "apit");
        p->initial.ring = json_unsigned(in, "ring");
        p->initial.priority = json_unsigned(in, "priority");
        /* the run state starts as lane 2 showed it after the new start (RTP4): PASSIVE, ACTUAL 0B 0B 0B 0B 0 0B */
        p->state = MON_RT_PASSIVE;
        t->used[place] = 1u;
    }
    t->mass_next = json_unsigned(doc, "mass_next");
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "segments")) {
        const cJSON* b;
        if (t->segment_count >= MON_RT_SEGMENTS_MAX) break;
        MonRtSegment* s = &t->segments[t->segment_count++];
        memset(s, 0, sizeof *s);
        s->number = json_unsigned(e, "number");
        s->ring = json_unsigned(e, "ring");
        s->pages = json_unsigned(e, "pages");
        json_copy(s->name, sizeof s->name, e, "name");
        s->demand = (int)json_unsigned(e, "demand");
        s->background = (int)json_unsigned(e, "background");
        s->pit = json_unsigned(e, "pit");
        s->read_fetch_only = (int)json_unsigned(e, "read_fetch_only");
        s->mass = json_unsigned(e, "mass");
        s->mass_set = (int)json_unsigned(e, "mass_set");
        cJSON_ArrayForEach(b, cJSON_GetObjectItemCaseSensitive(e, "brf")) {
            if (s->brf_count < MON_RT_BRF_MAX && cJSON_IsString(b))
                snprintf(s->brf[s->brf_count++], MON_RT_FILE_MAX, "%s", b->valuestring);
        }
        image_read(&s->image, &s->stored_sum[0], cJSON_GetObjectItemCaseSensitive(e, "image"), s->number, 0);
        image_read(&s->upper, &s->stored_sum[1], cJSON_GetObjectItemCaseSensitive(e, "upper"), s->number, 1);
    }
    cJSON_Delete(doc);
}

/* Writes one image's words when they changed; 0, or -1 when they could not be written. */
static int image_write(const MonRtImage* im, uint64_t* sum, unsigned number, int upper) {
    char path[MON_ROOT_PATH_MAX + 96], tmp[MON_ROOT_PATH_MAX + 104];
    if (!im->words) return 0;
    const uint64_t now = words_sum(im->words);
    if (now == *sum) return 0;
    words_path(path, sizeof path, number, upper);
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    MonHostFile* f = NULL;
    if (mon_hf_open(tmp, "wb", &f) != 0) return -1;
    int ok = 1;
    uint64_t at = 0;
    for (size_t i = 0; i < IMAGE_WORDS && ok; i++) {
        const uint8_t b[2] = {(uint8_t)(im->words[i] >> 8), (uint8_t)im->words[i]};
        ok = mon_hf_pwrite(f, at, b, 2) == 2;
        at += 2;
    }
    if (mon_hf_close(f) != 0) ok = 0;
    if (!ok || mon_hf_rename(tmp, path) != 0) {
        (void)mon_hf_remove(tmp);
        return -1;
    }
    *sum = now;
    return 0;
}

/* Removes the .WORDS files of segments the table no longer has (RELEASE-SEGMENT). */
static void remove_stale_words(const MonRtTable* t) {
    char dir[MON_ROOT_PATH_MAX + 64], path[MON_ROOT_PATH_MAX + 340];
    MonHostName* names = NULL;
    size_t count = 0;
    store_path(dir, sizeof dir, MON_RT_STORE_DIR);
    if (mon_hf_names(dir, &names, &count) != 0) return;
    for (size_t i = 0; i < count; i++) {
        unsigned number = 0;
        char rest[16] = "";
        if (sscanf(names[i], "%o%15s", &number, rest) != 2) continue;
        if (strcmp(rest, ".WORDS") != 0 && strcmp(rest, "-UPPER.WORDS") != 0) continue;
        int kept = 0;
        for (size_t k = 0; k < t->segment_count && !kept; k++) {
            const MonRtSegment* s = &t->segments[k];
            kept = s->number == number && (strcmp(rest, ".WORDS") == 0 ? s->image.words != NULL : s->upper.words != NULL);
        }
        if (kept) continue;
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        (void)mon_hf_remove(path);
    }
    mon_hf_names_free(names);
}

int mon_rt_store_save(char* why, size_t why_max) {
    char path[MON_ROOT_PATH_MAX + 64], tmp[MON_ROOT_PATH_MAX + 72];
    if (!mon_system()->sintran_root[0]) return 0;
    MonRtTable* t = rt();
    store_path(path, sizeof path, "");
    if (mon_ensure_directory(path) != 0) return no(why, why_max, "the root's SINTRANX folder could not be made");
    store_path(path, sizeof path, MON_RT_STORE_DIR);
    if (mon_ensure_directory(path) != 0) return no(why, why_max, "the folder SINTRANX/" MON_RT_STORE_DIR " could not be made");
    cJSON* doc = cJSON_CreateObject();
    cJSON* programs = cJSON_AddArrayToObject(doc, "programs");
    cJSON* segments = cJSON_AddArrayToObject(doc, "segments");
    cJSON_AddNumberToObject(doc, "mass_next", t->mass_next);
    for (size_t i = 0; i < MON_RT_PROGRAMS_MAX; i++) {
        if (!t->used[i]) continue;
        const MonRtProgram* p = &t->programs[i];
        cJSON* e = cJSON_CreateObject();
        cJSON* in;
        cJSON_AddNumberToObject(e, "place", (double)i);
        cJSON_AddStringToObject(e, "name", p->name);
        cJSON_AddNumberToObject(e, "address", p->address);
        cJSON_AddNumberToObject(e, "start_address", p->start_address);
        in = cJSON_AddObjectToObject(e, "initial");
        cJSON_AddNumberToObject(in, "segment1", p->initial.segment1);
        cJSON_AddNumberToObject(in, "segment2", p->initial.segment2);
        cJSON_AddNumberToObject(in, "npit", p->initial.npit);
        cJSON_AddNumberToObject(in, "apit", p->initial.apit);
        cJSON_AddNumberToObject(in, "ring", p->initial.ring);
        cJSON_AddNumberToObject(in, "priority", p->initial.priority);
        cJSON_AddItemToArray(programs, e);
    }
    for (size_t i = 0; i < t->segment_count; i++) {
        MonRtSegment* s = &t->segments[i];
        if (image_write(&s->image, &s->stored_sum[0], s->number, 0) != 0 ||
            image_write(&s->upper, &s->stored_sum[1], s->number, 1) != 0) {
            cJSON_Delete(doc);
            return no(why, why_max, "a loader segment's words could not be written to SINTRANX/" MON_RT_STORE_DIR);
        }
        cJSON* e = cJSON_CreateObject();
        cJSON* brf = cJSON_AddArrayToObject(e, "brf");
        cJSON_AddNumberToObject(e, "number", s->number);
        cJSON_AddNumberToObject(e, "ring", s->ring);
        cJSON_AddNumberToObject(e, "pages", s->pages);
        cJSON_AddStringToObject(e, "name", s->name);
        cJSON_AddNumberToObject(e, "demand", s->demand);
        cJSON_AddNumberToObject(e, "background", s->background);
        cJSON_AddNumberToObject(e, "pit", s->pit);
        cJSON_AddNumberToObject(e, "read_fetch_only", s->read_fetch_only);
        cJSON_AddNumberToObject(e, "mass", s->mass);
        cJSON_AddNumberToObject(e, "mass_set", s->mass_set);
        for (size_t k = 0; k < s->brf_count; k++) cJSON_AddItemToArray(brf, cJSON_CreateString(s->brf[k]));
        cJSON_AddItemToObject(e, "image", image_json(&s->image));
        cJSON_AddItemToObject(e, "upper", image_json(&s->upper));
        cJSON_AddItemToArray(segments, e);
    }
    store_path(path, sizeof path, MON_RT_STORE_FILE);
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    const int ok = mon_json_save_file(path, tmp, doc);
    cJSON_Delete(doc);
    if (!ok) return no(why, why_max, "SINTRANX/" MON_RT_STORE_FILE " could not be written");
    remove_stale_words(t);
    return 0;
}

/* ---- running RT programs ---- */

void mon_rt_set_host(const MonRtHost* host) {
    /* not rt(): setting the host is not a use of the table and reads no file (the host's own file entry
     * may not be set up yet; test_host_services sets a stand-in pointer there) */
    MonRtTable* t = &mon_system()->rt;
    if (host)
        t->host = *host;
    else
        memset(&t->host, 0, sizeof t->host);
}

int mon_rt_restart_waiting(unsigned address) {
    MonRtProgram* p = mon_rt_by_address(address);
    if (!p || !p->running || !p->rtwt) return -1;
    p->rtwt_woken = 1;
    return 0;
}

int mon_rt_cut_hold(unsigned address) {
    MonRtProgram* p = mon_rt_by_address(address);
    if (!p || !p->running || !p->hold) return -1;
    p->hold_cut = 1;
    mon_wait_wake();
    return 0;
}

int mon_rt_woken(unsigned address) {
    MonRtProgram* p = mon_rt_by_address(address);
    const MonRtHost* h = &rt()->host;
    /* a program waiting in 135B woken by a message sent straight to its port: not measured
     * (XWRT measured a letter by name, mon_rt_restart_waiting) */
    if (p && p->rtwt) return -1;
    /* MONYJ measured a program running when its own message arrived; one not running, and a host
     * that cannot start a program again, are not built */
    if (!p || !p->running || !h->woken) return -1;
    p->repeat = 1;
    h->woken(h->context, p);
    return 0;
}

void mon_rt_run_ended(MonRtProgram* p) {
    if (!p) return;
    mon_xmsg_task_end(mon_xmsg_system(), (MonXmsgTask)p->address);
    /* a run ended while it waited (also one ABORT or the host stopped): out of the queue */
    mon_timeq_hold_end_rt(p);
}

void mon_rt_ended(MonRtProgram* p, const uint16_t regs[8]) {
    if (!p) return;
    mon_rt_run_ended(p);
    memcpy(p->regs, regs, sizeof p->regs);
    p->running = 0;
    p->repeat = 0;
    p->rtwt = 0;
    p->rtwt_woken = 0;
    p->hold = 0;
    p->hold_cut = 0;
    /* an INTV program is back in the time queue after its start: its run ending leaves it there (mon_timeq.h) */
    p->state = mon_timeq_queued(p) ? MON_RT_IN_TIME_QUEUE : MON_RT_PASSIVE;
}
