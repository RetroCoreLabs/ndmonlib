/*
 * test_rt.c - the RT LOADER's segments and the RT descriptions (mon_rt.h): create, list, free.
 *
 * The forms come from nd-lang docs/measurements/rt-loading-lane2-2026-12-05.md (lane 2); the
 * numbers in ndmonlib's own table are not SINTRAN III's (mon_rt.h).
 */
#include "mon_rt.h"
#include "mon_segments.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)

/* A SINTRAN root that does not exist: the segment table reads nothing, starts at 132B, and nothing
 * is written (mon_segment_set keeps its name in memory only). */
static void fresh(void) {
    snprintf(mon_system()->sintran_root, sizeof mon_system()->sintran_root, "%s", "/nonexistent-ndmonlib-rt-test");
    mon_segments_forget();
    mon_rt_forget();
}

static void test_descriptions(void) {
    char why[128];
    MonRtProgram* p = NULL;
    fresh();
    CHECK(mon_rt_find("CHATSER") == NULL);
    CHECK(mon_rt_at(0) == NULL);

    /* DECLARE-PROGRAM DEV1A, DEV1B, then the LOAD of CHATSV makes CHATSER (run 3): three
     * descriptions, 26B apart in the table, in that order. */
    CHECK(mon_rt_declare("DEV1A", &p, why, sizeof why) == 0);
    CHECK(p != NULL && strcmp(p->name, "DEV1A") == 0);
    CHECK(p != NULL && p->address == MON_RT_TABLE_BASE);
    CHECK(p != NULL && p->state == MON_RT_PASSIVE && !p->started);
    CHECK(mon_rt_declare("DEV1B", &p, why, sizeof why) == 0);
    CHECK(p != NULL && p->address == MON_RT_TABLE_BASE + MON_RT_DESCRIPTION_WORDS);
    CHECK(mon_rt_declare("CHATSER", &p, why, sizeof why) == 0);
    CHECK(p != NULL && p->address == MON_RT_TABLE_BASE + 2u * MON_RT_DESCRIPTION_WORDS);

    /* CHANGE-RT-DESCRIPTION CHATSER / 75 / 134 / / / 2 / / (run 3, priority read in octal). */
    p = mon_rt_find("CHATSER");
    CHECK(p != NULL);
    if (p) {
        p->initial.priority = 075;
        p->initial.segment1 = 0134;
        p->initial.ring = 2;
        CHECK(mon_rt_find("CHATSER")->initial.priority == 075);
    }

    /* The same name twice is refused. */
    CHECK(mon_rt_declare("CHATSER", &p, why, sizeof why) == -1);
    /* A name longer than kept is refused. */
    CHECK(mon_rt_declare("ABCDEFGHIJKLMNOPQ", &p, why, sizeof why) == -1);

    /* Listing in place order. */
    CHECK(mon_rt_at(0) && strcmp(mon_rt_at(0)->name, "DEV1A") == 0);
    CHECK(mon_rt_at(1) && strcmp(mon_rt_at(1)->name, "DEV1B") == 0);
    CHECK(mon_rt_at(2) && strcmp(mon_rt_at(2)->name, "CHATSER") == 0);
    CHECK(mon_rt_at(3) == NULL);

    /* Freeing DEV1B leaves a hole; the next declare takes it. */
    CHECK(mon_rt_free("DEV1B") == 0);
    CHECK(mon_rt_free("DEV1B") == -1);
    CHECK(mon_rt_find("DEV1B") == NULL);
    CHECK(mon_rt_at(1) && strcmp(mon_rt_at(1)->name, "CHATSER") == 0);
    CHECK(mon_rt_at(2) == NULL);
    CHECK(mon_rt_declare("XECHO", &p, why, sizeof why) == 0);
    CHECK(p != NULL && p->address == MON_RT_TABLE_BASE + MON_RT_DESCRIPTION_WORDS);

    /* Full table. */
    fresh();
    for (int i = 0; i < MON_RT_PROGRAMS_MAX; i++) {
        char name[16];
        snprintf(name, sizeof name, "P%d", i);
        CHECK(mon_rt_declare(name, &p, why, sizeof why) == 0);
    }
    CHECK(mon_rt_declare("ONEMORE", &p, why, sizeof why) == -1);
    mon_rt_forget();
    CHECK(mon_rt_at(0) == NULL);
}

static void test_segments(void) {
    char why[128];
    unsigned n = 0;
    fresh();

    /* NEW-SEGMENT with no number of its own: the lowest free from 132B (run 1: 132). */
    CHECK(mon_rt_segment_new(0, 2, &n, why, sizeof why) == 0);
    CHECK(n == 0132);
    CHECK(mon_rt_segment(0132) != NULL && mon_rt_segment(0132)->ring == 2);
    CHECK(mon_rt_segment_new(0, 2, &n, why, sizeof why) == 0);
    CHECK(n == 0133);

    /* A named segment holds 134B: the next loader segment passes it. */
    CHECK(mon_segment_set("DS1D", 0134) == 0);
    CHECK(mon_rt_segment_new(0, 2, &n, why, sizeof why) == 0);
    CHECK(n == 0135);

    /* A number given: taken when free, refused when used (by either table). */
    CHECK(mon_rt_segment_new(0140, 2, &n, why, sizeof why) == 0);
    CHECK(n == 0140);
    CHECK(mon_rt_segment_new(0140, 2, &n, why, sizeof why) == -1);
    CHECK(mon_rt_segment_new(0134, 2, &n, why, sizeof why) == -1);

    /* LOAD CHATSV, CHATLIB, ... on one segment: kept in order (run 3). */
    CHECK(mon_rt_segment_add_brf(0133, "CHATSV", why, sizeof why) == 0);
    CHECK(mon_rt_segment_add_brf(0133, "CHATLIB", why, sizeof why) == 0);
    CHECK(mon_rt_segment_add_brf(0133, "XMP-100-1-B02", why, sizeof why) == 0);
    CHECK(mon_rt_segment(0133)->brf_count == 3);
    CHECK(strcmp(mon_rt_segment(0133)->brf[0], "CHATSV") == 0);
    CHECK(strcmp(mon_rt_segment(0133)->brf[2], "XMP-100-1-B02") == 0);
    CHECK(mon_rt_segment_add_brf(0177, "CHATSV", why, sizeof why) == -1);   /* no such segment */

    /* RELEASE-SEGMENT: freed; a number no segment has: SEGMENT NOT USED (-1, run 1). */
    CHECK(mon_rt_segment_release(0132) == 0);
    CHECK(mon_rt_segment(0132) == NULL);
    CHECK(mon_rt_segment_release(0132) == -1);
    CHECK(mon_rt_segment(0133) != NULL);
    /* 132B is free again and the lowest. */
    CHECK(mon_rt_segment_new(0, 2, &n, why, sizeof why) == 0);
    CHECK(n == 0132);
    fresh();
}

int main(void) {
    test_descriptions();
    test_segments();
    printf("rt: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
