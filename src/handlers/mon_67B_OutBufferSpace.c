/*
 * MON 67B [OSIZE/OutBufferSpace]
 *
 * Gets the number of free bytes in the output buffer (number of bytes
 * which can be written before the program must wait).
 *
 * Terminals and other character devices place output in a buffer.
 * Monitor calls like OutByte write to this buffer.
 *
 * Use ExecutionInfo to get the logical device number for terminals.
 * You can specify 1 for your own terminal.
 * This monitor call is not available for internal devices.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): Logical device number. Use 1 for your own terminal.
 *   [O] NoOfBytes (INTEGER): Number of free bytes in output buffer (returned in I1).
 *
 * Returns:
 *   K flag set on error, error code in I1
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_errors.h"
#include "mon_session.h"
#include <stdio.h>

/* The ND-500 form: not built. This handler once answered 2048 free bytes for every terminal and
 * 174B for a file number; SINTRAN III gave 184 for the own terminal (nd-lang probe MC29, a PLANC-500
 * program on lane 2), and the other ND-500 cases were not measured, so the call stops by name
 * (BUGS.md M115). The ND-100 form is mon_work_67B_OutBufferSpace below. */
MonResult mon_67B_OutBufferSpace(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    mon_request_halt(ctx, "OutBufferSpace (67B) from an ND-500 program is not built");
    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML), measured on lane 2 with nd-lang probe MONLA (SYSTEM on
 * terminal 1, nd-lang docs/measurements/moncall-217b-67b-325b-nd100-2026-12-10.md): T the device;
 * on success the skip return with the free bytes in A, on an error P+1 with the code in A, D T X as
 * loaded. Lane 2 gave, right after a line of output and again later:
 *   T 1 (the own terminal)     270B (184) free
 *   T 3 (paper tape punch 1)   200B (128) free, nothing ever written to it
 *   T 0                        240B
 *   T 177776B                  240B
 * The answer is the free space of an empty buffer: here output is never queued (a byte written to
 * the terminal goes to the host at once, and output to device 3 stops by name, 2B and 162B), so the
 * buffer is always empty and nothing can be waiting in it. Every other device (77B also gave 270B,
 * what device it is was not found), a file number (open or not), and the own terminal by its own number
 * were not measured and stop by name (BUGS.md M115).
 *
 * The own terminal by its own logical device number (TPE-MON-100-B00 asks 143B ExecutionInfo for it and
 * gives that number to 67B; in sintranx a terminal is often not number 1): the same terminal as device 1,
 * which the manual names "your own terminal" (ND-860228.2 EN, 67B), so the same answer. Lane 2 (nd-lang probe
 * MPAZ, docs/measurements/round31-lane2-2026-12-14.md, cases 12, 13, 20): 143B gave terminal 1 for SYSTEM on
 * the console, 67B with that number 270B; 67B of device 46B, a terminal of the pack where nobody was logged
 * in, also 270B at the skip return, D T X as loaded. */
MonResult mon_work_67B_OutBufferSpace(MonContext* ctx, MonArgs_67B* a) {
    static char why[160];
    const uint32_t dev = a->DeviceNumber & 0177777u;
    const MonSession* own = mon_session();
    MonSession* other = NULL;
    if (dev == 1u || (own && own->terminal_no != 0u && dev == own->terminal_no)) {
        a->NoOfBytes = 0270u;   /* MONLA f, g, q; MPAZ 13 */
    } else if (mon_terminal_other_session(dev, &other)) {
        /* another terminal of the pack with nobody logged in on it: probe MQYA on lane 2 gave the skip,
         * A 270B, D T X as loaded for 44B, 45B, 7 and 47B (MPAZ 20: 46B the same; nd-lang
         * docs/measurements/moncall-104b-67b-monb1-2026-12-14.md). A terminal with a user on it: below. */
        a->NoOfBytes = 0270u;
    } else if (dev == 3u && mon_is_plain_char_device(dev)) {
        a->NoOfBytes = 0200u;   /* MONLA j */
    } else if (dev == 0u || dev == 0177776u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B, MONLA h, i */
        return MON_ERROR;
    } else {
        snprintf(why, sizeof why, "OutBufferSpace (67B) from an ND-100 program for device %oB is not built",
                 (unsigned)dev); /* BUGS.md M115 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
