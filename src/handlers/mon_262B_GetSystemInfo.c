/*
 * MON 262B [CPUST/GetSystemInfo]
 *
 * Gets various system information in a 24-byte buffer.
 *
 * Parameters:
 *   [I] Number (INTEGER): System number to query (usually 0)
 *   [O] Buffer (24 bytes):
 *       Bytes 0:1   - System number (16 bits)
 *       Byte 2      - CPU type (2-5 for ND-100 variants, not used for ND-500)
 *       Byte 3      - Instruction set (0-3)
 *       Bytes 4:5   - Microprogram version
 *       Bytes 6:7   - System type (100, 500, 502, 5561, etc.)
 *       Byte 8      - Operating system (1=VSE, 2=VSE-500, 3=RTP, 4=VSX, 5=VSX-500)
 *       Byte 9      - OS version (ASCII A-Z)
 *       Bytes 10:11 - Reserved
 *       Bytes 12:13 - Patch level indicator
 *       Bytes 14:15 - Generation time (minutes)
 *       Bytes 16:17 - Generation time (hours)
 *       Bytes 18:19 - Generation time (day)
 *       Bytes 20:21 - Generation time (month)
 *       Bytes 22:23 - Generation time (year)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_errors.h"
#include "mon_config.h" /* mon_config_get_nd100_machine */

#include <stdio.h>      /* snprintf */

/* The ND-500 entry the registry calls: the generated fetch (fewer than 2 arguments is 157B), the
 * work below, the generated return (the 24 bytes written from the address of the second argument,
 * on success only). The ND-100 entry (A = Number, X = the address of a 12-word buffer; skip on
 * success, the code in A on an error) is mon_nd100_262B. Both are generated from the calling:
 * block of 262B_GetSystemInfo.yaml. */
MonResult mon_262B_GetSystemInfo(MonContext* ctx) {
    return mon_nd500_262B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_262B_GetSystemInfo(MonContext* ctx, MonArgs_262B* a) {
    mon_log(MON_LOG_DEBUG, MON_ID_262B ": IN: Number=%o", a->Number);

    /* Number other than 0: 174B Illegal parameter, the buffer not written. Measured from an
     * ND-100 program (nd-lang probe MONP7 cases 01 and 02: A 1 and A 177777B gave P+1 with 174B
     * in A and the buffer untouched). From an ND-500 program it is not measured; the same
     * SINTRAN III worker (CPUST, carve 262B-GetSystemInfo) answers both CPUs, so the ND-500
     * gets the same code - an inference. Before 2026-11-30 the number was ignored. */
    if (a->Number != 0u) {
        mon_log(MON_LOG_WARN, MON_ID_262B ": Number %o is not 0", a->Number);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }

    /* The 24 bytes SINTRAN III VSX/500 L gave on the nd100x ND-5000 pack (nd-lang probe
     * MC29, docs/measurements/moncalls-m7-122b-214b-2026-11-30.md), the system ndmonlib
     * stands in for: words 100, 1002B, 0, 156B, 2514B, 0, 0, 42B, 11B, 20B, 14B, 3704B.
     * The ND-100 program got the same 12 words (probe MONP7 case 03).
     * By the manual's order that is system number 100, CPU type and instruction set,
     * version, patch indicator, and a time 1988-12-16 09:34 - also the date the booted
     * system showed, so whether it is the generation time or the clock at boot is not
     * settled. The values ndmonlib wrote before (system 1, 1990) were never measured. */
    static const uint8_t measured[24] = {
        0, 100, 2, 2, 0, 0, 0, 110, 5, 76, 0, 0,
        0, 0, 0, 34, 0, 9, 0, 16, 0, 12, 7, 196
    };

    /* Bytes 2 to 5 (CPU type, instruction set, microprogram version) depend on the machine the host set
     * (mon_config_set_nd100_machine). SINTRAN works them out at start-up by trying instructions (SYSEVAL in
     * PH-P2-OPPSTART.NPL: NLZ for the floating point, then which of BFILL, GECO, ICLEP, WGLOB and VERSN trap).
     * The values are what SINTRAN III VSX/500 L gave on lane 2 with each nd100x machine (nd-lang probe MONP7
     * case 03, docs/measurements/262b-machine-variants-lane2-2026-12-18.md); the other 20 bytes were the same on
     * all of them. The ND-120 gives 6/7 in byte 2, where the manual lists 4/5 for it, and bytes 3 of 7 and 8 are
     * outside the manual's 0 to 3: measured, kept. */
    static const struct { int cpu, fpu; uint8_t b2, b3, b4, b5; } machines[6] = {
        {100, 48, 2, 2, 0, 0},           {100, 32, 3, 2, 0, 0},
        {110, 48, 4, 7, 007, 010},       {110, 32, 5, 7, 007, 010},       /* 003410B */
        {120, 48, 6, 8, 0200, 014},      {120, 32, 7, 8, 0200, 014},      /* 100014B */
    };
    int cpu = 0, fpu = 0;
    mon_config_get_nd100_machine(&cpu, &fpu);
    int found = -1;
    for (int m = 0; m < 6; m++) {
        if (machines[m].cpu == cpu && machines[m].fpu == fpu) found = m;
    }
    if (found < 0) {
        char why[160];
        snprintf(why, sizeof why, "262B GetSystemInfo on ND-100 CPU %d with %d-bit floating point: what SINTRAN "
                                  "III gives on that machine is not measured", cpu, fpu);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    for (uint32_t k = 0; k < 24u; k++) {
        a->Buffer[k] = measured[k];
    }
    a->Buffer[2] = machines[found].b2;
    a->Buffer[3] = machines[found].b3;
    a->Buffer[4] = machines[found].b4;
    a->Buffer[5] = machines[found].b5;
    a->Buffer_len = 24u;

    mon_log(MON_LOG_DEBUG, MON_ID_262B ": OUT: the 24 measured bytes (system 100, VSX-500, version L)");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
