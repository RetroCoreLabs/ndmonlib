/*
 * MON 100B (64 decimal): StartRTProgram (RT)
 *
 * Starts an RT program. The program is moved to the execution queue. It is executed according to its priority.
 *
 * - The program may be in the execution queue. Then it restarts as soon as it terminates.
 * - You can terminate RT programs with StopRTProgram.
 *
 * Parameters:
 *   [I] RTProgram (INTEGER): input
 *
 * From an ND-500 program SINTRAN III does not carry the call out: measured on lane 2
 * (SINTRAN III VSX/500 L under nd100x with its ND-5000; PLANC-500 through #MON_P,
 * nd-lang probe MC31, docs/measurements/moncalls-m8-2026-11-30.md), 100B(0) run by a
 * terminal user took the error return with error 1013B (523, ILLEGAL MONITOR CALL
 * NUMBER - ND-60.136.04A ND-500 Loader Monitor, its error table).
 *
 * From an ND-100 background program (not an RT program), measured on lane 2 (nd-lang probe RTLA, LANE2 and SYSTEM
 * at the @ prompt, docs/measurements/moncall-220b-54b-rt-2026-12-12.md section 2): 100B of an RT description
 * (MONDB's, from 151B) printed "ERROR 00 AT 24; ILLEGAL MONITOR CALL" and "100", the error device logged the
 * runtime-system lines, and the program ended; MONDB stayed PASSIVE. So a background program cannot start an RT
 * program with it. RTProgram 1 (no RT description) gave the same (probe MRGB, boot 418, ERROR 00 AT 5): the class
 * routine BMCAL refuses the call before its routine runs. 100B from an RT program was not measured and stops by name
 * (ndmonlib docs/BUGS.md M12).
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_calling_gen.h"
#include "mon_illegal_call.h"
#include "mon_rt.h"
#include "mon_session.h"

/* The ND-100 work part (the generated entry mon_nd100_100B: A the address of the list of the one parameter's
 * address). */
MonResult mon_work_100B_StartRTProgram(MonContext* ctx, MonArgs_100B* a) {
    if (mon_session()->rt_program != NULL) {
        mon_request_halt(ctx, "StartRTProgram (100B) from an RT program: not measured");
        return MON_ERROR;
    }
    /* A background program: BMCAL (026-S3IMPIT 032247B) refuses the call before its routine runs, so the parameter
     * plays no part. Measured with an RT description (RTLA) and with 1 (MON lane high's probe MRGB, boot 418). */
    (void)a;
    mon_nd100_illegal_monitor_call(ctx, 0100u,
                                   "StartRTProgram (100B) from a background program: ILLEGAL MONITOR CALL, the "
                                   "program ends");
    return MON_SUCCESS;
}

MonResult mon_100B_StartRTProgram(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "RTProgram");
    mon_set_error(ctx, MON_ERR_ND500_ILLEGAL_MON_CALL);   /* 1013B, as SINTRAN III */
    return MON_ERROR;
}
