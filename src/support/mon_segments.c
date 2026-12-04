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
#include "mon_session.h"
#include "mon_xat.h"   /* mon_json_load_file, mon_json_save_file */
#include "cJSON.h"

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
    copy(t->root, sizeof t->root, root);
    t->first_free = MON_SEGMENT_FIRST_FREE_DEFAULT;
    file_path(path, sizeof path);
    doc = mon_json_load_file(path, NULL);
    if (!doc) return t;
    t->first_free = json_number(doc, "first_free", MON_SEGMENT_FIRST_FREE_DEFAULT);
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "segments")) {
        const char* name = json_text(e, "name");
        if (t->segment_count >= MON_SEGMENTS_MAX || !name[0] || strlen(name) > MON_SEGMENT_NAME_MAX) continue;
        MonSegment* s = &t->segments[t->segment_count++];
        copy(s->name, sizeof s->name, name);
        s->number = json_number(e, "number", 0u);
        copy(s->file, sizeof s->file, json_text(e, "file"));
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "reentrant")) {
        const char* name = json_text(e, "name");
        if (t->reentrant_count >= MON_REENTRANT_MAX || !name[0] || strlen(name) > MON_SEGMENT_NAME_MAX) continue;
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

int mon_segment_number(const char* name, size_t len) {
    const MonSegmentTable* t = ready();
    for (size_t i = 0; i < t->segment_count; i++) {
        if (strlen(t->segments[i].name) == len && memcmp(t->segments[i].name, name, len) == 0)
            return (int)t->segments[i].number;
    }
    return -1;
}

static bool number_used(const MonSegmentTable* t, unsigned n) {
    for (size_t i = 0; i < t->segment_count; i++)
        if (t->segments[i].number == n) return true;
    return false;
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

int mon_segment_load(const char* name, const char* file, unsigned* number, char* why, size_t why_max) {
    MonSegmentTable* t = ready();
    unsigned n = t->first_free;
    while (n < 0177777u && number_used(t, n)) n++;
    if (add(t, name, n, file) != 0) return no(why, why_max, "the segment table of ndmonlib is full");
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
    if (t->reentrant_count >= MON_REENTRANT_MAX || strlen(subsystem) > MON_SEGMENT_NAME_MAX)
        return no(why, why_max, "the reentrant list of ndmonlib is full, or the name is too long");
    if (mon_segment_load(name, file, &n, why, why_max) != 0) return -1;
    MonReentrant* r = &t->reentrant[t->reentrant_count++];
    copy(r->name, sizeof r->name, subsystem);
    r->start = 0u;     /* NOTIS-DS and BACKUP-SYSTEM-I: 0B and 1B on lane 2 */
    r->restart = 1u;
    r->segment = n;
    if (!save(t)) {
        t->reentrant_count--;
        return no(why, why_max, "SEGMENTS.JSON could not be written");
    }
    if (number) *number = n;
    return 0;
}
