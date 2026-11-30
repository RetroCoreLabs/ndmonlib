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
    for (uint32_t k = 0; k < 24u; k++) {
        a->Buffer[k] = measured[k];
    }
    a->Buffer_len = 24u;

    mon_log(MON_LOG_DEBUG, MON_ID_262B ": OUT: the 24 measured bytes (system 100, VSX-500, version L)");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
