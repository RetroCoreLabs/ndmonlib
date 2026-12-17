/*
 * mon_rt.c - the RT LOADER's segments and the RT descriptions of RT programs (mon_rt.h), kept in
 * MonSystem.rt, memory only (BUGS.md M71).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_rt.h"
#include "mon_segments.h"
#include "mon_session.h"
#include "mon_xmsg.h"

#include <stdio.h>
#include <string.h>

static MonRtTable* rt(void) {
    return &mon_system()->rt;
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

void mon_rt_forget(void) {
    const MonRtHost host = rt()->host;
    for (size_t i = 0; i < rt()->segment_count; i++) {
        mon_rt_image_free(&rt()->segments[i].image);
        mon_rt_image_free(&rt()->segments[i].upper);
    }
    memset(rt(), 0, sizeof *rt());
    rt()->host = host;
}

/* ---- running RT programs ---- */

void mon_rt_set_host(const MonRtHost* host) {
    if (host)
        rt()->host = *host;
    else
        memset(&rt()->host, 0, sizeof rt()->host);
}

int mon_rt_woken(unsigned address) {
    MonRtProgram* p = mon_rt_by_address(address);
    const MonRtHost* h = &rt()->host;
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
}

void mon_rt_ended(MonRtProgram* p, const uint16_t regs[8]) {
    if (!p) return;
    mon_rt_run_ended(p);
    memcpy(p->regs, regs, sizeof p->regs);
    p->running = 0;
    p->repeat = 0;
    p->state = MON_RT_PASSIVE;
}
