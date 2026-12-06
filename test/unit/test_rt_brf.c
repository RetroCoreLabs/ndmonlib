/*
 * test_rt_brf.c - the RT LOADER's LOAD (mon_rt_brf.h) on hand-made BRF units: one rule per case.
 *
 * The rules are the ones the real load of CHATSER's five files showed on lane 2 (nd-lang
 * docs/measurements/rt-brf-load-lane2-2026-12-06.md, run RTL2) and that test_rt_brf_real checks
 * word for word against that run's OCTAL-DUMP: the first file at 0, each next file at the
 * address after the highest one loaded, a library unit only when one of its LIBR symbols is
 * referenced and undefined, a reference filled in when its symbol is defined later. The cases
 * that were not measured must stop by name.
 *
 * The units are written here with 4-byte symbols (no LONGF); every byte is ours.
 */
#include "mon_rt_brf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

static void check(int cond, const char* what) {
    checks++;
    if (!cond) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

/* ---- a small BRF writer: control numbers of ND-60.066.04 chapter 2 ---- */

enum { LF = 001, LR = 002, LC = 003, AFR = 006, AFL = 011, SRL = 012, MAIN = 014, LIBR = 015,
       ENTR = 016, BEG = 017, REF = 020, END = 021, EOF_ = 023, LNF = 024 };

static uint8_t buf[4096];
static size_t len;
static uint16_t sum;

static void byte(int control) {
    buf[len++] = (uint8_t)control;
    sum = (uint16_t)(sum + (unsigned)control);
}
static void word(unsigned w) {
    buf[len++] = (uint8_t)(w >> 8);
    buf[len++] = (uint8_t)w;
    sum = (uint16_t)(sum + (w & 0177777u));
}
/* A 4-byte symbol: five six-bit characters at the right end, two spare bits in front. */
static void symbol(const char* name) {
    uint32_t bits = 0;
    for (const char* p = name; *p; p++) bits = (bits << 6) | ((unsigned)*p & 077u);
    word(bits >> 16);
    word(bits & 0177777u);
}
static void beg(void) {
    sum = 0;
    byte(BEG);
}
static void g1(int control, unsigned w) {
    byte(control);
    word(w);
}
static void g2(int control, unsigned w1, unsigned w2) {
    byte(control);
    word(w1);
    word(w2);
}
static void gs(int control, const char* name) {
    byte(control);
    symbol(name);
}
static void end(void) {
    byte(END);
    const uint16_t check_word = (uint16_t)(0u - sum);
    buf[len++] = (uint8_t)(check_word >> 8);
    buf[len++] = (uint8_t)check_word;
}

static int load(MonRtLink* link, MonRtImage* im, MonRtBrfResult* res, char* why) {
    why[0] = '\0';
    return mon_rt_brf_load(link, im, buf, len, res, why, 300);
}

/* Two units and two library units, one of them not wanted. */
static void units_and_libraries(void) {
    MonRtLink* link = mon_rt_link_new();
    MonRtImage im = {0};
    MonRtBrfResult res;
    char why[300];
    unsigned v = 0;

    len = 0;
    beg();
    g1(LF, 0111);          /* 0: 111 */
    gs(REF, "ZZ");         /* 1: ZZ, not defined yet */
    g1(LR, 1);             /* 2: the unit's first word, counted from 1: 0 */
    g1(AFL, 2);            /* 3, 4: left as they are (0 in a new segment) */
    gs(ENTR, "XX");        /* XX = 5 */
    g1(LF, 5);             /* 5: 5 */
    end();
    beg();                 /* a library unit that is wanted: ZZ is referenced */
    gs(LIBR, "ZZ");
    gs(ENTR, "ZZ");        /* ZZ = 6 */
    g1(LF, 7);             /* 6: 7 */
    gs(REF, "XX");         /* 7: XX is defined: 5 */
    end();
    beg();                 /* a library unit nobody wants */
    gs(LIBR, "QQ");
    gs(ENTR, "QQ");
    g1(LF, 0777);
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == 0, why);
    check(im.loaded && im.words, "the words are there");
    if (im.words) {
        check(im.words[0] == 0111 && im.words[2] == 0 && im.words[3] == 0 && im.words[4] == 0, "LF, LR 1, AFL");
        check(im.words[1] == 6, "the reference to ZZ is filled in when ZZ is defined");
        check(im.words[5] == 5 && im.words[6] == 7 && im.words[7] == 5, "the library unit follows the first");
        check(im.words[8] == 0, "the unwanted library unit is not loaded");
    }
    check(im.low == 0 && im.high == 7 && im.next == 010, "L.ADR 0, U.ADR 7, C.LADR 10");
    check(mon_rt_link_find(link, "ZZ", &v) == 1 && v == 6, "ZZ defined at 6");
    check(mon_rt_link_find(link, "QQ", &v) == -1, "QQ not in the table");
    check(mon_rt_link_undefined_count(link) == 0, "nothing undefined");
    check(!res.has_main, "no MAIN");
    {
        /* Newest first, a symbol counted from when it came into the table: ZZ came with its REF,
         * before XX's ENTR (lane 2's WRITE-SYMBOLS order, checked by test_rt_brf_real) */
        const char* first = mon_rt_link_defined(link, 0, &v);
        check(first && strcmp(first, "XX") == 0 && v == 5, "the newest symbol first");
        first = mon_rt_link_defined(link, 1, &v);
        check(first && strcmp(first, "ZZ") == 0 && v == 6, "then the older one");
        check(mon_rt_link_defined(link, 2, &v) == NULL, "two defined symbols");
    }

    /* A second file starts after the highest address loaded; a reference left open */
    len = 0;
    beg();
    gs(REF, "YY");         /* 10: YY, never defined */
    g2(AFR, 3, 1);         /* would add to a reference not defined: not measured */
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == -1 && strstr(why, "AFR"), "an AFR onto an open reference stops by name");

    mon_rt_image_free(&im);
    mon_rt_link_free(link);
}

/* A second file in a new table: AFR, SRL, LNF, MAIN; and starting where the image left off. */
static void fixups_and_main(void) {
    MonRtLink* link = mon_rt_link_new();
    MonRtImage im = {0};
    MonRtBrfResult res;
    char why[300];

    len = 0;
    beg();
    g1(LF, 1);             /* 0 */
    g1(LF, 2);             /* 1 */
    g2(AFR, 040, 2);       /* the unit's second word (2 counted from 1): 2 + 40 */
    byte(LNF);
    word(3);
    word(011);
    word(022);
    word(033);             /* 2, 3, 4 */
    g1(SRL, 011);          /* load address = the unit's word 11 counted from 1: 10 */
    gs(MAIN, "PROGA");     /* the start address: 10 */
    g1(LF, 044);           /* 10 */
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == 0, why);
    if (im.words) {
        check(im.words[1] == 042, "AFR adds to a word loaded");
        check(im.words[2] == 011 && im.words[4] == 033, "LNF loads its words");
        check(im.words[010] == 044, "SRL moves the load address");
    }
    check(res.has_main && strcmp(res.main_name, "PROGA") == 0 && res.main_address == 010, "MAIN PROGA at 10");
    check(im.high == 010 && im.next == 011, "U.ADR 10, C.LADR 11");

    /* The next file goes on at 11 */
    len = 0;
    beg();
    gs(ENTR, "NEXT");
    g1(LF, 055);
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == 0, why);
    unsigned v = 0;
    check(mon_rt_link_find(link, "NEXT", &v) == 1 && v == 011, "the second file starts at C.LADR");
    check(im.words && im.words[011] == 055, "its word at 11");
    mon_rt_image_free(&im);
    mon_rt_link_free(link);
}

/* What was not measured stops by name. */
static void stops(void) {
    MonRtLink* link = mon_rt_link_new();
    MonRtImage im = {0};
    MonRtBrfResult res;
    char why[300];

    len = 0;
    beg();
    g1(LC, 1);
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == -1 && strstr(why, "LC"), "LC in a loaded unit stops by name");

    len = 0;
    beg();
    g1(LF, 1);
    byte(END);
    word(0);               /* a wrong checksum */
    byte(EOF_);
    check(load(link, &im, &res, why) == -1 && strstr(why, "checksum"), "a bad checksum stops by name");

    len = 0;
    beg();
    gs(ENTR, "TWICE");
    g1(LF, 1);
    gs(ENTR, "TWICE");
    end();
    byte(EOF_);
    check(load(link, &im, &res, why) == -1 && strstr(why, "TWICE"), "a symbol defined twice stops by name");
    mon_rt_image_free(&im);
    mon_rt_link_free(link);
}

int main(void) {
    units_and_libraries();
    fixups_and_main();
    stops();
    printf("rt_brf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
