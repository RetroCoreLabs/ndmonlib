/*
 * mon_calling.h - how a CPU hands a monitor call its parameters and gets the results.
 *
 * Each call that has a `calling:` block in its YAML (metadata/calls/<n>B_<Name>.yaml) is split
 * in three parts:
 *
 *   fetch   (generated, one per CPU)  - reads the parameters where that CPU puts them into a
 *                                       plain C struct, MonArgs_<n>B
 *   work    (hand-written, shared)    - mon_work_<n>B_<Name>(ctx, &args): does the call; it never
 *                                       looks at registers, CALLG lists or memory layouts
 *   return  (generated, one per CPU)  - puts the results and the error back where that CPU
 *                                       expects them (ND-500: K and W1; ND-100: the skip and A)
 *
 * The generated code is in mon_calling_gen.h (static inline) and src/core/mon_calling_gen.c (the
 * arrays indexed by call number). It is written by tools/gen_mon_calling.py and checked in, so a
 * build needs no Python. Nothing is looked up by name or searched at run time.
 *
 * Design: nd-lang docs/design-nd100-monitor-frontend.md (plan step M5).
 */
#ifndef MON_CALLING_H
#define MON_CALLING_H

#include "mon_types.h"
#include <stdint.h>

/*
 * The caller's state at an ND-100 MON instruction. The ND-100 front end (nd100x, later) fills
 * the registers as the program had them at the MON and the two memory callbacks; after the call
 * it puts the registers back and continues at P+1, or at P+2 when skip is 1.
 *
 * Memory is the program's own space, addressed by 16-bit WORD address; a byte string starts on
 * a word and its first byte is the left (high) half of the word.
 */
typedef struct MonNd100 {
    void *cpu;
    uint16_t a, d, t, x, l, b;  /* registers at the MON; the return writes the results here */
    int skip;                   /* set by the return: 1 = go on at P+2 (the "skip return") */
    uint16_t (*read_word)(void *cpu, uint16_t word_addr);
    void (*write_word)(void *cpu, uint16_t word_addr, uint16_t val);
    /* The words of a parameter list (loc: list): the list entry and the word it points at. SINTRAN III
     * reads them through the ALTERNATIVE page table, whatever the program's own status bit 0 (PTM):
     * GET6 (L07 resident 000360B) sets the level's PCR from the program's ACTPRI (TRR PCR, 000406B) and
     * the fetch at 000645B-000673B is LDA I ,B n with BSET ONE SSPTM, cleared only around each STA into
     * its working field (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/resident/
     * SINTRAN-DATA_commoncode.dis). Measured on lane 2 with nd-lang probes ESPLG, ESPLH, ESPLI (after
     * MON 33B a 1-bank program's list is taken from page table 2; nd-lang
     * docs/measurements/core-round30-2026-12-14.md section 1). A parameter TEXT is read the same way, the list
     * entry that points at it and its bytes (loc: list, kind: text) and the bytes at the address in a
     * register (loc: reg_addr, kind: text): nd-lang probe M2SGR on lane 2 (2026-12-22) wrote a name behind
     * page table 2 only, after MON 33B, and 322B found that name and 50B opened that file. The other
     * input word arrays (loc: list, kind: int_array, io: I) are read the same way too: probe M2SGU case 1 (56B
     * took its five words from page table 2). OUTPUTS go there as well: M2SGU found 57B's five words and
     * 262B's buffer written behind page table 2 only, and the program's own page left 0; those go through
     * write_list_word below. Areas (mon_area_get) and double words are read here too: probe M2SGX cases 1 and 2
     * (221B's page count and 10B's block came from page table 2). So are input buffers at a register address: probes
     * M2IB and M2IC (3B's and 4B's tables, 25B's block). NULL: the host has one page table for the program (a test,
     * an ND-100 front end without page tables), and read_word is used. */
    uint16_t (*read_list_word)(void *cpu, uint16_t word_addr);
    /* The writer beside read_list_word: SINTRAN III writes a call's outputs through the same alternative page table.
     * Measured on lane 2 after MON 33B (2026-12-22): 57B's five words at a list address and 262B's buffer at X (probe
     * M2SGU), 25B's block at X (M2IC), 7B's block in an area at X and 256B's text at A (M2WB), each written behind
     * page table 2 only. Every output the generated returns and mon_area_put write goes through it. NULL: write_word
     * is used, as read_word is for a NULL read_list_word; and when read_list_word is given, each word is read back
     * through it: a word it does not see was meant for page table 2, so it is put back and out_unseen is set
     * (mon_nd100_put_word), and mon_nd100_dispatch_call stops the call by name (ndmonlib docs/BUGS.md M183). */
    void (*write_list_word)(void *cpu, uint16_t word_addr, uint16_t val);
    /* Set by mon_nd100_put_word as above; cleared and read by mon_nd100_dispatch_call. */
    int out_unseen;
    uint16_t out_unseen_addr;
} MonNd100;

/* A parameter-list word: through read_list_word when the host gives one, else read_word. */
static inline uint16_t mon_nd100_list_word(MonNd100 *c, uint16_t word_addr) {
    return c->read_list_word ? c->read_list_word(c->cpu, word_addr) : c->read_word(c->cpu, word_addr);
}

/* An output word: through write_list_word when the host gives one, else write_word. With read_list_word and no
 * write_list_word the word is read back through read_list_word; if it is not seen there, the two page tables map
 * different pages at that address (after MON 33B), SINTRAN would have written it behind page table 2, and the own
 * word is put back and out_unseen set, so the call stops by name instead of leaving a wrong word (BUGS.md M183). */
static inline void mon_nd100_put_word(MonNd100 *c, uint16_t word_addr, uint16_t val)
{
    if (c->write_list_word)
    {
        c->write_list_word(c->cpu, word_addr, val);
        return;
    }
    const uint16_t old = c->read_list_word ? c->read_word(c->cpu, word_addr) : 0u;
    c->write_word(c->cpu, word_addr, val);
    if (c->read_list_word && c->read_list_word(c->cpu, word_addr) != val)
    {
        c->write_word(c->cpu, word_addr, old);
        if (!c->out_unseen)
        {
            c->out_unseen = 1;
            c->out_unseen_addr = word_addr;
        }
    }
}

/*
 * An area of the program's memory whose length the work part decides when it runs (kind: area
 * in the YAML; 7B ReadBlock and 10B WriteBlock move one block, whose size 76B set). The fetch
 * fills it in; the work part moves bytes with mon_area_put / mon_area_get and never sees how
 * the CPU addresses memory. ND-100: a word address, two bytes a word, left byte first. ND-500:
 * a byte address.
 */
typedef struct MonArea {
    MonContext *ctx;   /* ND-500: bytes through ctx->read_byte / ctx->write_byte; NULL on the ND-100 */
    MonNd100 *c;       /* ND-100: words through c->read_word / c->write_word; NULL on the ND-500 */
    uint32_t addr;     /* ND-100: word address; ND-500: byte address */
} MonArea;

/* n bytes from src into the area, from its start (n even on the ND-100: whole words). */
void mon_area_put(const MonArea *area, const uint8_t *src, uint32_t n);
/* n bytes of the area, from its start, into dst. */
void mon_area_get(const MonArea *area, uint8_t *dst, uint32_t n);

/* One entry per call number: fetch, work and return for that CPU, or NULL (no calling form). */
typedef MonResult (*MonNd100Entry)(MonContext *ctx, MonNd100 *cpu);
typedef MonResult (*MonNd500Entry)(MonContext *ctx);

/* The ND-100 MON instruction holds 8 bits of call number. */
#define MON_ND100_CALLS 256u
#define MON_ND500_CALLS 512u

extern MonNd100Entry const mon_nd100_calls[MON_ND100_CALLS];
extern MonNd500Entry const mon_nd500_calls[MON_ND500_CALLS];
/* 1 for a call whose YAML has a calling.nd100 block but whose handler has no work part yet
 * (generated): mon_nd100_no_form names that reason. */
extern const unsigned char mon_nd100_form_waiting[MON_ND100_CALLS];
/* The YAML name of each call in mon_nd100_calls (generated), NULL for none: the call log's name for a
 * call the registry does not hold. */
extern const char *const mon_nd100_call_names[MON_ND100_CALLS];

/* Stops the call by name: a call with no ND-100 calling form is never guessed. */
MonResult mon_nd100_no_form(MonContext *ctx, MonNd100 *cpu);

/*
 * A monitor call the host program carries out itself for its ND-100 programs (sintranx: 175B
 * UserDef5), the ND-100 counterpart of mon_register. mon_nd100_dispatch_call looks here when the
 * number has no generated entry. 0 taken; -1 refused: the number has a generated entry, or is
 * above 377B. NULL takes the host's entry out (mon_nd100_no_form again).
 *
 * The entry works as a generated one: it sets c->skip (0 or 1) and the result registers and
 * returns; to wait it sets ctx->wait_requested and ctx->wait_device and leaves the rest. It runs
 * with ctx->session served.
 *
 * One table per process, not in MonSystem or MonSession: like the handler registry it belongs to
 * the host program and not to SINTRAN III (mon_session.h). Set it after mon_init (which empties
 * it, as it does the registry) and before the first program runs; it has no lock and is only read
 * after that.
 */
int mon_nd100_set_host_call(uint32_t mon_number, MonNd100Entry entry);

/* Empties the host's table (mon_init, mon_shutdown). */
void mon_nd100_clear_host_calls(void);

/*
 * Runs MON n for an ND-100 program: ctx->mon_number = n (0..377B). The front end sets ctx's
 * cpu/machine pointers; arg_count and arg_addresses are not used on the ND-100.
 */
MonResult mon_nd100_dispatch_call(MonContext *ctx, MonNd100 *cpu);

/* The session ctx->session is served for the length of the call, and the program's registers
 * at the call are noted in its record (mon_session.h), before the work part runs. */
static inline MonResult mon_nd100_dispatch(MonContext *ctx, MonNd100 *cpu)
{
    return mon_nd100_dispatch_call(ctx, cpu);
}

#endif /* MON_CALLING_H */
