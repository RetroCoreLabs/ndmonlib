/*
 * MON 27B (23 decimal): GetRTDescr (RTDSC)
 *
 * Reads an RT description: 26 words to the caller's buffer, A the count of connected devices.
 *
 *   [I] RTProgram (INTEGER): the RT description address; 0 the own program
 *   [O] RTDescriptor (ARRAY): 26 words
 *   [O] NoOfConnDev (INTEGER)
 *
 * A program of the shells runs under its terminal's background RT program (BAK01 for terminal
 * 1, held in the session record, mon_session.h). What 27B gives for it was carved from the
 * worker RDSC 037404B and measured on lane 2 (nd-lang probes MONRA and MONRB,
 * docs/measurements/nd100-compilers-shell-2026-11-30.md section 16 and
 * docs/measurements/sintran-state-2026-12-01.md). The words are SINTRAN III's own state of
 * BAK01, and the shells hold none of it:
 *   words 1..3   status and priority bits, the time of the next start (word 3 changes per boot)
 *   words 6, 7   start address and segments of BAK01: addresses in SINTRAN III's code
 *   words 8..15  the saved registers: SINTRAN III writes them when it takes BAK01 off the CPU;
 *                they were not the registers at the call, and differ between boots (word 9
 *                122362B in MONRA, 122407B in MONRB). The shells never take a program off the CPU.
 *   words 16, 19 the waiting-queue link and the reservation chain head (SINTRAN addresses)
 *   words 17, 18 active segments and the ACTPRI bits
 *   word 22      the address of the register block (050260B on lane 2)
 *   A            the connected devices (CNCNT 037350B, not carved); D 116B (not known why)
 * So the call stops by name and names them. No value is made up.
 */

#include "mon.h"
#include "mon_calling_gen.h"

MonResult mon_27B_GetRTDescr(MonContext* ctx) {
    mon_request_halt(ctx, "27B GetRTDescr: no ND-500 calling form (not measured from an ND-500 program)");
    return MON_ERROR;
}

MonResult mon_work_27B_GetRTDescr(MonContext* ctx, MonArgs_27B* a) {
    (void)a;
    mon_request_halt(ctx,
        "27B GetRTDescr: the RT description of the terminal's background RT program is SINTRAN III "
        "state the shell does not hold: words 1..3 (status, priority, next start time), 6..7 "
        "(start address, segments), words 8..15 (registers saved when SINTRAN III takes the "
        "program off the CPU, which the shell never does), 16..19 (queue link, active segments, "
        "ACTPRI, reservation chain), 22 (register block address) and A (connected devices)");
    return MON_ERROR;
}
