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
    /* SINTRAN's two ND-500 start states, the ones its errors 2032B ("control store must be loaded") and 2066B
     * ("swapper must be placed") test: set by 60B 37B (CSLOA) and 54B (RUNSW). sintranx emulates the ND-500 at a
     * high level (Ronny 2026-12-23, plan page question 60): no microcode is read into a control store and no
     * swapper process runs; the two calls only record that it is done. */
    bool control_store_loaded;
    bool swapper_placed;
    /* SGBRKADR: the ESC restart address. 60B function 15B keeps the address of its first parameter here
     * (5P-P2-MON60.NPL line 1899: 5P1=:SGBRKADR); an ESC then restarts the ND-100 program at it (S3SM5
     * 150240B-150344B). 0: none. When SINTRAN clears it is not measured. */
    uint16_t break_addr;
    /* The terminal (MonSession.terminal_no) whose program made that 60B 15B. An ESC on another terminal is not
     * restarted: lane 2 2026-12-23 (MON lane high, BUGS.md M190), ND-500-MON-J on terminal 1 had made 15B and
     * stayed at "ND-5000:", and PLANC-100-C on terminal 39 answered its ESC with "USER BREAK AT 2176B". Another
     * program on the same terminal was not measured. */
    uint16_t break_terminal;
    /* The record SINTRAN keeps the registers of the ND-100 program's last 60B call in (165777B+7 on lane 2): X T A D
     * L B as the program gave them, A as the call answered it (BUGS.md M190). S is not kept: the host keeps its own
     * (lane 2 had S 145 both at the 60B and in the record). */
    bool have_regs60;
    uint16_t regs60_x, regs60_t, regs60_a, regs60_d, regs60_l, regs60_b;
    /* The domain an ND-100 program (ND-500-MON-J) is placing and running through 60B (mon_nd500_domain.h): */
    char     domain[80];   /* the name 130B was given, without its apostrophe, or the file of the standard domain it named; "" none */
    bool     have_start;   /* 56B gave the start address */
    bool     named;        /* 130B or a 6B named the domain since the last place (10B); a 6B with none names it */
    bool     standard;     /* 130B found the name in the standard-domain table: domain is its file */
    char     std_name[32]; /* the name 130B was given, for a standard domain */
    uint32_t std_tha;      /* the trap handler address of the standard domain (127B record words 11-12) */
    bool     std_dom;      /* the standard domain is one :DOM file (defined by 161B) */
    uint32_t start;
    bool     placed;       /* the host placed it (at the first 10B) and regs holds its block */
    bool     running;      /* 12B started it and has not seen it stop */
    uint32_t regs[MON_ND500_REGS];
} MonNd500Cpu;

/* CPU n (0-3) of the system being served; NULL for a number above 3. */
MonNd500Cpu* mon_nd500_cpu(unsigned n);

struct MonContext;

/* An ESC from the own terminal while 60B 15B has set the restart address (SGBRKADR, CPU 0): SINTRAN goes on in the
 * program at that address (S3SM5 150240B), unless BCHFL (144075B) is set or the record's function word is 147B
 * (N5S3REL). The program goes on at the address with the registers of its last 60B call (MonNd500Cpu.regs60; lane B
 * 2026-12-23, write watch on the record) when the host sets B (MonContext.escape_b_host); otherwise, and with no 60B
 * registers kept, it stops by name. Not built: BCHFL, the 147B case and when the address is cleared (BUGS.md M190).
 * Returns 1 when the address is set (the restart or a stop), else 0. */
int mon_nd500_escape_break_stop(struct MonContext *ctx);

/* Every CPU back to "not started", nothing reserved: a new SINTRAN III system. */
void mon_nd500_forget(void);

#ifdef __cplusplus
}
#endif

#endif
