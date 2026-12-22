/*
 * MON 124B (84 decimal): ForceReserve (PRSRV)
 *
 * Reserves a device for an RT program other than that which is calling. Use ForceRelease if the
 * device is already reserved.
 *
 * - You can only release peripheral devices, such as terminals and printers, and semaphores in this way.
 * - Programs in a waiting queue may reserve the device between your ForceRelease and ForceReserve
 *   calls if they have higher priority than your program.
 * - The SINTRAN III Real Time Guide (ND-860133) describes this in more detail.
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER2), [I] IOFlag (INTEGER2), [I] RTProgram (INTEGER2, 0 = own program)
 *
 * Built only in the forms measured on SINTRAN III VSX/500 L under nd100x (lane 2), from an RT
 * program on the ND-100 (nd-lang probe MONYK, run RTY3,
 * docs/measurements/rt-152b-124b-105b-lane2-2026-12-06.md), device 601B input part, free:
 *   - RTProgram 0 (TADADM's list, NDInsight carve 036-S3TAD 113235B): A 0, P+1; the calling
 *     program's 123B of that part after it gave A 0, so the part was its own;
 *   - RTProgram = the RT description address of a passive RT program (REGSA): A 0, P+1; the calling
 *     program's 123B after it gave A 177777B, so the part was REGSA's.
 * That was in ring 2. From an RT program in ring 0 (run RTY5) both gave A 177777B and reserved nothing.
 * An RT program word that was no RT description address stopped the program with the console error
 * "Illegal RT-program address"; the text around it was not kept, so that case stops by name here.
 * Every other case stops by name (ndmonlib docs/BUGS.md M78).
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN), page 211
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include "mon_illegal_call.h"
#include "mon_rt.h"
#include "mon_session.h"

/* The ND-100 work part (the generated entry mon_nd100_124B: A the address of the list of the three
 * parameters' addresses, back at P+1 with the status in A). */
MonResult mon_work_124B_ForceReserve(MonContext* ctx, MonArgs_124B* a) {
    const MonRtProgram* self = mon_session()->rt_program;
    const uint32_t device_no = a->DeviceNo;
    const uint32_t io_flag = a->IOFlag;
    const unsigned address = (unsigned)a->RTProgram;
    if (self == NULL) {
        /* From a background program (not an RT program), measured on lane 2 with nd-lang probe MPAQ (SYSTEM on
         * terminal 1, device 601B, input part, RT program 0; nd-lang docs/measurements/round24-lane2-2026-12-13.md):
         * the program ended with "ERROR 00 AT 12; ILLEGAL MONITOR CALL" (the address after the MON), "124", and the
         * runtime error report on the error device, as for 142B, 212B and 342B. Only those three parameters were
         * measured; any other stops by name. */
        if (device_no == 0601u && io_flag == 0u && address == 0u) {
            mon_nd100_illegal_monitor_call(ctx, 0124u, "ForceReserve (124B) from a background program: ILLEGAL "
                                                       "MONITOR CALL, the program ends");
            return MON_SUCCESS;
        }
        mon_request_halt(ctx, "ForceReserve (124B) from a program that is not an RT program, other than device 601B "
                              "input part and RT program 0: not measured");
        return MON_ERROR;
    }
    if (device_no != 0601u || io_flag != 0u) {
        mon_request_halt(ctx, "ForceReserve (124B): a device or part other than 601B input was not measured");
        return MON_ERROR;
    }
    /* The ring of the calling RT program (its RT description's RING, as the last start used it). nd-lang run RTY5
     * (lane 2, 2026-12-22, twice; tools/image/lane2-commands/RTY5.cmds): MONYK with RING 0 gave A 177777B at P+1 for
     * both (601B, 0, 0) and (601B, 0, REGSA), and the 123B after each A 0, so nothing was reserved; in ring 2 (RTY3)
     * the same calls reserved the part. Ring 1 was not measured. */
    if (self->actual.ring == 0u) {
        a->Status = 0177777u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (self->actual.ring == 1u) {
        mon_request_halt(ctx, "ForceReserve (124B) from an RT program in ring 1: not measured");
        return MON_ERROR;
    }
    if (mon_is_device_reserved(device_no, (uint8_t)io_flag)) {
        mon_request_halt(ctx, "ForceReserve (124B) of a part that is reserved already: not measured");
        return MON_ERROR;
    }
    int status;
    if (address == 0u) {
        status = mon_reserve_device(device_no, (uint8_t)io_flag, false);   /* MONYK I: its own */
    } else if (address == self->address) {
        mon_request_halt(ctx, "ForceReserve (124B) with the calling program's own RT description address: not measured");
        return MON_ERROR;
    } else {
        const MonRtProgram* p = mon_rt_by_address(address);
        if (p == NULL) {
            mon_request_halt(ctx, "ForceReserve (124B) for an address that is no RT description (SINTRAN III: "
                                  "Illegal RT-program address, the program ended): the console text was not kept");
            return MON_ERROR;
        }
        if (p->running) {
            mon_request_halt(ctx, "ForceReserve (124B) for another RT program that is running: not measured");
            return MON_ERROR;
        }
        status = mon_reserve_device_for_rt(device_no, (uint8_t)io_flag, p);   /* MONYK K: REGSA's */
    }
    if (status != 0) {
        mon_request_halt(ctx, "ForceReserve (124B): the reservation was refused, an answer not measured");
        return MON_ERROR;
    }
    a->Status = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: not measured from an ND-500 program. */
MonResult mon_124B_ForceReserve(MonContext* ctx) {
    mon_request_halt(ctx, "ForceReserve (124B) from an ND-500 program: not measured");
    return MON_ERROR;
}
