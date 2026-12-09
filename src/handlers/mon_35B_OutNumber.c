/*
 * MON 35B [IOUT/OutNumber]
 *
 * Writes a number to the user's terminal.
 * The number can be output as binary, octal, decimal, or hexadecimal.
 *
 * The number may be in the range -32768 to 32767.
 *
 * Parameters:
 *   [I] Format (INTEGER): Output format:
 *       2 = binary (bit pattern)
 *       8 = octal
 *       10 = decimal
 *       16 = hexadecimal
 *   [I] Number (INTEGER): The number to be written (-32768 to 32767).
 *
 * Returns:
 *   No error return
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_terminal_state.h" /* stop on a full page */
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_dump.h"
#include <stdio.h>
#include <string.h>

/* Helper to write a string to console */
static void write_string_to_console(const char* text) {
    ConsoleIO* console = mon_file_table_get_console();

    for (int i = 0; text[i] != '\0'; i++) {
        mon_terminal_page_before();   /* stop on a full page (TERMO bit 2) */
        mon_console_ring_put((uint8_t)text[i]);
        if (console && console->write_char) {
            console->write_char(console->context, (uint8_t)text[i]);
        } else {
            putchar(text[i]);
        }
        mon_terminal_page_after((uint8_t)text[i]);
    }

    if (!console || !console->write_char) {
        fflush(stdout);
    }
}

/*
 * What SINTRAN III prints, from a PLANC-500 program on the ND-5000 (SINTRAN III VSX/500 L
 * on nd100x, nd-lang probes ON35, ON35B, ON35C, ON35D run with tools/image/lane2-probes.sh,
 * nd-lang docs/measurements/tutorial-sintran-2026-11-30.md). The number is the whole 32-bit
 * word, taken without sign:
 *
 *   Format 8   a blank, 11 octal digits, B          42 -> " 00000000052B", -42 -> " 37777777726B"
 *   Format 16  8 hex digits (capitals), H           42 -> "0000002AH",     -1  -> "FFFFFFFFH"
 *   Format 2   32 binary digits: 2, then ten groups of 3, each group followed by a blank
 *              42 -> "00 000 000 000 000 000 000 000 000 101 010 "
 *   otherwise  (10, and also 0, 1, 3, 7 as measured) a blank, the decimal digits, D:
 *              42 -> " 42D", 0 -> " 0D", 2147483648 -> " 2147483648D", 3147483647 ->
 *              " 3147483647D"; from 3147483648 (2^31 + 10^9) up to 37777777777B it printed
 *              " 0D" (measured at 3147483648, 3147483649, 3148000000, 3200000000, 3221225470,
 *              3221225471, 3221225472, ..., 4294967295, eighteen values in all).
 *
 * The manual's range (-32768 to 32767) is the ND-100 one; the ND-100 form was not measured.
 */
#define MON_35B_DECIMAL_LIMIT 3147483648u /* 2^31 + 10^9: the first value printed as 0 */

static void to_binary_string(uint32_t value, char* buf) {
    int at = 0;
    for (int bit = 31; bit >= 0; bit--) {
        buf[at++] = ((value >> bit) & 1u) ? '1' : '0';
        if (bit % 3 == 0) buf[at++] = ' ';   /* after bits 30, 27, ..., 0 */
    }
    buf[at] = '\0';
}

static void to_octal_string(uint32_t value, char* buf) {
    sprintf(buf, " %011oB", (unsigned int)value);
}

static void to_hex_string(uint32_t value, char* buf) {
    sprintf(buf, "%08XH", (unsigned int)value);
}

static void to_decimal_string(uint32_t value, char* buf) {
    if (value >= MON_35B_DECIMAL_LIMIT) value = 0u;
    sprintf(buf, " %uD", (unsigned int)value);
}

MonResult mon_35B_OutNumber(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_35B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    uint32_t format = mon_read_param_word(ctx, 0);
    uint32_t number = mon_read_param_word(ctx, 1);   /* all 32 bits, no sign (above) */

    MON_LOG_IN_WORD(ctx, 0, "Format");
    MON_LOG_IN_WORD(ctx, 1, "Number");

    mon_log(MON_LOG_DEBUG, MON_ID_35B ": IN: Format=%o, Number=%o",
            format, number);

    /* Buffer for output string: the binary form is the longest, 32 digits + 11 blanks */
    char output[48];

    switch (format) {
        case 2:
            to_binary_string(number, output);
            break;
        case 8:
            to_octal_string(number, output);
            break;
        case 16:
            to_hex_string(number, output);
            break;
        case 10:
        default:
            to_decimal_string(number, output);
            break;
    }

    /* Output to console */
    write_string_to_console(output);

    mon_log(MON_LOG_DEBUG, MON_ID_35B ": OUT: Output=\"%s\"", output);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
