/*
 * mon_nd500_state.h - the ND-500 CPUs of one SINTRAN III system, as SINTRAN keeps them between
 * calls: whether SINTRAN has started each CPU since the system start, and the MON 60B (N500M)
 * reservation of it.
 *
 * Why it is kept: on lane 2 (SINTRAN III VSX/500 L on nd100x with its ND-5000) the answer of MON 60B
 * from an ND-100 program depends on whether SINTRAN has started its ND-500 since the boot. The first
 * ND-500 use after the boot printed "> Loading Control Store" and "> Loading Swapper" (nd-lang
 * docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md section 3). A SINTRAN III system has
 * up to 4 ND-500 CPUs (Ronny, 2026-12-18: "we need to keep a started state for all CPUs (up to 4
 * CPUs)"). The lane-2 machine has one; only CPU 0 was measured.
 *
 * The state lives in MonSystem (one per SINTRAN system) and goes back to "not started" when the
 * system stops (mon_shutdown).
 */
#ifndef MON_ND500_STATE_H
#define MON_ND500_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "mon_nd500_domain.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MON_ND500_CPUS 4

typedef struct MonNd500Cpu {
    bool started;    /* SINTRAN has started this CPU since the system start (first use) */
    bool reserved;   /* a 60B function 15B (RESRV) holds it, no 16B (RELES) since */
    bool released;   /* a 16B came after a 15B since the start */
    /* The domain an ND-100 program (ND-500-MON-J) is placing and running through 60B (mon_nd500_domain.h): */
    char     domain[32];   /* the name 130B was given, without its apostrophe; "" none */
    bool     have_start;   /* 56B gave the start address */
    uint32_t start;
    bool     placed;       /* the host placed it (at the first 10B) and regs holds its block */
    bool     running;      /* 12B started it and has not seen it stop */
    uint32_t regs[MON_ND500_REGS];
} MonNd500Cpu;

/* CPU n (0-3) of the system being served; NULL for a number above 3. */
MonNd500Cpu* mon_nd500_cpu(unsigned n);

/* Every CPU back to "not started", nothing reserved: a new SINTRAN III system. */
void mon_nd500_forget(void);

#ifdef __cplusplus
}
#endif

#endif
