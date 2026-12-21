/*
 * MON 105B (69 decimal): StopRTProgram (ABORT)
 *
 * Stops an RT program. It is removed from the time or execution queue. All reserved devices and
 * files are released. RT programs schedules for periodic execution are also stopped.
 *
 * - Nothing happens if the RT program is already stopped.
 * - The RT program restarts immediately if its restart flag is set.
 *
 * Parameters:
 *   [I] RTProgram (INTEGER): address of an RT description, 0 = the calling program
 *
 * Built only in the forms measured on SINTRAN III VSX/500 L under nd100x (lane 2), from an RT
 * program on the ND-100 (nd-lang probe MONYK, run RTY3,
 * docs/measurements/rt-152b-124b-105b-lane2-2026-12-06.md):
 *   - 105B of a passive RT program: back at P+1, A as loaded (nothing happens, as the manual says);
 *   - 105B of the calling program's own RT description address: the program ended at once, and
 *     LIST-RT-DESCRIPTION showed it PASSIVE;
 *   - 105B with RTProgram 0 from an RT program: the same (nd-lang probe RTOF0, rt-105b-zero-lane2-2026-12-19.md).
 * TADADM (NDInsight carve 036-S3TAD, 113346B) calls it with a list of one address. Every other case
 * stops by name (ndmonlib docs/BUGS.md M78).
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN), page 495
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"   /* mon_end_program */
#include "mon_rt.h"
#include "mon_session.h"
#include "mon_illegal_call.h"


/* The ND-100 work part (the generated entry mon_nd100_105B: A the address of the list of the one
 * parameter's address, back at P+1 with the registers as they were). */
MonResult mon_work_105B_StopRTProgram(MonContext* ctx, MonArgs_105B* a) {
    const MonRtProgram* self = mon_session()->rt_program;
    const unsigned address = (unsigned)a->RTProgram;
    if (self == NULL) {
        /* nd-lang probe RTSA on lane 2 (user SYSTEM on terminal 1, docs/measurements/core-round32-2026-12-14.md):
         * 105B with RTProgram 0 from a background program printed "ERROR 00 AT 5; ILLEGAL MONITOR CALL", "105",
         * and the error device logged "Illegal monitor call", "Monitor call number...105B"; the program ended.
         * UE-PSERVER-C03 gives this call at 146251B. User LANE2 got the same (nd-lang probe MOTHU row j, runs OTH1
         * and OTH3, docs/measurements/215b-105b-other-user-2026-12-18.md): SYSTEM, which has every privilege, and a
         * plain user both, so the user is not what decides it. nd-lang probe MSR1
         * (docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.17 (5)): BOPCOM's RT description
         * (14671B, RTWAIT) gave the same lines and the program ended with no return; BOPCOM stayed in RTWAIT.
         * An address that is no RT description is not measured and stops by name. The worker is MCTAB[105B] =
         * 036721B (ABORT in SINTRAN's symbol list); which page table maps it at that point is not known, so the
         * check that gives ILLEGAL MONITOR CALL has not been read in the code. */
        if (address == 0u || mon_rt_by_address(address) != NULL)
        {
            mon_nd100_illegal_monitor_call(
                ctx, 0105u,
                "StopRTProgram (105B) from a background program: ILLEGAL "
                "MONITOR CALL, the program ends");
            return MON_SUCCESS;
        }
        mon_request_halt(
            ctx,
            "StopRTProgram (105B) of an address that is no RT description, from a program that "
            "is not an RT program: not measured");
        return MON_ERROR;
    }
    if (address == 0u || address == self->address) {
        /* MONYK: 105B of its own address, the program ended at once (no line after it). nd-lang probe RTOF0
         * (docs/measurements/rt-105b-zero-lane2-2026-12-19.md): RTProgram 0 the same - nothing written after the
         * call, PASSIVE, LIST-RT-DESCRIPTION's P the word after the MON and A as given. */
        mon_end_program(ctx, "StopRTProgram (MON 105B) of the calling RT program");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    const MonRtProgram* p = mon_rt_by_address(address);
    if (p == NULL) {
        mon_request_halt(ctx, "StopRTProgram (105B) of an address that is no RT description: not measured");
        return MON_ERROR;
    }
    if (p->running) {
        mon_request_halt(ctx, "StopRTProgram (105B) of another RT program that is running: not measured");
        return MON_ERROR;
    }
    /* MONYK M: a passive RT program, P+1, A as loaded */
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: not measured from an ND-500 program. */
MonResult mon_105B_StopRTProgram(MonContext* ctx) {
    mon_request_halt(ctx, "StopRTProgram (105B) from an ND-500 program: not measured");
    return MON_ERROR;
}
