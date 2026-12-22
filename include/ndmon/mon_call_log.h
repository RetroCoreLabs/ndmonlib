/*
 * mon_call_log.h - the monitor-call log of a session: every call, in order, with its inputs and
 * outputs, written as text to a sink the host gives (sintranx: one file per program run).
 *
 * For each call:
 *   #<n> <machine> MON <number>B <name>  return to <address>B
 *   in     ND-100: the registers A D T X L B; ND-500 (and .snx): the argument addresses
 *   read   every word, halfword or byte the call read from the program's memory, in order;
 *   write  ... and wrote; runs of neighbouring addresses on one line, the bytes also as text
 *          (bit 7 off, '.' for a byte that does not print)
 *   out    ND-100: the registers after; ND-500: W1, K and the error code the call set
 *   return ND-100: skip (P+2) or P+1 (with the code in A); ND-500: ok or the error code;
 *          a call that waits ("made again"), a stop by name, the program's end
 * All numbers octal with a B suffix: ND-100 words 6 digits, ND-500 words 11, bytes 3.
 *
 * The inputs and outputs are what the call itself read and wrote: the log wraps the memory and
 * register callbacks of the MonContext (and of MonNd100) for the length of the call, so a
 * hand-written handler is logged as fully as a generated one. Off, it costs one test per call.
 * The log runs on the thread that makes the calls (the kernel thread in sintranx).
 */
#ifndef MON_CALL_LOG_H
#define MON_CALL_LOG_H

#include "mon_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct MonSession;
struct MonNd100;

/* Receives the log's text, a whole call at a time (several lines, each ending in LF). */
typedef void (*MonCallLogWrite)(void *host, const char *text, size_t n);

/* Switch the log on for a session: machine is the label on each call ("ND-100", "ND-500",
 * ".snx"; at most 15 characters). The call count starts at 1. 0, or -1 for a bad argument. */
int mon_call_log_on(struct MonSession *s, const char *machine, MonCallLogWrite write, void *host);
/* Switch it off; the sink is not called again. */
void mon_call_log_off(struct MonSession *s);
bool mon_call_log_is_on(const struct MonSession *s);

/* ---- used by the two dispatchers (mon_dispatch, mon_nd100_dispatch_call) ---- */

typedef struct MonCallLogEvent {
    uint32_t addr;
    uint32_t value;
    uint8_t  write; /* 0 read, 1 write */
    uint8_t  width; /* bytes: 1, 2 or 4; ND-100: 2, word addressed */
    uint8_t  phys;  /* ND-500 physical access (read_phys_*) */
} MonCallLogEvent;

typedef struct MonCallLogRecord {
    bool                     on;
    struct MonSession       *session;
    MonContext              *ctx;
    struct MonNd100         *nd100;      /* NULL: an ND-500 / .snx call */
    struct MonCallLogRecord *outer;      /* the call this one is made inside, if any */
    MonCallLogEvent         *events;
    size_t                   count, room;
    size_t                   lost;       /* events not kept: no memory */
    uint16_t                 regs_in[6]; /* A D T X L B */
    int                      k_set, k;   /* ND-500: set_k_flag called, its value */
    int                      i1_set;
    uint32_t                 i1;
    /* the callbacks the call had, put back at the end */
    uint32_t (*read_word)(void *cpu, uint32_t addr);
    void (*write_word)(void *cpu, uint32_t addr, uint32_t val);
    uint16_t (*read_halfword)(void *cpu, uint32_t addr);
    void (*write_halfword)(void *cpu, uint32_t addr, uint16_t val);
    uint8_t (*read_byte)(void *cpu, uint32_t addr);
    void (*write_byte)(void *cpu, uint32_t addr, uint8_t val);
    uint32_t (*read_phys_word)(void *machine, uint32_t phys);
    void (*write_phys_word)(void *machine, uint32_t phys, uint32_t val);
    uint8_t (*read_phys_byte)(void *machine, uint32_t phys);
    void (*write_phys_byte)(void *machine, uint32_t phys, uint8_t val);
    void (*set_k_flag)(void *cpu, int value);
    void (*set_i1)(void *cpu, uint32_t value);
    uint16_t (*nd100_read_word)(void *cpu, uint16_t word_addr);
    uint16_t (*nd100_read_list_word)(void *cpu, uint16_t word_addr);
    void (*nd100_write_list_word)(void *cpu, uint16_t word_addr, uint16_t val);
    void (*nd100_write_word)(void *cpu, uint16_t word_addr, uint16_t val);
} MonCallLogRecord;

/* Before the call (the session served): takes the inputs and wraps the callbacks when the
 * session's log is on. nd100 NULL for an ND-500 call. */
void mon_call_log_begin(MonCallLogRecord *rec, MonContext *ctx, struct MonNd100 *nd100);
/* After it: puts the callbacks back and writes the call to the sink. */
void mon_call_log_end(MonCallLogRecord *rec, MonResult result);

#endif /* MON_CALL_LOG_H */
