/*
 * MON 140B (96 decimal): ReservationInfo (WHDEV)
 *
 * Checks that a device is not reserved. If it is reserved, you will receive information about which RT program that reserves it.
 * 
 * - Some devices have both an input and an output part. You have to use ReservationInfo for each part.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [I] IOFlag (INTEGER2): input
 *   [O] ReturnValue (INTEGER2): output
 *
 * Measured on SINTRAN III VSX/500 L (lane 2) from an ND-500 program by nd-lang probes GTNR, GTNS and GTNU, at the
 * console and at terminal 47B (docs/measurements/terminal-numbers-2026-12-02.md): the normal return with the
 * status in W1 (PLANC-500's #MON_P stores it in the third parameter), 16 bits: 0 for a part nobody has, 177777B for a
 * number with no device and for a file number, else the RT description address (30B) of the background program of the
 * terminal that has it. A device number of more than 16 bits (-1): error return, 174B. An ND-100 program has no
 * calling form here and stops by name.
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_log.h"
#include "mon_session.h"

/* The RT description address of a session's background program, 0 for none. */
static uint32_t rt_of(const MonSession* s)
{
    const MonRtDescription* rt = s != NULL ? mon_session_rt((MonSession*)s) : NULL;
    return rt != NULL ? rt->address : 0u;
}

MonResult mon_140B_ReservationInfo(MonContext* ctx)
{
    if (ctx->arg_count < 2)
    {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER); /* 157B */
        return MON_ERROR;
    }
    const uint32_t device_no = mon_read_param_word(ctx, 0);
    const uint32_t part = mon_read_param_word(ctx, 1);
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");
    if (device_no > 0177777u)
    {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B, GTNS -1 */
        return MON_ERROR;
    }
    uint32_t status = 0177777u;
    const int there = mon_reservable_device(device_no, part);
    if (there < 0)
    {
        mon_request_halt(ctx, "ReservationInfo (140B): this device number and part were not measured under SINTRAN III");
        return MON_ERROR;
    }
    if (there > 0)
    {
        const MonSession* holder = mon_device_holder(device_no, (uint8_t)part);
        status = rt_of(holder);
        if (holder == NULL && mon_device_rt_holder(device_no, (uint8_t)part) != NULL)
        {
            mon_request_halt(ctx, "ReservationInfo (140B) of a part 124B reserved for another RT program: not measured");
            return MON_ERROR;
        }
        if (holder == NULL && part > 1u)
        {
            mon_request_halt(ctx, "ReservationInfo (140B) of device 1 with nobody there, this part: not measured");
            return MON_ERROR;
        }
        if (holder != NULL && status == 0u)
        {
            mon_request_halt(ctx, "ReservationInfo (140B): the terminal that has the device has no background program");
            return MON_ERROR;
        }
    }
    if (ctx->set_i1)
    {
        ctx->set_i1(ctx->cpu, (int32_t)status);
    }
    if (ctx->arg_count > 2)
    {
        mon_write_param_word(ctx, 2, status);
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
