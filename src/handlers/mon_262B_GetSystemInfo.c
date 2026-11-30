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
#include "mon_errors.h"

MonResult mon_262B_GetSystemInfo(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_262B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read system number (not really used, but log it) */
    uint32_t sys_num = mon_read_param_word(ctx, 0);
    uint32_t buffer_addr = ctx->arg_addresses[1];

    MON_LOG_IN_WORD(ctx, 0, "Number");

    mon_log(MON_LOG_DEBUG, MON_ID_262B ": IN: SysNum=%o", sys_num);

    /* Write 24-byte buffer */
    /* Bytes 0:1 - System number (16 bits) */
    /* The 24 bytes SINTRAN III VSX/500 L gave on the nd100x ND-5000 pack (nd-lang probe
     * MC29, docs/measurements/moncalls-m7-122b-214b-2026-11-30.md), the system ndmonlib
     * stands in for: words 100, 1002B, 0, 156B, 2514B, 0, 0, 42B, 11B, 20B, 14B, 3704B.
     * By the manual's order that is system number 100, CPU type and instruction set,
     * version, patch indicator, and a time 1988-12-16 09:34 - also the date the booted
     * system showed, so whether it is the generation time or the clock at boot is not
     * settled. The values ndmonlib wrote before (system 1, 1990) were never measured. */
    static const uint8_t measured[24] = {
        0, 100, 2, 2, 0, 0, 0, 110, 5, 76, 0, 0,
        0, 0, 0, 34, 0, 9, 0, 16, 0, 12, 7, 196
    };
    (void)sys_num;
    for (uint32_t k = 0; k < 24u; k++) {
        ctx->write_byte(ctx->cpu, buffer_addr + k, measured[k]);
    }

    mon_log(MON_LOG_DEBUG, MON_ID_262B ": OUT: SysType=5800, CPU=ND-110/CX(4/3), MicVer=11930, OS=VSX-500, Version=L");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
