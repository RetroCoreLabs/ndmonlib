/*
 * mon_dump.h - the dump of a program that was ended: written, read and listed.
 *
 * A dump is one file: a text report a person reads in any editor, then binary blocks. The form
 * is described in docs/dump-files.md. Nothing here knows a CPU: the emulator gives registers,
 * frames, memory pages and tables through the functions below, and ndmonlib adds what it holds
 * itself (program, session, open files, the last monitor calls, the last terminal output).
 *
 * How one is made (the threads are those of the run libraries' mon_enter hook):
 *   1. mon_dump_new and the CPU's part, on the thread that ran the CPU;
 *   2. mon_dump_begin, where ndmonlib calls are allowed: the session's part, the name, the file;
 *   3. mon_dump_assemble, on the CPU's thread: the bytes of the file (up to 32 MB);
 *   4. mon_dump_write_piece, where ndmonlib calls are allowed, again and again until it does not
 *      return 1: each writes at most MON_DUMP_PIECE bytes, so that another session's calls come in
 *      between two pieces;
 *   5. mon_dump_end, where ndmonlib calls are allowed: the older dumps;
 *   6. mon_dump_free.
 * A failure in any step gives a reason and ends the dump, never the program.
 */
#ifndef MON_DUMP_H
#define MON_DUMP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

struct MonSession;

#define MON_DUMP_MAX_BYTES (32u * 1024u * 1024u) /* the whole file */
#define MON_DUMP_KEEP      10u                   /* complete dumps of one user */
#define MON_DUMP_PIECE     (256u * 1024u)        /* bytes of one mon_dump_write_piece */
#define MON_DUMP_TYPE      "DUMP"
/* A file of ours with no END block, not written to for this long, was cut off when its host
 * ended: the next dump of the user deletes it. */
#define MON_DUMP_CUT_OFF_SECONDS 600

/* Block flags */
#define MON_DUMP_FLAG_NOT_MADE 1u /* the data is the reason as text */
#define MON_DUMP_FLAG_CUT      2u /* not all of it is here (the size limit) */

/* The kinds of program (the first line of the file). */
#define MON_DUMP_KIND_ND100  "100"
#define MON_DUMP_KIND_ND500  "500"
#define MON_DUMP_KIND_NATIVE "snx"

typedef struct MonDump MonDump;

/* How it went: name is "LED-NEW-001:DUMP" when a complete dump was written, else "" with why. */
typedef struct MonDumpResult {
    char name[32];
    char why[200];
} MonDumpResult;

/* ---- Making one ------------------------------------------------------------------------- */

/* NULL when there is no memory for it. */
MonDump *mon_dump_new(const char *kind);
void mon_dump_free(MonDump *d);

/* The sections of the report the emulator fills, in the order they are printed. */
typedef enum MonDumpSection {
    MON_DUMP_WHY = 0,     /* why it ended, in the words on the screen */
    MON_DUMP_WHERE,       /* where: segment and octal address */
    MON_DUMP_INSTRUCTION, /* the failing instruction */
    MON_DUMP_REGISTERS,
    MON_DUMP_CALLS,       /* the call chain */
    MON_DUMP_NOTES,       /* what could not be taken */
    MON_DUMP_SECTIONS
} MonDumpSection;

/* One line (or several, parted by LF) of a section of the report. */
void mon_dump_say(MonDump *d, MonDumpSection section, const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 3, 4)))
#endif
    ;

/* A text under a key of a JSON block ("STOP", "VERS", "REGS", ...). */
void mon_dump_set(MonDump *d, const char *block, const char *key, const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 4, 5)))
#endif
    ;

/* A register: in REGS as "name": "nnnB", and in the report (several on a line) when shown. */
void mon_dump_register(MonDump *d, const char *name, uint32_t value, bool shown);

/* A frame of the call chain: in CALL and in the report. text may be NULL. */
void mon_dump_frame(MonDump *d, uint32_t address, uint32_t base, const char *text);

/* An address of the last instructions, oldest first (LAST). */
void mon_dump_last_address(MonDump *d, uint32_t address);

/* A binary block (copied), and one that could not be made. */
int mon_dump_binary(MonDump *d, const char *block, uint16_t version, const void *data, size_t n);
void mon_dump_not_made(MonDump *d, const char *block, const char *reason);

/* Memory. First the page size, then pages in the order of their worth (the pages round the stack
 * and the registers first): space is a letter the emulator chooses ('P', 'D', '0'..'3'). A page
 * given again is left out; one whose physical page is already here, or all 0, is stored as a
 * mark. 0; -1 when the size limit is reached: the block is marked as cut and the page is left
 * out (mon_dump_pages_left_out counts it). */
void mon_dump_memory(MonDump *d, uint32_t page_bytes);
int mon_dump_page(MonDump *d, char space, uint32_t virtual_page, uint32_t physical_page,
                  const uint8_t *data);

/* Steps 2 to 5 above. begin: 0, or -1 (res->why: no user, no folder, ...). write_piece: 1 more to
 * write, 0 all written, -1 (res->why). end: res->name is set when the dump is complete. A NULL
 * session is the console session. */
int mon_dump_begin(MonDump *d, struct MonSession *session, MonDumpResult *res);
int mon_dump_assemble(MonDump *d, MonDumpResult *res);
int mon_dump_write_piece(MonDump *d, MonDumpResult *res);
void mon_dump_end(MonDump *d, MonDumpResult *res);

/* The assembled bytes (after mon_dump_assemble). */
const uint8_t *mon_dump_bytes(const MonDump *d, size_t *n);
/* Pins the date of the report and of PROG (Unix seconds); for tests. */
void mon_dump_pin_time(MonDump *d, int64_t when);

/* ---- The rings (kept for every session, always) ------------------------------------------- */

struct MonContext;

/* Around a monitor call, by the dispatch: begin gives the index of the record for end. */
uint32_t mon_call_ring_begin(const struct MonContext *ctx, const uint16_t *nd100_regs);
void mon_call_ring_end(uint32_t index, const struct MonContext *ctx, int result,
                       const uint16_t *nd100_regs);
/* A word argument the generated ND-500 fetch has read: noted and given back. */
uint32_t mon_call_ring_value(uint32_t argument, uint32_t value);
/* A byte written to the own terminal. */
void mon_console_ring_put(uint8_t byte);

/* ---- Reading one ---------------------------------------------------------------------------- */

typedef struct MonDumpFile {
    const uint8_t *p;
    size_t         n;
    char           kind[4];
    size_t         text_at;  /* the report: from here */
    size_t         text_end; /* to here */
    size_t         pos;      /* of the next block */
    bool           ended;    /* END was met */
} MonDumpFile;

typedef struct MonDumpBlock {
    char           name[5];
    uint16_t       version;
    uint16_t       flags;
    uint32_t       length;
    bool           crc_ok;
    const uint8_t *data;
} MonDumpBlock;

/* The first line and the text. 0, or -1 with why (not a dump, a version we cannot read, cut off
 * inside the text). Reads only inside p[0..n). */
int mon_dump_file_open(MonDumpFile *f, const uint8_t *p, size_t n, char *why, size_t why_max);
/* The next block: 1 and the block (look at crc_ok), 0 after END, -1 with why (cut off, or bytes
 * after END). */
int mon_dump_file_next(MonDumpFile *f, MonDumpBlock *b, char *why, size_t why_max);
/* The block of that name: 1, 0 none, -1 with why. */
int mon_dump_file_find(const MonDumpFile *f, const char *name, MonDumpBlock *b, char *why,
                       size_t why_max);

/* A page of a MEM block: the data of the page (page_bytes of it), or NULL with *zero set for a
 * page of zeros. 1 found, 0 not in the dump, -1 the block is damaged. */
int mon_dump_memory_page(const MonDumpBlock *mem, char space, uint32_t virtual_page,
                         const uint8_t **data, uint32_t *page_bytes, bool *zero);

/* SHELL-DUMPS (no argument) and SHELL-DUMP <name>, the shells' own commands: the dumps of the
 * logged-in user, or the report of one. 0, or 1 when it could not be done (said on out). */
int mon_dump_command(FILE *out, int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* MON_DUMP_H */
