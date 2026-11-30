/*
 * MON 3B (3 decimal): SetEcho (ECHOM)
 *
 * Sets the echo mode for a terminal. Echo controls whether characters
 * typed are displayed back to the user during input operations.
 *
 * Echo Strategy Values:
 *   <0: No echo - characters not displayed
 *    0: Echo all characters
 *    1: Echo except control characters (0-31)
 *    2: MAC echo strategy - echo printable + CR/LF
 *  3-6: System-defined tables
 *    7: User-defined 128-bit table (Table parameter)
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): Logical device number
 *   [I] EchoStrategy (INTEGER): Echo strategy code
 *   [I] Table (ARRAY): 128-bit user echo table (4 words, strategy 7 only)
 *
 * Returns:
 *   Success: K flag clear
 *   Error: K flag set, error code in I1
 *
 * Notes:
 *   - If 8-bit I/O is set (TerminalFunction, function number 112),
 *     you will get echo always if bit 7 in the echo table is set.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of 3B_SetEcho.yaml:
 * CALLG SetEcho, 3, DeviceNumber, EchoStrategy, Table; three arguments, as the manual's example
 * passes - before the split this handler took two, ndmonlib BUGS.md M12). The ND-100 entry
 * (T the device, A the strategy, X the address of the 8-word table; back at P+1 with the
 * registers as they were, nd-lang tests/moncall/golden/nd100/M3.out) is mon_nd100_3B. Both run
 * the work part below. */
MonResult mon_3B_SetEcho(MonContext* ctx) {
    return mon_nd500_3B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_3B_SetEcho(MonContext* ctx, MonArgs_3B* a) {
    uint32_t device_no = a->DeviceNumber;
    int32_t strategy = (int32_t)a->EchoStrategy;

    /* As SINTRAN III answers a PLANC-500 program (BUGS.md M21; nd-lang tests/moncall M3, SINTRAN
     * III VSX/500 L on nd100x with its ND-5000, twice on two boots):
     *   - the device number is not looked at: 777B (no such device) and 0 gave the normal
     *     return, as the manual says ("Background programs ignore this parameter. The user's
     *     terminal is assumed."). Every program ndmonlib runs is a background program, so the
     *     own terminal, device 1, is the one set;
     *   - strategy 8, one above the last the manual names, gave 174B Illegal parameter;
     *     -1 and 0 to 7 the normal return.
     * Strategies above 8 were not measured: they stop the program by name. */
    if (strategy == 8) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }
    if (strategy > 8) {
        mon_request_halt(ctx, "SetEcho (3B): an echo strategy above 8 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    device_no = 1u;

    /* Read user table if strategy is 7 (user-defined) */
    /* The 16 bytes of the table as four 32-bit words, first byte highest, as the ND-500 read
     * them before (read_word of the table address); on the ND-100 the same bytes are the eight
     * 16-bit words left byte first. */
    uint32_t user_table[4] = {0};
    if (strategy == ECHO_STRAT_USER && a->Table_len >= 16u) {
        for (uint32_t i = 0; i < 4u; i++) {
            user_table[i] = ((uint32_t)a->Table[4u * i] << 24) | ((uint32_t)a->Table[4u * i + 1u] << 16)
                          | ((uint32_t)a->Table[4u * i + 2u] << 8) | (uint32_t)a->Table[4u * i + 3u];
        }
    }

    mon_log(MON_LOG_DEBUG, MON_ID_3B ": IN: DeviceNo=%u (%o), Strategy=%d",
            device_no, device_no, strategy);

    /* For strategy 7, log the user table */
    if (strategy == ECHO_STRAT_USER) {
        mon_log(MON_LOG_DEBUG, MON_ID_3B ":     UserTable=[%08X %08X %08X %08X]",
                user_table[0], user_table[1], user_table[2], user_table[3]);
    }

    /* Apply the strategy */
    int result = mon_set_echo_strategy(device_no, strategy,
                                       (strategy == ECHO_STRAT_USER) ? user_table : NULL);

    if (result < 0) {
        mon_set_error(ctx, (uint32_t)(-result));
        return MON_ERROR;
    }

    mon_log(MON_LOG_INFO, MON_ID_3B ": OUT: Device %u echo strategy set to %d",
            device_no, strategy);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
