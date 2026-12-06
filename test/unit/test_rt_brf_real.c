/*
 * test_rt_brf_real.c - the RT LOADER's LOAD (mon_rt_brf.h) against the real load on lane 2:
 * CHATSV, CHATLIB, XMP-100-1-B02, MON-CALL-1B-A00 and PLANC-1BANK-I01 onto one new segment, then
 * every word compared with the segment's OCTAL-DUMP and every symbol with WRITE-SYMBOLS (nd-lang
 * docs/measurements/rt-brf-load-lane2-2026-12-06.md, run RTL2).
 *
 * The files are Norsk Data's and the chat program's and are not in this repository. Set
 * NDMON_RT_BRF_DIR to a folder holding CHATSV.BRF, CHATLIB.BRF, XMP-100-1-B02.BRF,
 * MON-CALL-1B-A00.BRF, PLANC-1BANK-I01.BRF and the run's RTDUMP.TEXT and RTSYM.TEXT as taken off
 * the pack (bit 7 is stripped here). Without it the test exits 77 (ctest: skipped) and says so.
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

static uint8_t* slurp(const char* dir, const char* name, size_t* n) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* p = NULL;
    size_t cap = 0;
    *n = 0;
    for (;;) {
        if (*n + 65536u > cap) {
            cap = cap * 2u + 65536u;
            uint8_t* q = realloc(p, cap + 1u);
            if (!q) {
                free(p);
                fclose(f);
                return NULL;
            }
            p = q;
        }
        const size_t got = fread(p + *n, 1, cap - *n, f);
        *n += got;
        if (got == 0) break;
    }
    fclose(f);
    p[*n] = 0;
    return p;
}

/* The measured C.LADR after each LOAD (WRITE-LOAD-ADDRESS 134, run RTL2). */
static const struct {
    const char* file;
    unsigned next;
} files[] = {
    {"CHATSV.BRF", 044201},          {"CHATLIB.BRF", 045433},          {"XMP-100-1-B02.BRF", 050572},
    {"MON-CALL-1B-A00.BRF", 054105}, {"PLANC-1BANK-I01.BRF", 060104},
};

int main(void) {
    const char* dir = getenv("NDMON_RT_BRF_DIR");
    if (!dir || !*dir) {
        printf("rt_brf_real: NOT RUN - NDMON_RT_BRF_DIR is not set (the real files are not in the repository)\n");
        return 77;
    }
    MonRtLink* link = mon_rt_link_new();
    MonRtImage im = {0};
    MonRtBrfResult res, main_res = {0};
    char why[300], what[400];
    size_t n;

    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        uint8_t* data = slurp(dir, files[i].file, &n);
        snprintf(what, sizeof what, "%s is there", files[i].file);
        check(data != NULL, what);
        if (!data) continue;
        why[0] = '\0';
        const int r = mon_rt_brf_load(link, &im, data, n, &res, why, sizeof why);
        snprintf(what, sizeof what, "LOAD %s: %s", files[i].file, why);
        check(r == 0, what);
        snprintf(what, sizeof what, "C.LADR after %s: want %o, got %o", files[i].file, files[i].next, im.next);
        check(im.next == files[i].next, what);
        if (res.has_main) main_res = res;
        free(data);
    }
    check(im.low == 0 && im.high == 060103, "L.ADR 0, U.ADR 60103 at the end");
    check(main_res.has_main && strcmp(main_res.main_name, "CHATSER") == 0 && main_res.main_address == 041102,
          "MAIN CHATSER at 41102 (START ADDRESS 41102B on lane 2)");
    snprintf(what, sizeof what, "WRITE-REFERENCES empty: %zu undefined", mon_rt_link_undefined_count(link));
    check(mon_rt_link_undefined_count(link) == 0, what);

    /* Every word against OCTAL-DUMP: lines "%7o:" then eight words "%7o", CR LF. */
    uint8_t* dump = slurp(dir, "RTDUMP.TEXT", &n);
    check(dump != NULL, "RTDUMP.TEXT is there");
    if (dump && im.words) {
        for (size_t i = 0; i < n; i++) dump[i] &= 0177u;
        unsigned words = 0, wrong = 0;
        char* save = NULL;
        for (char* line = strtok_r((char*)dump, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            char* colon = strchr(line, ':');
            if (!colon) continue;
            unsigned addr = (unsigned)strtoul(line, NULL, 8);
            char* p = colon + 1;
            for (;;) {
                char* e;
                unsigned long w = strtoul(p, &e, 8);
                if (e == p) break;
                if (addr <= 0177777u && im.words[addr] != (uint16_t)w) {
                    if (wrong < 20u) printf("  word %06o: lane 2 %06lo, here %06o\n", addr, w, im.words[addr]);
                    wrong++;
                }
                addr++;
                words++;
                p = e;
            }
        }
        snprintf(what, sizeof what, "OCTAL-DUMP: %u words compared, %u differ", words, wrong);
        check(words == 060104u && wrong == 0u, what);
        printf("rt_brf_real: %u words compared, %u differ\n", words, wrong);
    }
    free(dump);

    /* Every symbol against WRITE-SYMBOLS: " %-8s %5o %5o" (name, value, segment), newest first. */
    uint8_t* syms = slurp(dir, "RTSYM.TEXT", &n);
    check(syms != NULL, "RTSYM.TEXT is there");
    if (syms) {
        for (size_t i = 0; i < n; i++) syms[i] &= 0177u;
        size_t index = 0, wrong = 0;
        char* save = NULL;
        for (char* line = strtok_r((char*)syms, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            char name[16];
            unsigned value = 0, seg = 0;
            if (sscanf(line, "%15s %o %o", name, &value, &seg) != 3) continue;
            unsigned have = 0;
            const char* ours = mon_rt_link_defined(link, index, &have);
            if (!ours || strcmp(ours, name) != 0 || have != value) {
                if (wrong < 20u) printf("  symbol %zu: lane 2 %s %o, here %s %o\n", index, name, value, ours ? ours : "-", have);
                wrong++;
            }
            index++;
        }
        unsigned dummy;
        snprintf(what, sizeof what, "WRITE-SYMBOLS: %zu symbols, %zu differ, %s more here", index, wrong,
                 mon_rt_link_defined(link, index, &dummy) ? "some" : "none");
        check(index == 124u && wrong == 0u && !mon_rt_link_defined(link, index, &dummy), what);
    }
    free(syms);
    mon_rt_image_free(&im);
    mon_rt_link_free(link);
    printf("rt_brf_real: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
