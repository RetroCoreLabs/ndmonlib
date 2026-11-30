/*
 * MON 4B (4 decimal): SetBreak (BRKM)
 *
 * Sets the break characters for a terminal. Break characters terminate
 * input operations in DVINST (MON 503B) and similar calls.
 *
 * Break Strategy Values:
 *   <0: No break - input continues until max chars or EOF
 *    0: All characters break - every character terminates input
 *    1: Control characters (0-31) break
 *    2: MAC (machine code) - CR, LF, ESC, EOF, 0x27
 *  3-6: System-defined tables
 *    7: User-defined 128-bit table (Table parameter)
 *    8: Last user-defined table (don't resend table)
 *    9: Max chars only - break only when NoOfChar reached
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER): Logical device number
 *   [I] BreakStrategy (INTEGER): Break strategy code
 *   [I] Table (ARRAY): 128-bit user break table (4 words, strategy 7 only)
 *   [I] NoOfChar (INTEGER): Max chars before auto-break
 *
 * Returns:
 *   Success: K flag clear
 *   Error: K flag set, error code in I1
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of 4B_SetBreak.yaml:
 * DeviceNo and BreakStrategy needed, fewer is 157B; Table and NoOfChar taken when passed, as
 * this handler did). The ND-100 entry is mon_nd100_4B: T the device, A the strategy (signed),
 * X the address of the 8-word table, D the count; back at P+1 with the registers as they were -
 * SINTRAN III VSX/500 L on nd100x, nd-lang probe MONPA cases 01 to 05 and 13, strategy 12B too.
 * Both run the work part below. */
MonResult mon_4B_SetBreak(MonContext* ctx) {
    return mon_nd500_4B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_4B_SetBreak(MonContext* ctx, MonArgs_4B* a) {
    /* "Logical device number. Only used by RT programs; background programs use own terminal"
     * (manual, SetBreak DeviceNo). A program run by the shells of nd100x and nd500x is a
     * background program, so the break strategy is the own terminal's (device 1), whatever the
     * number given: BASIC passes 22B in T, GPM-2365B 0, MAC-1415C 173016B (their registers at
     * the call in nd100x shell mode), and SINTRAN III took every one with the normal return
     * (nd-lang probe MONPA). It was set on the device number given, so the own terminal kept
     * its old strategy. As 3B SetEcho does (BUGS.md M21). */
    const uint32_t device_given = a->DeviceNo;
    uint32_t device_no = 1u;
    int32_t strategy = (int32_t)a->BreakStrategy;
    mon_log(MON_LOG_DEBUG, MON_ID_4B ": device %o given, the own terminal (1) used", device_given);

    /* The user table for strategy 7: the 16 bytes as four 32-bit words, first byte highest, as
     * the ND-500 read them before (read_word of the table address); on the ND-100 the same
     * bytes are the eight 16-bit words, left byte first. */
    uint32_t user_table[4] = {0};
    if (strategy == BREAK_STRAT_USER && a->Table_len >= 16u) {
        for (uint32_t i = 0; i < 4u; i++) {
            user_table[i] = ((uint32_t)a->Table[4u * i] << 24) | ((uint32_t)a->Table[4u * i + 1u] << 16)
                          | ((uint32_t)a->Table[4u * i + 2u] << 8) | (uint32_t)a->Table[4u * i + 3u];
        }
    }

    uint32_t max_chars = a->NoOfChar;

    mon_log(MON_LOG_DEBUG, MON_ID_4B ": IN: DeviceNo=%u (%o), Strategy=%d, MaxChars=%u",
            device_no, device_no, strategy, max_chars);

    /* For strategy 7, log the user table */
    if (strategy == BREAK_STRAT_USER) {
        mon_log(MON_LOG_DEBUG, MON_ID_4B ":     UserTable=[%08X %08X %08X %08X]",
                user_table[0], user_table[1], user_table[2], user_table[3]);
    }

    /* Apply the strategy */
    int result = mon_set_break_strategy(device_no, strategy,
                                        (strategy == BREAK_STRAT_USER) ? user_table : NULL,
                                        max_chars);

    if (result < 0) {
        mon_set_error(ctx, (uint32_t)(-result));
        return MON_ERROR;
    }

    mon_log(MON_LOG_INFO, MON_ID_4B ": OUT: Device %u break strategy set to %d",
            device_no, strategy);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
