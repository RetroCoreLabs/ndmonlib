/*
 * MON 125B (85 decimal): ForceRelease (PRLRS)
 *
 * Releases a device reserved by an RT program other than that which is calling. You can then reserve the device for your own RT program. Some devices, such as terminals, have both an input and output part. You can only release one part with each ForceRelease.
 *
 * - Use ReservationInfo to get the RT description address of the reserving RT program. You may then give the device back with ForceReserve.
 * - Programs in a waiting queue may reserve the device between your ForceRelease and ReserveResource calls if they have higher priority than your program.
 * - The SINTRAN III Real Time Guide (ND-860133) describes this in more detail.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): input
 *   [I] IOFlag (INTEGER): input
 *
 * ND-100 form (mon_nd100_125B, generated from the calling.nd100 block of 125B_ForceRelease.yaml): A the
 * address of a list of two addresses, the logical device and the input/output flag (manual ND-860228.2 EN,
 * the MAC example). Only the background-program case measured on lane 2 is built (mon_work_125B below);
 * everything else stops by name (ndmonlib docs/BUGS.md M144).
 *
 * Carve: NDInsight MON-CALL-INDEX.md gives the worker PRLS 037147B (resident / 003-S3CP); there is no
 * mon-analysis folder for 125B, so the worker's steps are not carved.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_illegal_call.h"
#include "mon_session.h"   /* user, rt_program */
#include <stdbool.h>
#include <string.h>

/* The ND-500 entry: not measured from an ND-500 program. */
MonResult mon_125B_ForceRelease(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");
    mon_request_halt(ctx, "ForceRelease (125B) from an ND-500 program: not measured");
    return MON_ERROR;
}

/* The ND-100 work part. Measured on lane 2 (SINTRAN III VSX/500 L on nd100x), user SYSTEM on terminal 1,
 * a background program (nd-lang probes MFRA, MFRB, MFRC, docs/measurements/moncall-125b-monb3-2026-12-14.md):
 * the program ended at the call with "ERROR 00 AT <n>; ILLEGAL MONITOR CALL" (the address after the MON),
 * "125", and the runtime error report on the error device, as for 124B, 142B, 212B and 342B. The cases
 * measured are the device/flag pairs below; (2240B, 1) is the call of (TCP-IP)TCPP-D02 (its list at 216B,
 * read in its dump). Another user, another device or flag, and any call from an RT program stop by name. */
MonResult mon_work_125B_ForceRelease(MonContext* ctx, MonArgs_125B* a) {
    static const uint16_t measured[][2] = { {02240u, 1u}, {02240u, 0u}, {02241u, 1u} };
    const MonSession* s = mon_session();
    const uint16_t device_no = (uint16_t)a->DeviceNumber;
    const uint16_t io_flag = (uint16_t)a->IOFlag;
    bool known = false;
    for (size_t i = 0; i < sizeof measured / sizeof measured[0]; i++) {
        if (measured[i][0] == device_no && measured[i][1] == io_flag) known = true;
    }
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "ForceRelease (125B) from an RT program: not measured");
        return MON_ERROR;
    }
    /* Users measured: SYSTEM (MFRA, MFRB, MFRC) and TCP-IP, an ordinary user made with CREATE-USER by SYSTEM
     * (nd-lang lane2-commands/MFT2.cmds: the same three pairs, the same end). Any other user is not measured. */
    const bool user_measured = strcmp(s->user, "SYSTEM") == 0 || strcmp(s->user, "TCP-IP") == 0;
    if (!known || !user_measured) {
        mon_request_halt(ctx, "ForceRelease (125B) from a background program: only users SYSTEM and TCP-IP with the "
                              "measured devices and flags (2240B both parts, 2241B output) were measured");
        return MON_ERROR;
    }
    mon_nd100_illegal_monitor_call(ctx, 0125u, "ForceRelease (125B) from a background program: ILLEGAL MONITOR "
                                               "CALL, the program ends");
    return MON_SUCCESS;
}
