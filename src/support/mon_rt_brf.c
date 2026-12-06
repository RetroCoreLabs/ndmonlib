/*
 * mon_rt_brf.c - the RT LOADER's LOAD of a BRF file onto a loader segment (mon_rt_brf.h).
 *
 * The group shapes and the checksum are those of nd-lang src/brf/brf.c (MIT, the same owner),
 * from ND Relocating Loader ND-60.066.04 chapter 2: one control byte, a symbol for some, then a
 * fixed number of 16-bit words, high byte first; LNF and STAMP: a count word, then that many
 * words; END: the checksum word, the two's complement of the 16-bit sum of everything from BEG
 * to the END byte (control bytes as 8 bits, words and symbol words as 16).
 *
 * What a loaded group does (ND-60.066.04 2.9; NDInsight SINTRAN/File-Formats/BRF-FILE-FORMAT.md
 * section 3; L below is the load address of the unit's first word, relative words count it as 1):
 *   LF  w        the word w at the load address; the load address one on
 *   LR  w        L + w - 1, the same way
 *   LNF n w...   n words as they are
 *   AFL w        the load address w on (the words passed over are not written)
 *   SRL w        the load address = L + w - 1
 *   AFR w1 w2    adds w1 to the word at L + w2 - 1
 *   ENTR s       s is defined as the load address
 *   REF s        a word at the load address: s's value when s is defined, else filled in when it
 *                is (the RT loader keeps the reference addresses in its linking table,
 *                ND-60.072.02 2.1.3)
 *   MAIN s       the program's start address = the load address (an RT program, mon_rt_loader.c)
 *   LIBR s       before a unit's first other group: load the unit only when s is referenced and
 *                undefined (BRF-FILE-FORMAT.md section 2; one LIBR wanted is enough)
 *   BEG, END, LONGF, EOF   a unit's start, its end and checksum, 6-byte symbols, the file's end
 * All of this is checked by test_rt_brf_real: the five CHATSER files loaded here give the same
 * 24644 words as lane 2's OCTAL-DUMP and the same 124 symbols as its WRITE-SYMBOLS (run RTL2).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_rt_brf.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Control numbers (ND-60.066.04 chapter 2) */
enum {
    G_FEED = 000, G_LF = 001, G_LR = 002, G_LC = 003, G_AFR = 006, G_AFL = 011, G_SRL = 012,
    G_MAIN = 014, G_LIBR = 015, G_ENTR = 016, G_BEG = 017, G_REF = 020, G_END = 021,
    G_EOF = 023, G_LNF = 024, G_STAMP = 030, G_LONGF = 032,
};

#define IMAGE_WORDS 0200000u

/* ---- the group shapes (nd-lang src/brf/brf.c `shapes`) ---- */

typedef struct {
    const char* name;
    signed char known;   /* 0: no such control number */
    signed char symbol;  /* a symbol follows the control byte */
    signed char words;   /* words after the symbol; -1: a count word, then that many */
} Shape;

static const Shape shapes[055] = {
    {"FEED", 1, 0, 0}, {"LF", 1, 0, 1},    {"LR", 1, 0, 1},    {"LC", 1, 0, 1},
    {"AFF", 1, 0, 2},  {"ARF", 1, 0, 2},   {"AFR", 1, 0, 2},   {"ARR", 1, 0, 2},
    {"SFL", 1, 0, 1},  {"AFL", 1, 0, 1},   {"SRL", 1, 0, 1},   {"?", 0, 0, 0},
    {"MAIN", 1, 1, 0}, {"LIBR", 1, 1, 0},  {"ENTR", 1, 1, 0},  {"BEG", 1, 0, 0},
    {"REF", 1, 1, 0},  {"END", 1, 0, 1},   {"INHB", 1, 0, 0},  {"EOF", 1, 0, 0},
    {"LNF", 1, 0, -1}, {"RT", 1, 0, 1},    {"ASF", 1, 1, 1},   {"ADS", 1, 1, 0},
    {"STAMP", 1, 0, -1}, {"?", 0, 0, 0},   {"LONGF", 1, 0, 0}, {"?", 0, 0, 0},
    {"INL", 1, 0, 2},  {"DBL", 1, 0, 3},   {"RLL", 1, 0, 4},   {"CXL", 1, 0, 7},
    {"INC", 1, 1, 2},  {"DBC", 1, 1, 3},   {"RLC", 1, 1, 4},   {"CXC", 1, 1, 7},
    {"BYL", 1, 0, 2},  {"BYC", 1, 1, 3},   {"NWL", 1, 0, 1},   {"DBG", 1, 0, 0},
    {"PMO", 1, 0, 0},  {"DMO", 1, 0, 0},   {"LRP", 1, 0, 1},   {"LRD", 1, 0, 1},
    {"DIC", 0, 0, 0},
};

/* ---- the linking table (ND-60.072.02 2.1) ---- */

typedef struct Symbol {
    char name[MON_RT_SYMBOL_MAX + 1];
    bool defined;
    unsigned value;
    unsigned* refs;      /* referenced and not defined: the addresses that refer to it */
    size_t nrefs, caprefs;
} Symbol;

struct MonRtLink {
    Symbol* syms;        /* in the order made; a new element is put first in the real table, so
                            the newest is the last here */
    size_t n, cap;
};

MonRtLink* mon_rt_link_new(void) {
    return calloc(1, sizeof(MonRtLink));
}

void mon_rt_link_free(MonRtLink* link) {
    if (!link) return;
    for (size_t i = 0; i < link->n; i++) free(link->syms[i].refs);
    free(link->syms);
    free(link);
}

static Symbol* lookup(const MonRtLink* link, const char* name) {
    for (size_t i = 0; i < link->n; i++)
        if (strcmp(link->syms[i].name, name) == 0) return &link->syms[i];
    return NULL;
}

static Symbol* add(MonRtLink* link, const char* name) {
    if (link->n == link->cap) {
        const size_t cap = link->cap ? link->cap * 2u : 64u;
        Symbol* s = realloc(link->syms, cap * sizeof *s);
        if (!s) return NULL;
        link->syms = s;
        link->cap = cap;
    }
    Symbol* s = &link->syms[link->n++];
    memset(s, 0, sizeof *s);
    snprintf(s->name, sizeof s->name, "%s", name);
    return s;
}

int mon_rt_link_find(const MonRtLink* link, const char* name, unsigned* value) {
    const Symbol* s = link ? lookup(link, name) : NULL;
    if (!s) return -1;
    if (!s->defined) return 0;
    if (value) *value = s->value;
    return 1;
}

/* Defined symbols, newest first. A symbol made by a REF and defined later stands where the REF
 * made it; WRITE-SYMBOLS on lane 2 is the check of that order (test_rt_brf_real). */
const char* mon_rt_link_defined(const MonRtLink* link, size_t index, unsigned* value) {
    if (!link) return NULL;
    for (size_t i = link->n; i-- > 0;) {
        if (!link->syms[i].defined) continue;
        if (index-- == 0u) {
            if (value) *value = link->syms[i].value;
            return link->syms[i].name;
        }
    }
    return NULL;
}

size_t mon_rt_link_undefined_count(const MonRtLink* link) {
    size_t c = 0;
    if (!link) return 0;
    for (size_t i = 0; i < link->n; i++)
        if (!link->syms[i].defined) c++;
    return c;
}

void mon_rt_image_free(MonRtImage* image) {
    if (!image) return;
    free(image->words);
    memset(image, 0, sizeof *image);
}

/* ---- reading ---- */

typedef struct {
    const uint8_t* d;
    size_t len, pos;
    bool longf;
    uint16_t sum;
} Reader;

static int stopf(char* why, size_t why_max, const char* fmt, ...) {
    if (why && why_max) {
        va_list ap;
        va_start(ap, fmt);
        int k = snprintf(why, why_max, "LOAD: ");
        if (k < 0) k = 0;
        if ((size_t)k < why_max) vsnprintf(why + k, why_max - (size_t)k, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static bool take_word(Reader* r, unsigned* v) {
    if (r->len - r->pos < 2u) return false;
    *v = ((unsigned)r->d[r->pos] << 8) | r->d[r->pos + 1u];
    r->pos += 2u;
    r->sum = (uint16_t)(r->sum + *v);
    return true;
}

/* The six-bit name code (nd-lang brf.c brf_unpack_name): characters right-justified, code 0 is
 * the filler, codes below 040 stand for ASCII 100B to 137B. */
static bool take_symbol(Reader* r, char* name) {
    const size_t bytes = r->longf ? 6u : 4u, chars = r->longf ? 8u : 5u;
    uint64_t bits = 0;
    size_t k = 0;
    unsigned w;
    if (r->len - r->pos < bytes) return false;
    for (size_t i = 0; i < bytes; i++) bits = (bits << 8) | r->d[r->pos + i];
    for (size_t i = 0; i < bytes; i += 2u)
        if (!take_word(r, &w)) return false;
    for (size_t i = 0; i < chars; i++) {
        const unsigned c = (unsigned)(bits >> (6u * (chars - 1u - i))) & 077u;
        if (c == 0u) continue;
        if (k < MON_RT_SYMBOL_MAX) name[k++] = (char)(c < 040u ? c + 0100u : c);
    }
    name[k] = '\0';
    return true;
}

typedef struct {
    int control;
    char name[MON_RT_SYMBOL_MAX + 1];
    unsigned w[8];        /* the fixed words */
    const uint8_t* lnf;   /* LNF / STAMP: the words, high byte first */
    unsigned count;
    bool checksum_ok;     /* END */
} Group;

/* 1 a group, 0 the end of the data, -1 a group that cannot be read. */
static int next_group(Reader* r, Group* g) {
    while (r->pos < r->len && r->d[r->pos] == G_FEED) r->pos++;
    if (r->pos >= r->len) return 0;
    memset(g, 0, sizeof *g);
    g->control = r->d[r->pos++];
    if (g->control >= 055 || !shapes[g->control].known) return -1;
    if (g->control == G_BEG) {
        r->longf = false;
        r->sum = 0;
    }
    r->sum = (uint16_t)(r->sum + (unsigned)g->control);
    if (g->control == G_LONGF) r->longf = true;
    if (shapes[g->control].symbol && !take_symbol(r, g->name)) return -1;
    if (shapes[g->control].words < 0) {
        if (!take_word(r, &g->count)) return -1;
        if (r->len - r->pos < 2u * (size_t)g->count) return -1;
        g->lnf = r->d + r->pos;
        for (unsigned i = 0; i < g->count; i++) {
            unsigned v;
            (void)take_word(r, &v);
        }
    } else if (g->control == G_END) {
        const uint16_t before = r->sum;
        if (r->len - r->pos < 2u) return -1;
        const unsigned c = ((unsigned)r->d[r->pos] << 8) | r->d[r->pos + 1u];
        r->pos += 2u;
        g->checksum_ok = (uint16_t)(before + c) == 0u;
    } else {
        for (int i = 0; i < shapes[g->control].words; i++)
            if (!take_word(r, &g->w[i])) return -1;
    }
    return 1;
}

/* ---- loading ---- */

typedef struct {
    MonRtLink* link;
    MonRtImage* im;
    unsigned base;   /* L: the load address of the unit's first word */
    unsigned clc;    /* the load address */
    unsigned top;    /* one past the highest address loaded in this file */
} Load;

static int put(Load* ld, unsigned w, char* why, size_t why_max) {
    if (ld->clc >= IMAGE_WORDS) return stopf(why, why_max, "a word beyond address 177777");
    ld->im->words[ld->clc] = (uint16_t)w;
    if (!ld->im->loaded || ld->clc < ld->im->low) ld->im->low = ld->clc;
    ld->im->loaded = 1;
    ld->clc++;
    if (ld->clc > ld->top) ld->top = ld->clc;
    return 0;
}

static bool in_refs(const MonRtLink* link, unsigned addr, const char** name) {
    for (size_t i = 0; i < link->n; i++) {
        const Symbol* s = &link->syms[i];
        if (s->defined) continue;
        for (size_t k = 0; k < s->nrefs; k++)
            if (s->refs[k] == addr) {
                *name = s->name;
                return true;
            }
    }
    return false;
}

static int ref(Load* ld, const char* name, char* why, size_t why_max) {
    Symbol* s = lookup(ld->link, name);
    if (!s && !(s = add(ld->link, name))) return stopf(why, why_max, "no memory");
    if (s->defined) return put(ld, s->value, why, why_max);
    if (s->nrefs == s->caprefs) {
        const size_t cap = s->caprefs ? s->caprefs * 2u : 8u;
        unsigned* p = realloc(s->refs, cap * sizeof *p);
        if (!p) return stopf(why, why_max, "no memory");
        s->refs = p;
        s->caprefs = cap;
    }
    s->refs[s->nrefs++] = ld->clc;
    /* The word stands until the symbol is defined; the run's dump has no such word left (all
     * references were defined), so what the RT loader puts there meanwhile is not shown. */
    return put(ld, 0, why, why_max);
}

static int entr(Load* ld, const char* name, char* why, size_t why_max) {
    Symbol* s = lookup(ld->link, name);
    if (s && s->defined) return stopf(why, why_max, "the symbol %s defined a second time (not measured)", name);
    if (!s && !(s = add(ld->link, name))) return stopf(why, why_max, "no memory");
    s->defined = true;
    s->value = ld->clc;
    for (size_t k = 0; k < s->nrefs; k++) ld->im->words[s->refs[k]] = (uint16_t)s->value;
    free(s->refs);
    s->refs = NULL;
    s->nrefs = s->caprefs = 0;
    return 0;
}

/* One unit, from the group after BEG to END. `skip`: read it through, load nothing. */
static int unit(Load* ld, Reader* r, bool skip, MonRtBrfResult* res, char* why, size_t why_max) {
    Group g;
    bool head = true;   /* only LONGF and LIBR groups so far */
    for (;;) {
        const int k = next_group(r, &g);
        if (k <= 0) return stopf(why, why_max, "the file ends inside a unit or holds a group that cannot be read (at byte %zu)", r->pos);
        if (g.control == G_END) {
            if (!g.checksum_ok) return stopf(why, why_max, "checksum error in a unit (the RT loader's message for it is not measured)");
            return 0;
        }
        if (g.control == G_LONGF || (head && g.control == G_LIBR)) continue;
        head = false;
        if (skip) continue;
        switch (g.control) {
        case G_LF:
            if (put(ld, g.w[0], why, why_max) != 0) return -1;
            break;
        case G_LR:
            if (put(ld, (ld->base + g.w[0] - 1u) & 0177777u, why, why_max) != 0) return -1;
            break;
        case G_LNF:
            for (unsigned i = 0; i < g.count; i++)
                if (put(ld, ((unsigned)g.lnf[2u * i] << 8) | g.lnf[2u * i + 1u], why, why_max) != 0) return -1;
            break;
        case G_AFL:
            ld->clc += g.w[0];
            if (ld->clc > IMAGE_WORDS) return stopf(why, why_max, "AFL beyond address 177777");
            if (ld->clc > ld->top) ld->top = ld->clc;
            break;
        case G_SRL:
            ld->clc = (ld->base + g.w[0] - 1u) & 0177777u;
            break;
        case G_AFR: {
            const unsigned at = (ld->base + g.w[1] - 1u) & 0177777u;
            const char* open_name = NULL;
            if (in_refs(ld->link, at, &open_name))
                return stopf(why, why_max, "AFR onto the reference to %s, not yet defined (not measured for the RT loader)", open_name);
            ld->im->words[at] = (uint16_t)(ld->im->words[at] + g.w[0]);
            break;
        }
        case G_ENTR:
            if (entr(ld, g.name, why, why_max) != 0) return -1;
            break;
        case G_REF:
            if (ref(ld, g.name, why, why_max) != 0) return -1;
            break;
        case G_MAIN:
            if (res->has_main) return stopf(why, why_max, "a second MAIN (%s) in one LOAD (not measured)", g.name);
            res->has_main = 1;
            snprintf(res->main_name, sizeof res->main_name, "%s", g.name);
            res->main_address = ld->clc;
            break;
        case G_STAMP:
            /* Text, not words for the segment: PLANC-1BANK-I01's unit 1 is BEG LONGF STAMP
             * ("PLANC-1BANK-I01 ") END, loaded at 54105 in run RTL2, and lane 2's word 54105 is
             * 146547, the first code word of the next unit loaded, not the text. */
            break;
        case G_LIBR:
            return stopf(why, why_max, "LIBR %s after a unit's first group (not measured)", g.name);
        default:
            return stopf(why, why_max, "the group %s (control %03o) in a loaded unit (not measured)", shapes[g.control].name, g.control);
        }
    }
}

int mon_rt_brf_load(MonRtLink* link, MonRtImage* image, const uint8_t* data, size_t len,
                    MonRtBrfResult* result, char* why, size_t why_max) {
    Reader r = {.d = data, .len = len};
    Load ld = {.link = link, .im = image};
    MonRtBrfResult dummy;
    Group g;
    if (!result) result = &dummy;
    memset(result, 0, sizeof *result);
    if (!link || !image) return stopf(why, why_max, "no linking table or segment");
    if (!image->words) {
        image->words = calloc(IMAGE_WORDS, sizeof *image->words);
        if (!image->words) return stopf(why, why_max, "no memory");
    }
    ld.clc = image->next;
    ld.top = image->next;
    for (;;) {
        const int k = next_group(&r, &g);
        if (k == 0) return stopf(why, why_max, "the file ends with no EOF group (not measured)");
        if (k < 0) return stopf(why, why_max, "a group that cannot be read at byte %zu", r.pos);
        if (g.control == G_EOF) break;
        if (g.control != G_BEG) return stopf(why, why_max, "the group %s outside a unit (not measured)", shapes[g.control].name);
        /* the unit's own LONGF and LIBR groups come first */
        ld.base = ld.top > ld.clc ? ld.top : ld.clc;
        ld.clc = ld.base;
        bool library = false, wanted = false;
        Reader peek = r;
        for (;;) {
            Group h;
            if (next_group(&peek, &h) != 1) break;
            if (h.control == G_LONGF) continue;
            if (h.control != G_LIBR) break;
            library = true;
            if (mon_rt_link_find(link, h.name, NULL) == 0) wanted = true;
        }
        if (unit(&ld, &r, library && !wanted, result, why, why_max) != 0) return -1;
    }
    if (ld.top > image->next) image->next = ld.top;
    if (image->loaded) image->high = image->next - 1u;
    return 0;
}
