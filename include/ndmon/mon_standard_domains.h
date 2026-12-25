#ifndef NDMON_MON_STANDARD_DOMAINS_H
#define NDMON_MON_STANDARD_DOMAINS_H

/*
 * The standard domains of the system (ND-500 monitor DEFINE-STANDARD-DOMAIN, 60B 127B; started with 60B 130B).
 *
 * SINTRAN III keeps them in a segment on the pack, so they last over a restart: on lane 2 the entries are in
 * (SYSTEM)SEGFIL0:DATA at file byte 0x42612E, each the name with its apostrophe, the words 1D53 0042 0005, then P
 * and THA (ND-500 lane 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md section 16; the meaning
 * of 1D53 0042 0005 is NOT VALIDATED, so it is not kept). ndmonlib keeps them in the root, in
 * SINTRANX/STANDARD-DOMAINS.json:
 *
 *   {"domains": [{"name": "ADA", "file": "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00", "p": 134233961, "tha": 134488654}]}
 *
 * name: as the program gives it to 130B, without the apostrophe; file: the domain's file as 127B was given it; p and
 * tha: the start address and the trap handler address (decimal, as JSON has it).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MON_STANDARD_DOMAINS_FILE "STANDARD-DOMAINS.json"

typedef struct MonStandardDomain {
    char     name[32];
    char     file[80];
    uint32_t p;
    uint32_t tha;
    bool     dom;   /* defined by 60B 161B: file is one :DOM file, not a :PSEG and :DSEG pair (127B). In the
                     * file as "dom": true, left out for a pair. */
} MonStandardDomain;

/* Looks name up. 1: found, *out filled; 0: no such standard domain (also when the file is not there); -1: the file
 * is there but cannot be read as the table, why says why. */
int mon_standard_domain_find(const char* name, MonStandardDomain* out, char* why, size_t whyn);

/* The index-th standard domain in the table's order (0 first). 1: *out filled; 0: no such entry (also when the file
 * is not there); -1: the file cannot be read as the table, why says why. */
int mon_standard_domain_at(size_t index, MonStandardDomain* out, char* why, size_t whyn);

/* Adds d to the table (60B 127B). 1: added; 0: a standard domain of that name is there already (nothing changed);
 * -1: the table could not be read or written, why says why. */
int mon_standard_domain_define(const MonStandardDomain* d, char* why, size_t whyn);

#endif
