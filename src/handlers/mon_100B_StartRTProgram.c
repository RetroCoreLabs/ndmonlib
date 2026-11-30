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
 * NUMBER - ND-60.136.04A ND-500 Loader Monitor, its error table). This library serves
 * ND-500 programs only so far; the ND-100 call, which starts an RT program, is not
 * implemented (there are no RT programs here) and needs its own handling when the
 * ND-100 binding comes (nd-lang docs/plan-monitor-calls.md, M5).
 */

#include "mon.h"
#include "mon_errors.h"

MonResult mon_100B_StartRTProgram(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "RTProgram");
    mon_set_error(ctx, MON_ERR_ND500_ILLEGAL_MON_CALL);   /* 1013B, as SINTRAN III */
    return MON_ERROR;
}
