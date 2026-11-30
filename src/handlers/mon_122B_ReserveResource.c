/*
 * MON 122B [RESRV/ReserveResource]
 *
 * Reserves a device or file for your program only. You release it with
 * ReleaseResource. Some devices, e.g. terminals, have both an input and
 * output part. You can only reserve one part with each ReserveResource call.
 *
 * - A normal termination of an RT program releases all resources.
 * - Release the device with ReleaseResource or ForceRelease.
 * - A background program does not release a resource when you press ESCAPE.
 *
 * Parameters:
 *   [I] DeviceNo (WORD): Logical device number
 *   [I] IOFlag (WORD): 0=input part, 1=output part
 *   [I] WaitFlag (WORD): 0=wait if busy, 1=return immediately
 *   [O] Status (WORD): 0=success, negative=unavailable (if WaitFlag=1)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"

MonResult mon_122B_ReserveResource(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 3) {
        mon_log(MON_LOG_WARN, MON_ID_122B ": Missing parameters (need 3, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read input parameters */
    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t io_flag = mon_read_param_word(ctx, 1);
    uint32_t wait_flag = mon_read_param_word(ctx, 2);

    MON_LOG_IN_WORD(ctx, 0, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");
    MON_LOG_IN_WORD(ctx, 2, "WaitFlag");

    mon_log(MON_LOG_DEBUG, MON_ID_122B ": IN: DeviceNo=%o, IOFlag=%o, WaitFlag=%o",
            device_no, io_flag, wait_flag);

    /* Call reservation API */
    int result = mon_reserve_device(device_no, (uint8_t)io_flag, wait_flag == 0);

    /* If wait_flag != 0 and we have a status output parameter, write result */
    if (wait_flag != 0 && ctx->arg_count > 3) {
        mon_write_param_word(ctx, 3, (uint32_t)result);
        mon_log(MON_LOG_DEBUG, MON_ID_122B ": Status=%d written to output parameter", result);
    }

    /* The status comes back in W1; PLANC-500's #MON_P hands over the first three
     * parameters and stores W1 into the fourth. Measured under SINTRAN III VSX/500 L
     * (nd100x with its ND-5000, nd-lang probe MC24,
     * docs/measurements/moncalls-lane2-2026-11-30.md), WaitFlag 1 every time:
     * own terminal (1) output and input part: status 0; the line printer (5) and a
     * device number with no device (511): status -1. None of the four set K (the
     * program's ON ROUTINEERROR was not taken). This handler left W1 alone, so the
     * status was whatever W1 held, and it set K for a device it could not reserve.
     * With WaitFlag 0 (wait while busy) nothing was measured: the error return
     * below is kept for that case. */
    /* -1 is "busy or no such device"; -52 (an IOFlag other than 0 and 1) was not
     * measured and stays the error return. */
    if (result >= 0 || (result == -1 && wait_flag != 0)) {
        if (ctx->set_i1) ctx->set_i1(ctx->cpu, result >= 0 ? 0u : (uint32_t)-1);
    }
    if (result == -1 && wait_flag != 0) {
        mon_log(MON_LOG_INFO, MON_ID_122B ": Device %o (%s) not available, status -1",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    if (result < 0) {
        mon_log(MON_LOG_INFO, MON_ID_122B ": Device %o (%s) reservation failed",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_error(ctx, MON_ERR_DEVICE_ALREADY_RESERVED);  /* 205B Device already reserved */
        return MON_ERROR;
    }

    mon_log(MON_LOG_INFO, MON_ID_122B ": OUT: Device %o (%s) reserved",
            device_no, io_flag == 0 ? "input" : "output");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
