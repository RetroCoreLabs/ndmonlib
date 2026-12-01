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
 * Not measured, so not done: a device other than a terminal (refused by name); and what
 * SINTRAN does when the buffer runs out before 8 bytes and before a break character.
 * Here the call then ends with the bytes it has (BUGS.md M4).
 */

#include "mon.h"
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

    uint32_t device_no = mon_read_param_word(ctx, 0);
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    if (device_no == 0) device_no = 1;
    if (!is_terminal(device_no) && device_no != 1u) {
        static char why[96];
        snprintf(why, sizeof why,
                 "InUpTo8Bytes (21B) on logical device %oB: only a terminal is measured", device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }

    ConsoleIO* console = mon_file_table_get_console();
    if (!console || !console->read_char) {
        mon_set_error(ctx, MON_ERR_END_OF_FILE);
        return MON_ERROR;
    }
    if (console->char_available && !console->char_available(console->context)) {
        ctx->wait_requested = 1;       /* nothing typed yet: wait, as 1B does */
        ctx->wait_device = device_no;
        return MON_SUCCESS;
    }

    uint32_t desc = ctx->arg_addresses[2];
    uint32_t count = ctx->read_word(ctx->cpu, desc);
    uint32_t data_addr = ctx->read_word(ctx->cpu, desc + 4u);
    uint32_t limit = count < 8u ? count : 8u;

    uint32_t n = 0;
    while (n < limit) {
        if (n > 0 && console->char_available && !console->char_available(console->context)) {
            break;
        }
        int ch = console->read_char(console->context);
        if (ch < 0) break;
        ctx->write_byte(ctx->cpu, data_addr + n, (uint8_t)ch);
        n++;
        /* The terminal driver's break test with the words it keeps from one character to the
         * next (break strategy 1: the character after ctrl-O, ctrl-P, ctrl-V, ctrl-X or
         * ctrl-Z breaks). Echo and drop are not done by this call (they never were here). */
        if (mon_terminal_take_break(device_no, (uint8_t)ch)) break;
    }

    mon_write_param_word(ctx, 1, n);
    mon_log(MON_LOG_DEBUG, MON_ID_21B ": OUT: NoOfBytes=%u", n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
