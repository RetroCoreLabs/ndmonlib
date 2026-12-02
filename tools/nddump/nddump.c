/*
 * nddump - reads the dump of an ended program (docs/dump-files.md).
 *
 *   nddump FILE                          the text report
 *   nddump -l FILE                       the blocks: name, version, flags, length, good or damaged
 *   nddump -b NAME FILE                  one block: JSON as text, anything else in hex
 *   nddump -m SPACE ADDRESS BYTES FILE   memory (the numbers octal, or 0x hex): byte addresses
 *   nddump -d FILE FILE                  two dumps compared: the blocks that differ
 *
 * Exit: 0 it went well (-d: equal), 1 a damaged dump (-d: different), 2 a usage error.
 */
#include "ndmon/mon_dump.h"
#include "ndmon/mon_file_table.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct Dump {
    uint8_t    *p;
    size_t      n;
    MonDumpFile f;
} Dump;

static int load(const char *path, Dump *d)
{
    char why[256] = "";
    if (mon_file_host_load(path, 64u * 1024u * 1024u, &d->p, &d->n) != 0) {
        fprintf(stderr, "nddump: %s could not be read\n", path);
        return 1;
    }
    if (mon_dump_file_open(&d->f, d->p, d->n, why, sizeof why) != 0) {
        fprintf(stderr, "nddump: %s: %s\n", path, why);
        free(d->p);
        d->p = NULL;
        return 1;
    }
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "nddump FILE | -l FILE | -b NAME FILE | -m SPACE ADDRESS BYTES FILE | -d FILE FILE\n");
    return 2;
}

static void hex(const uint8_t *p, size_t n, uint32_t at)
{
    for (size_t i = 0; i < n; i += 16u) {
        printf("%011oB ", (unsigned)(at + i));
        for (size_t k = i; k < i + 16u; k++) {
            if (k < n) printf(" %02X", p[k]);
            else printf("   ");
        }
        printf("  ");
        for (size_t k = i; k < i + 16u && k < n; k++) {
            const int c = p[k] & 0x7F;
            (void)putchar(c >= 0x20 && c < 0x7F ? c : '.');
        }
        (void)putchar('\n');
    }
}

static int report(Dump *d)
{
    for (size_t i = d->f.text_at; i < d->f.text_end; i++) {
        if (d->p[i] != '\r') (void)putchar(d->p[i]);
    }
    return 0;
}

static int list(Dump *d)
{
    char why[256];
    MonDumpBlock b;
    int bad = 0;
    for (;;) {
        const int r = mon_dump_file_next(&d->f, &b, why, sizeof why);
        if (r == 0) return bad;
        if (r < 0) {
            printf("%s\n", why);
            return 1;
        }
        printf("%s version %u flags %u %u bytes%s%s%s\n", b.name, (unsigned)b.version, (unsigned)b.flags,
               (unsigned)b.length, b.crc_ok ? "" : " DAMAGED",
               (b.flags & MON_DUMP_FLAG_NOT_MADE) ? " (could not be made)" : "",
               (b.flags & MON_DUMP_FLAG_CUT) ? " (cut)" : "");
        if (!b.crc_ok) bad = 1;
    }
}

static int one_block(Dump *d, const char *name)
{
    char why[256] = "no such block";
    MonDumpBlock b;
    if (mon_dump_file_find(&d->f, name, &b, why, sizeof why) != 1) {
        fprintf(stderr, "nddump: %s\n", why);
        return 1;
    }
    if (!b.crc_ok) fprintf(stderr, "nddump: block %s is damaged\n", b.name);
    if ((b.flags & MON_DUMP_FLAG_NOT_MADE) || (b.length && (b.data[0] == '{' || b.data[0] == '['))) {
        (void)fwrite(b.data, 1, b.length, stdout);
        (void)putchar('\n');
    } else {
        hex(b.data, b.length, 0);
    }
    return b.crc_ok ? 0 : 1;
}

static int memory(Dump *d, char space, uint32_t address, uint32_t count)
{
    char why[256] = "no memory in this dump";
    MonDumpBlock b;
    if (mon_dump_file_find(&d->f, "MEM ", &b, why, sizeof why) != 1) {
        fprintf(stderr, "nddump: %s\n", why);
        return 1;
    }
    if (!b.crc_ok) fprintf(stderr, "nddump: the memory block is damaged\n");
    while (count) {
        const uint8_t *data;
        uint32_t page_bytes = 0;
        bool zero;
        if (b.length < 4u) return 1;
        /* the page size stands first; a look at any page gives it */
        (void)mon_dump_memory_page(&b, space, 0xFFFFFFFFu, &data, &page_bytes, &zero);
        if (page_bytes == 0 || page_bytes > 65536u) return 1;
        const uint32_t in = address % page_bytes;
        uint32_t n = page_bytes - in;
        if (n > count) n = count;
        const int r = mon_dump_memory_page(&b, space, address / page_bytes, &data, &page_bytes, &zero);
        if (r == 1 && data) hex(data + in, n, address);
        else printf("%011oB  %s (%u bytes)\n", (unsigned)address, r == 1 ? "zeros" : r == 0 ? "not in the dump" : "damaged",
                    (unsigned)n);
        address += n;
        count -= n;
    }
    return b.crc_ok ? 0 : 1;
}

static int compare(Dump *a, Dump *b)
{
    char why[256] = "";
    MonDumpBlock x, y;
    int differ = 0;
    MonDumpFile f = a->f;
    for (;;) {
        const int r = mon_dump_file_next(&f, &x, why, sizeof why);
        if (r <= 0) {
            if (r < 0) printf("%s\n", why);
            break;
        }
        const int s = mon_dump_file_find(&b->f, x.name, &y, why, sizeof why);
        if (s != 1) {
            printf("%s only in the first\n", x.name);
            differ = 1;
        } else if (x.length != y.length || memcmp(x.data, y.data, x.length) != 0) {
            printf("%s differs (%u and %u bytes)\n", x.name, (unsigned)x.length, (unsigned)y.length);
            differ = 1;
        }
    }
    f = b->f;
    while (mon_dump_file_next(&f, &y, why, sizeof why) == 1) {
        if (mon_dump_file_find(&a->f, y.name, &x, why, sizeof why) != 1) {
            printf("%s only in the second\n", y.name);
            differ = 1;
        }
    }
    return differ;
}

/* Octal, with or without B, or 0x hex. */
static int number(const char *s, uint32_t *v)
{
    char *end;
    const int base = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 8;
    const unsigned long x = strtoul(s, &end, base);
    if (end == s || (*end && strcmp(end, "B") != 0) || x > 0xFFFFFFFFul) return -1;
    *v = (uint32_t)x;
    return 0;
}

int main(int argc, char **argv)
{
    Dump d = { 0 }, e = { 0 };
    uint32_t at = 0, n = 0;
    int rc;
    if (argc == 2 && argv[1][0] != '-') {
        if (load(argv[1], &d) != 0) return 1;
        rc = report(&d);
    } else if (argc == 3 && strcmp(argv[1], "-l") == 0) {
        if (load(argv[2], &d) != 0) return 1;
        rc = list(&d);
    } else if (argc == 4 && strcmp(argv[1], "-b") == 0) {
        if (load(argv[3], &d) != 0) return 1;
        rc = one_block(&d, argv[2]);
    } else if (argc == 6 && strcmp(argv[1], "-m") == 0 && argv[2][0] && !argv[2][1] && number(argv[3], &at) == 0 &&
               number(argv[4], &n) == 0) {
        if (load(argv[5], &d) != 0) return 1;
        rc = memory(&d, argv[2][0], at, n);
    } else if (argc == 4 && strcmp(argv[1], "-d") == 0) {
        if (load(argv[2], &d) != 0) return 1;
        if (load(argv[3], &e) != 0) {
            free(d.p);
            return 1;
        }
        rc = compare(&d, &e);
    } else {
        return usage();
    }
    free(d.p);
    free(e.p);
    return rc;
}
