/*
 * MON 21B (17 decimal): InUpTo8Bytes (M8INB)
 *
 * See also In8Bytes, InByte, InString, In4x2Bytes, and Out8Bytes.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [O] NoOfBytes (INTEGER2): output
 *   [O] InData (BYTES[8]): output
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC26,
 * docs/measurements/moncalls-lane2-break-2026-11-30.md), PLANC-500 through #MON_P,
 * MONITOR_CALL(21B, 1, NoOfBytes, InData(0:15)) with break strategy 1 (SetBreak):
 *   - InData is a [count][address] descriptor, as for 22B and 24B; the bytes go where
 *     the address points, never more than 8 of them, and nothing behind them is touched;
 *   - "ABCDEFGHIJ<CR>" typed ahead: 8 bytes read, NoOfBytes 8, 3 bytes left in the buffer;
 *   - "XY<CR>": 3 bytes read (the CR, a break character, is the last one), NoOfBytes 3;
 *   - no error return in either case.
 * SINTRAN III gave the bytes with the terminal's even-parity bit in bit 7; this library's
 * console has no parity bit, the same as 1B InByte here.
 *
 * nd-lang probe M21R (lane 2, LANE2 on terminal 1, SetBreak 1, 2026-12-24; BUGS.md M4): "AB" typed ahead with
 * no break character: back at once, NoOfBytes 2. Nothing typed: the call waited; "C" was typed and it did not come
 * back in 20 s; after RETURN it came back with C and the CR, NoOfBytes 2. So a call that found bytes takes them,
 * and a call that had to wait is woken only by a break character (or, NOT measured, 8 bytes: here 8 bytes end
 * the wait too, as 8 is the most the call takes).
 *
 * Not measured, so not done: a device other than a terminal (refused by name).
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_input.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_terminal_state.h"
#include <stdio.h>

MonResult mon_21B_InUpTo8Bytes(MonContext* ctx) {
    if (ctx->arg_count < 3) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    uint32_t device_no = mon_file_terminal_device(mon_read_param_word(ctx, 0));
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    if (device_no == 0) device_no = 1;
    if (mon_is_other_terminal(device_no)) {
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    if (device_no != 1u) {
        static char why[96];
        snprintf(why, sizeof why,
                 "InUpTo8Bytes (21B) on logical device %oB: only the own terminal is measured", device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }

    ConsoleIO* console = mon_file_table_get_console();
    if (!console || !console->read_char) {
        mon_set_error(ctx, MON_ERR_END_OF_FILE);
        return MON_ERROR;
    }
    if (mon_tin_line_dead()) {   /* hang-up: 316B before the wait (TTGET 5LSTA, P14) */
        mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
        return MON_ERROR;
    }
    if (!mon_tin_available()) {
        ctx->wait_requested = 1;       /* nothing typed yet: wait, as 1B does */
        ctx->wait_device = device_no;
        return MON_SUCCESS;
    }

    uint32_t desc = ctx->arg_addresses[2];
    uint32_t count = ctx->read_word(ctx->cpu, desc);
    uint32_t data_addr = ctx->read_word(ctx->cpu, desc + 4u);
    uint32_t limit = count < 8u ? count : 8u;
    /* Woken after a wait (M21R B2): back only when a break character, or as many bytes as the call takes, is in
     * the buffer; else it waits again and reads nothing. */
    if (ctx->wait_retry) {
        uint8_t pb[8], pk[8];
        const size_t have = mon_tin_peek(pb, pk, limit);
        bool any_break = false;
        for (size_t i = 0; i < have; i++) {
            if (pk[i]) any_break = true;
        }
        if (!any_break && have < limit) {
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            return MON_SUCCESS;
        }
    }

    uint32_t n = 0;
    while (n < limit) {
        /* From the terminal input buffer (BUGS.md M36): the driver step - echo, drop, and the
         * break test with the words it keeps from one character to the next (break strategy
         * 1: the character after ctrl-O, ctrl-P, ctrl-V, ctrl-X or ctrl-Z breaks) - was done
         * when the byte came in. */
        uint8_t b = 0;
        bool brk = false;
        const int got = mon_tin_take(false, &b, &brk);
        if (got == MON_TIN_LINE_GONE) {   /* hang-up while reading: 316B (TTGET 5LSTA, P14) */
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        if (got != MON_TIN_BYTE) break;
        ctx->write_byte(ctx->cpu, data_addr + n, b);
        n++;
        if (brk) break;
    }

    mon_write_param_word(ctx, 1, n);
    mon_log(MON_LOG_DEBUG, MON_ID_21B ": OUT: NoOfBytes=%u", n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
