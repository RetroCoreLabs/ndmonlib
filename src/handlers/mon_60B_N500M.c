/*
 * MON 60B (48 decimal): N500M (ND-500 monitor function)
 *
 * The ND-100 program's way to control the ND-500 (manual ND-60.136.04A chapter 10; NDInsight
 * mon-analysis/60B-N500M/README.md: A the address of a list, params[0] the function code). ND-100 only.
 *
 * What is built: the functions lane 2 answered, with the ND-500 CPU state SINTRAN keeps between calls
 * (mon_nd500_state.h). Measured on lane 2, SINTRAN III VSX/500 L on nd100x with its ND-5000, user
 * SYSTEM on terminal 1, D T X loaded 2 3 4 (nd-lang probes MRVA-MRVG,
 * docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md section 3):
 *  - 15B RESRV and 16B RELES: back at P+2 with A 0 and D 0, T and X as loaded, every time (with zeros and
 *    with ND-500-MON-J's and NFS-PLACE's parameters, a second 15B while reserved, a 16B with nothing
 *    reserved, a 15B after a program ended holding a reservation). The first 15B after the boot wrote
 *    CR LF before it came back; no later one did, also from other programs in the same boot (run 4).
 *  - 0B RRREG register 5: as the first ND-500 use after the boot, CR LF CR LF "> Loading Control Store"
 *    CR LF "> Loading Swapper" on the terminal, then P+1 with A and D 002324B (run 5); after a 15B and a
 *    16B in the same log-in, P+1 with A and D 002007B (run 1). The value words were not written. What
 *    002324B and 002007B are was not looked up.
 * So SINTRAN starts its ND-500 at the first use after the boot, and what it prints and answers depends
 * on that. Only CPU 0 was measured (the lane-2 machine has one ND-500); every call here uses CPU 0.
 * The load lines went to terminal 1, which was both the caller's terminal and the console on lane 2:
 * which of the two SINTRAN writes them to is NOT VALIDATED; they go to the caller's terminal here.
 *  - 23B REACS (read control store), as SYSTEM-CONFIG calls it (MRVH, MRVI): the skip return with A 0 and D 0
 *    and the words read into the data area in a later program of the boot; P+1 with A and D 002034B and the area
 *    untouched in the first program after the boot (why is NOT VALIDATED). Not built: BUGS M167.
 *  - 170B (not in the manual), as ND-500-MON-J calls it after its 15B (MRVJ): P+2, A 0, D 0, the first parameter
 *    (0, 3) kept, the second (two words) rewritten. Not built: BUGS M168.
 * Everything else stops by name: other functions, other registers, 16B or a 0B that is not the first
 * use and not after a 15B and a 16B.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_nd500_state.h"
#include "mon_terminal_state.h"

#include <stdio.h>

MonResult mon_60B_N500M(MonContext* ctx) {
    /* The manual's compatibility box: called from the ND-100 to control the ND-500. */
    mon_request_halt(ctx, "N500M (60B) from an ND-500 program: the call is ND-100 only (the manual)");
    return MON_ERROR;
}

static void put_text(const char* s) {
    for (; *s; s++) mon_terminal_put_byte(1u, (uint8_t)*s);
}

MonResult mon_work_60B_N500M(MonContext* ctx, MonArgs_60B* a) {
    static char why[160];
    MonNd500Cpu* cpu = mon_nd500_cpu(0u);
    switch (a->FuncCode) {
    case 015u:   /* RESRV */
        if (!cpu->started) {
            put_text("\r\n");   /* the first 15B after the boot: CR LF only (MRVA, MRVC, MRVD runs 1-4) */
            cpu->started = true;
        }
        cpu->reserved = true;
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
        break;
    case 016u:   /* RELES */
        if (!cpu->started) {
            mon_request_halt(ctx, "N500M (60B) function 16B as the first ND-500 use since the start: not measured");
            return MON_ERROR;
        }
        if (cpu->reserved) cpu->released = true;
        cpu->reserved = false;
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
        break;
    case 0u:     /* RRREG */
        if (a->Param1 != 5u) {
            snprintf(why, sizeof why, "N500M (60B) function 0B register %o: only register 5 was measured",
                     (unsigned)a->Param1);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (!cpu->started) {
            put_text("\r\n\r\n> Loading Control Store\r\n> Loading Swapper");   /* MRVB run 5 */
            cpu->started = true;
            a->ValueA = a->ValueD = 02324u;
        } else if (cpu->released && !cpu->reserved) {
            a->ValueA = a->ValueD = 02007u;   /* after a 15B and a 16B (MRVB run 1) */
        } else {
            mon_request_halt(ctx, "N500M (60B) function 0B: only the first ND-500 use and after a 15B and a 16B "
                                  "were measured");
            return MON_ERROR;
        }
        a->Skip = 0u;
        break;
    case 023u:   /* REACS, read the ND-500 control store (SYSTEM CONFIGURATION A00 at its P=036727) */
        /* Measured on lane 2 (nd-lang probes MRVH and MRVI, docs/measurements/xmsg-200b-plan-2026-12-18.md
         * section 12): the words of the machine's control store. sintranx has no control store, so there is
         * nothing to read: BUGS M167. */
        mon_request_halt(ctx, "N500M (60B) function 23B (read the ND-500 control store) from an ND-100 program: "
                              "not built - there is no control store to read");   /* BUGS M167 */
        return MON_ERROR;
    case 0170u:  /* not in the manual's list; ND-500/5000 MONITOR J04 calls it right after its 15B */
        /* Measured on lane 2 (nd-lang probe MRVJ, docs/measurements/xmsg-200b-plan-2026-12-18.md section 13):
         * P+2, A 0, D 0, and the second parameter's two words rewritten. What they are is not known. */
        mon_request_halt(ctx, "N500M (60B) function 170B from an ND-100 program: not built - what the value it "
                              "writes is, is not known");   /* BUGS M168 */
        return MON_ERROR;
    default:
        snprintf(why, sizeof why, "N500M (60B) function %oB from an ND-100 program: not measured",
                 (unsigned)a->FuncCode);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
