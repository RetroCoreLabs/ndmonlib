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
 * Not measured, so stopped by name: a first character that does not break (where bytes 2 to 7
 * go: D, L and X in the manual's MAC example); a device other than the own terminal; the ND-500
 * form (no calling block for it).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry: the YAML has no ND-500 calling block (not measured), so it stops by name. */
MonResult mon_310B_In8AndFlag(MonContext* ctx) {
    mon_request_halt(ctx, "In8AndFlag (310B) from an ND-500 program: not measured");
    return MON_ERROR;
}

/* The work part (ND-100 form only). */
MonResult mon_work_310B_In8AndFlag(MonContext* ctx, MonArgs_310B* a) {
    static char why[120]; /* halt_reason is kept as a pointer */
    uint32_t device_no = a->DeviceNumber;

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
    if (console->char_available && !console->char_available(console->context)) {
        ctx->wait_requested = 1; /* nothing typed yet: wait, as 1B and 21B do */
        ctx->wait_device = device_no;
        return MON_SUCCESS;
    }

    const int ch = console->read_char(console->context);
    if (ch < 0) {
        mon_request_halt(ctx, "In8AndFlag (310B): the program waits for input on device 1B and "
                              "the input has ended");
        return MON_ERROR;
    }
    if (mon_is_escape_break(device_no, (uint8_t)ch)) {
        mon_request_halt(ctx, "User break (ESCAPE)");
        return MON_ERROR;
    }

    /* TECHO, TBREAK and the terminal driver on the terminal's own strategies, tables and words;
     * before any 4B every character breaks (probes MC26 and MONQX). Shared with 21B. */
    const MonTermChar tc = mon_terminal_take_own_char(device_no, (uint8_t)ch);
    if (tc.drop || !tc.brk) {
        snprintf(why, sizeof why, "In8AndFlag (310B): the character %03oB %s; only a first "
                 "character that breaks is measured", (unsigned)ch,
                 tc.drop ? "is dropped by the echo strategy" : "does not break");
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (tc.echo && console->write_char) console->write_char(console->context, ch);

    a->Bytes01 = (uint32_t)mon_even_parity((uint8_t)ch) << 8;
    a->NoOfBytes = 0x8000u | 1u;
    mon_log(MON_LOG_DEBUG, "310B: OUT: byte %03o, NoOfBytes 100001B", (unsigned)ch);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
