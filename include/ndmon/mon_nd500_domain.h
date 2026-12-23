/*
 * mon_nd500_domain.h - the host calls that place and run an ND-500 domain for an ND-100 program's MON 60B (N500M).
 *
 * Why it exists (nd-lang plan page, question 42; Ronny's answer through the coordinator 2026-12-22: make `ND name`
 * work as SINTRAN does). On SINTRAN III, `ND name` runs ND-500-MON-J, an ND-100 program. It asks the ND-500 monitor
 * through 60B to place the domain, read its registers (10B), set a register (1B), start it (12B RUNN) and wait
 * until it stops. sintranx runs no ND-500 monitor of its own: it places and runs a domain itself for a bare name
 * (sintranx src/subsys/nd500/nd500.c, nd500_run_program). These calls let ndmonlib's 60B hand the domain to that same
 * placing, so a domain is placed one way only.
 *
 * Measured on lane 2 (lane B, 2026-12-22, `ND NC-A06` as SYSTEM, the debugger at the MON 60 146256B, WSL
 * ~/laneB-keep/q42/laneB-q42-calls.txt): 15B, 130B (the name, "NC-A06'"), 55B, 160B twice, 56B (its area holds the
 * start address 08000004), 10B (the block), 1B (register 47B := 0), 142B, 12B RUNN (back at P+2, A 0, its stop
 * reason area 0 0, when the domain had ended), 142B, 16B.
 *
 * The register block is the one 60B 10B reads (lane B, WSL ~/laneB-keep/q10b and q42): 53 registers of 32 bits, high
 * 16 bits first, in register-number order: 0 P, 1 L, 2 B, 3 R, 4-7 I1-I4, 8-11 A1-A4, 12-15 E1-E4, 16 ST1, 17 ST2,
 * 18 PS, 19 TOS, 20 LL, 21 HL, 22 THA, 23 CED, 24 CAD, 25 CES, 26 CAS, 27 MIC1, 28 MIC2, 29 OTE1, 30 OTE2, 31 CTE1,
 * 32 CTE2, 33 MTE1, 34 MTE2, 35 TEMM1, 36 TEMM2, 37-52 with no name in the monitor (ND-05.009.4 table 5: 37-38
 * microprogram registers, 39-48 a copy of program memory).
 */
#ifndef NDMON_MON_ND500_DOMAIN_H
#define NDMON_MON_ND500_DOMAIN_H

#include <stddef.h>
#include <stdint.h>

#include "mon_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MON_ND500_REGS 53u /* SINTRAN 5P-P2-MON60.NPL: SYMBOL NREGS=65 (octal) */

struct MonSession;

typedef enum MonNd500DomainState {
    MON_ND500_DOMAIN_RUNNING = 0, /* started, not stopped yet: the 60B that asked waits */
    MON_ND500_DOMAIN_STOPPED = 1, /* stopped; how and regs say how and where */
    MON_ND500_DOMAIN_FAILED = 2   /* why says why */
} MonNd500DomainState;

/* How a stopped domain ended. Only an end by the program itself was measured (NC-A06's EXIT on lane 2: RUNN's stop
 * reason 0 0); any other end stops the 60B by name in ndmonlib. */
typedef enum MonNd500DomainEnd {
    MON_ND500_END_PROGRAM = 0, /* the domain's program ended itself */
    MON_ND500_END_OTHER = 1    /* anything else (a trap, ESCAPE, an error): not measured */
} MonNd500DomainEnd;

/* A standard domain as DEFINE-STANDARD-DOMAIN (60B 127B) kept it, for place(): measured on lane 2 (ND-500 lane
 * 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md section 16) `ND ADA` (130B) looks up only
 * (PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:PSEG;1 (274B) and reads no DESC, :LINK or :DOM; P and THA are the ones the
 * 127B record gave (words 9-10 and 11-12), and the first 10B gave P 08003F69, THA 0804224E, PS 4C48000A, TEMM1
 * FFFFFA00, TEMM2 1F, every other register 0. 127B opened the file's :PSEG and :DSEG. How the segments are mapped
 * is NOT VALIDATED. */
typedef struct MonNd500StandardDomain {
    const char* name;  /* as 130B was given it, without the apostrophe ("ADA") */
    const char* pseg;  /* the program segment file, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:PSEG" */
    const char* dseg;  /* the data segment file, "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:DSEG" */
    uint32_t    p;     /* the start address from the 127B record */
    uint32_t    tha;   /* the trap handler address from the 127B record */
    const char* dom;   /* a standard domain that is one :DOM file (defined by 60B 161B): its file,
                        * "(DOMAIN-USER)PLANC-500-G00:DOM"; pseg and dseg are then NULL. NULL for a :PSEG and :DSEG
                        * pair (127B). */
} MonNd500StandardDomain;

typedef struct MonNd500DomainHost {
    void* ctx;
    /* Place the domain `name` (as the program gave it to 130B, without the apostrophe) for session s, and give its
     * registers as placed in regs (all 53). start is the start address the program gave 56B. 0: placed; -1: not,
     * why says why. std is NULL for a name placed from a DESCRIPTION-FILE entry or a :DOM file, and the standard
     * domain's record when 130B found the name in the standard-domain table (then name is the domain file). */
    int (*place)(void* ctx, struct MonSession* s, const char* name, uint32_t start,
                 const MonNd500StandardDomain* std, uint32_t regs[MON_ND500_REGS], char* why, size_t whyn);
    /* Start the placed domain with regs (the block after the program's 1B writes) and return at once; it runs on a
     * thread of the host's own. 0: started; -1: not, why says why. */
    int (*run)(void* ctx, struct MonSession* s, const uint32_t regs[MON_ND500_REGS], char* why, size_t whyn);
    /* Whether the domain started for s still runs. RUNNING: wait is filled with the wait to make (the host moves its
     * ticket and calls mon_wait_wake when the domain stops). STOPPED: how, and regs at the stop. */
    MonNd500DomainState (*poll)(void* ctx, struct MonSession* s, uint32_t regs[MON_ND500_REGS],
                                MonNd500DomainEnd* how, MonCallWait* wait, char* why, size_t whyn);
} MonNd500DomainHost;

#ifdef __cplusplus
}
#endif

#endif
