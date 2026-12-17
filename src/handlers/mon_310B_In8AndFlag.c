/*
 * MON 310B (200 decimal): In8AndFlag (TBIN8)
 *
 * Reads 8 bytes from a device, e.g., a terminal. The monitor call applies to the defined echo and break setting. See SetEcho and SetBreak.
 *
 * - Input of a break character stops the reading. The number of characters read are output. It is output as a negative number if a break character has been read. That is, bit 15 is set to 1.
 * - This monitor call can be used together with SetBreak and SetEcho.
 * - Appendix F contains an ASCII table.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): input
 *   [O] NoOfBytes (INTEGER): output
 *   [O] Buffer (STRING): output
 *
 * Measured from an ND-100 program on SINTRAN III VSX/500 L on nd100x (nd-lang probe MONQX,
 * lane 2, own terminal T 1, the strategies SINTRAN gives after the log-in, A D X loaded 1 2 3):
 * typed ABC and RETURN, each of four calls read one character, echoed it and gave the skip
 * return with A = the character in bits 15 to 8 (even-parity bit set, as SINTRAN gave it), bits
 * 7 to 0 zero, D and X as loaded, and T 100001B (one byte; bit 15, a break character).
 *
 * After 4B break strategy 1 (probe MONQZ): the bytes go two a register, left byte first, into
 * A, D, L and X (the manual's MAC example: STD BYTES, COPY SL DA, STA BYTES+2, STX BYTES+3);
 * a register past the bytes read keeps what it had; T is the count, bit 15 when the last byte
 * broke. ABC RETURN: A D = A B C RETURN, T 100004B; ABCDEFGHIJK RETURN: 8 bytes in A D L X,
 * T 10B, the next call I J K RETURN, T 100004B.
 *
 * Odd counts (MONQZ rerun, typed AB, ABCD and ABCDEF, each with RETURN): T 100003B, 100005B,
 * 100007B; the low half of the last register written is 0, as for one byte.
 *
 * Not measured, so stopped by name: input that ends before 8 bytes and before a break; a device other than the own
 * terminal; the ND-500 form (no calling block for it). On a console that can show the bytes
 * waiting (peek_waiting) the call waits until 8 bytes or a break are there, so the second
 * stop is left only for a console that cannot, or input that ends for good.
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_input.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry: the YAML has no ND-500 calling block (not measured), so it stops by name. */
MonResult mon_310B_In8AndFlag(MonContext* ctx) {
    /* Measured from an ND-500 program: the errors of other numbers (nd-lang probe GTNA). */
    if (ctx->arg_count >= 1) {
        const uint32_t dev = mon_file_terminal_device(mon_read_param_word(ctx, 0));
        if (mon_is_other_terminal(dev)) {
            mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B */
            return MON_ERROR;
        }
        if (dev > 1u && mon_is_no_device(dev)) {
            mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B */
            return MON_ERROR;
        }
    }
    mon_request_halt(ctx, "In8AndFlag (310B) from an ND-500 program: not measured");
    return MON_ERROR;
}

/* The work part (ND-100 form only). */
MonResult mon_work_310B_In8AndFlag(MonContext* ctx, MonArgs_310B* a) {
    static char why[120]; /* halt_reason is kept as a pointer */
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);

    if (mon_is_other_terminal(device_no)) {
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B: 46B, 61B (MONTN) */
        return MON_ERROR;
    }
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B: 11B, 777B (MONTN) */
        return MON_ERROR;
    }
    if (device_no != 1u) {
        snprintf(why, sizeof why, "In8AndFlag (310B) on logical device %oB: only the own terminal "
                 "(1) is measured", (unsigned)device_no);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    ConsoleIO* console = mon_file_table_get_console();
    if (!console || !console->read_char) {
        mon_request_halt(ctx, "In8AndFlag (310B): no console to read from");
        return MON_ERROR;
    }
    if (mon_tin_line_dead()) {   /* hang-up: 316B before the wait (TTGET 5LSTA, P14) */
        mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
        return MON_ERROR;
    }
    /* ESCAPE with a 300B handler on, or the LOCAL character with a 276B handler on, typed in the wait: the
     * program goes on at the handler and the 310B does not come back (nd-lang probes EUSLD and LOCFD on
     * lane 2: A 4, T 4214B, X the handler, L 177777B, D the program's own). Looked at on every entry, so
     * in every slice of the wait. */
    if (mon_console_escape_to_handler(ctx)) return MON_SUCCESS;
    if (mon_console_local_to_handler(ctx)) return MON_SUCCESS;
    if (!mon_tin_available()) {
        ctx->wait_requested = 1; /* nothing typed yet: wait, as 1B and 21B do */
        ctx->wait_device = device_no;
        return MON_SUCCESS;
    }
    /* SINTRAN reads until a break character or 8 bytes (manual 310B; MONQZ: ABC RETURN came
     * as one call). The bytes reach the console one at a time - nd100x's terminal card passes
     * typed bytes on at line speed - so the call looks at the bytes waiting without taking
     * them and waits, not committed, until the line is there (mon_console_line_waiting). */
    if (mon_console_line_waiting(8u) == 0) {
        ctx->wait_requested = 1;
        ctx->wait_device = device_no;
        return MON_SUCCESS;
    }

    uint8_t bytes[8];
    unsigned n = 0;
    bool brk = false;
    while (n < 8u && !brk) {
        uint8_t b = 0;
        bool b_brk = false;
        const int got = mon_tin_take(false, &b, &b_brk);
        if (got == MON_TIN_LINE_GONE) {   /* hang-up while reading: 316B (TTGET 5LSTA, P14) */
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        if (n > 0 && got == MON_TIN_NONE) {
            snprintf(why, sizeof why, "In8AndFlag (310B): the input ended after %u bytes, before 8 "
                     "and before a break character (not measured)", n);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (got == MON_TIN_END || got == MON_TIN_NONE) {
            mon_request_halt(ctx, "In8AndFlag (310B): the program waits for input on device 1B and "
                                  "the input has ended");
            return MON_ERROR;
        }
        if (got == MON_TIN_ESCAPE) {
            if (mon_get_user_escape_enabled(1)) {
                /* only an ESCAPE first in the wait was measured (EUSLD; taken above); one after bytes
                 * already read in this call is not */
                if (n == 0u && mon_escape_handler_take(ctx)) return MON_SUCCESS;
                mon_request_halt(ctx, "In8AndFlag (310B): ESCAPE after bytes read with a user escape handler "
                                      "(300B) on: not measured"); /* BUGS.md M84 */
                return MON_ERROR;
            }
            mon_last_error_user_break();
            mon_end_program_user_break(ctx);   /* the program's files closed (lane 2, probe MPEH) */
            return MON_ERROR;
        }
        /* TECHO, TBREAK and the terminal driver on the terminal's own strategies, tables and
         * words were done when the byte came in (mon_terminal_input.h, BUGS.md M36); before
         * any 4B every character breaks (probes MC26 and MONQX). A dropped character was not
         * stored and BEL was echoed in its place; the echo of a kept one does not show the
         * typed byte's parity bit 7 (in the nd100x shell "MYPROG" echoed R, 322B, as 0xD2). */
        bytes[n++] = (uint8_t)mon_even_parity(b);
        brk = b_brk;
    }
    /* Two bytes a register, left byte first; a register past the bytes keeps what it had. For
     * an odd count the low half of the last register written is 0 (MONQZ rerun: AB RETURN gave
     * D 106400B, ABCD RETURN L 106400B, ABCDEF RETURN X 106400B). */
    uint32_t keep[4] = { 0u, a->DIn, a->LIn, a->XIn };
    uint32_t out[4];
    for (unsigned r = 0; r < 4u; r++) {
        if (2u * r < n) {
            const uint32_t lo = (2u * r + 1u < n) ? bytes[2u * r + 1u] : 0u;
            out[r] = ((uint32_t)bytes[2u * r] << 8) | lo;
        } else {
            out[r] = keep[r];
        }
    }
    a->Bytes01 = out[0];
    a->Bytes23 = out[1];
    a->Bytes45 = out[2];
    a->Bytes67 = out[3];
    a->NoOfBytes = (brk ? 0x8000u : 0u) | n;
    mon_log(MON_LOG_DEBUG, "310B: OUT: %u bytes%s", n, brk ? ", break" : "");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
