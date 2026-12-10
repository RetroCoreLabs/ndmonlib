/*
 * MON 22B [M8OUT/OutUpTo8Bytes]
 *
 * Writes up to 8 characters to a device, e.g. a terminal or an internal device.
 * Writing terminates when a character with value 0 is found. The 0 byte is not output.
 *
 * Note: Only for terminals, TADs, internal devices, and synchronous modems.
 * File numbers are illegal.
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER): Logical device number. Use 1 for your own terminal.
 *   [I] OutData (STRING): Address of 8 characters to be written (stops at first 0 byte).
 *
 * Returns:
 *   K flag set on error, error code in I1
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_state.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch, the work below, the generated
 * return. OutData is the address of a descriptor [count:4][address:4], as PLANC-500's #MON_P
 * hands a BYTES parameter over, and at most `count` bytes (8 at most) are written. Measured
 * under SINTRAN III VSX/500 L (nd100x with its ND-5000, nd-lang probes MC22 and MC24,
 * docs/measurements/moncalls-lane2-2026-11-30.md), device 1: BYTES(0:9) 'ABCDEFGH..' prints
 * ABCDEFGH; BYTES(0:11) 'ABCDEFGHIJKL' prints ABCDEFGH; BYTES(0:3) 'WXYZ' (followed in memory
 * by 'PQRSTUVW') prints WXYZ. (This handler once read the 8 bytes at the descriptor itself:\n * it printed nothing, since the count's first byte is 0.) The ND-100 entry (T = device, the 8 bytes in A, D, L, X, left
 * byte first; skip on success, the code in A on error; nd-lang
 * docs/measurements/moncalls-nd100-first-2026-11-30.md) is mon_nd100_22B. Both are generated
 * from the calling: block of 22B_OutUpTo8Bytes.yaml (mon_calling_gen.h). */
MonResult mon_22B_OutUpTo8Bytes(MonContext* ctx) {
    return mon_nd500_22B(ctx);
}

/* The bytes before the first 0. */
static size_t text_length(const uint8_t* text, uint32_t limit) {
    size_t n = 0;
    while (n < limit && text[n] != 0u) n++;
    return n;
}

/* The work part, the same for both CPUs: a->OutData holds the bytes the caller gave (at
 * most 8; the ND-500 fetch stops reading after a 0 byte). */
MonResult mon_work_22B_OutUpTo8Bytes(MonContext* ctx, MonArgs_22B* a) {
    uint32_t device_no = mon_file_terminal_device(a->DeviceNo);
    uint32_t limit = a->OutData_len;

    mon_log(MON_LOG_DEBUG, MON_ID_22B ": IN: DeviceNo=%o, %u bytes", device_no, limit);
    /* File numbers and numbers that are no character device or terminal: 240B "Illegal
     * device type" (not 174B or 030B), nothing printed. Measured for 100B (the scratch file,
     * open), 101B (no file open) and 777B: ND-100 program (nd-lang probes MONP1 test 5,
     * MONP2 test 0, MONP4 test 0) and PLANC-500 program on the ND-5000 (probes MC47 tests
     * 3 and 4, MC48 test 4).
     * nd-lang docs/measurements/moncalls-m10b-errors-2026-11-30.md, BUGS.md M10. */
    if (is_mass_storage_file(device_no)) {
        mon_log(MON_LOG_WARN, MON_ID_22B ": File numbers not allowed (device %o)", device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);  /* 240B Illegal device type */
        return MON_ERROR;
    }
    /* Device 0: SINTRAN III took the bytes, printed nothing and returned normally to a PLANC-500 program, before and
     * after 122B of 0 (nd-lang probe DEV505, BUGS.md H19), as 2B of 0 (M13). From an ND-100 program not measured. */
    if (device_no == 0u) {
        if (ctx->caller_nd100) {
            mon_request_halt(ctx, "OutUpTo8Bytes (22B) to device 0 from an ND-100 program: not measured");
            return MON_ERROR;
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* The error device (2) away from the console is refused as a terminal not reserved (GTOT); 162B, 504B and 2B take it. */
    if (device_no == 2u && mon_session()->terminal_no > 1u) {
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
        return MON_ERROR;
    }
    switch (mon_terminal_put_other(ctx, device_no, a->OutData, text_length(a->OutData, limit))) {
    case MON_OUT_STOPPED: return MON_ERROR;
    case MON_OUT_DONE: mon_set_success(ctx); return MON_SUCCESS;
    case MON_OUT_REFUSED:
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B: 46B, 61B (MONTN) */
        return MON_ERROR;
    case MON_OUT_NOT_OTHER: default: break;
    }
    /* 3, paper tape punch 1: 5 not reserved, 240B reserved (nd-lang probe DEV504, BUGS.md H19) */
    if (mon_is_plain_char_device(device_no)) {
        return mon_terminal_put_plain(ctx, device_no, "OutUpTo8Bytes (22B)", MON_ERR_ILLEGAL_DEVICE_TYPE);
    }
    if ((!is_character_device(device_no) && !is_terminal(device_no)) ||   /* 240B: 11B (MONTN) */
        (device_no > 1u && mon_is_no_device(device_no))) {
        mon_log(MON_LOG_WARN, MON_ID_22B ": Unsupported device %o", device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);  /* 240B Illegal device type */
        return MON_ERROR;
    }

    /* Get console I/O handler */
    ConsoleIO* console = mon_file_table_get_console();

    /* Read and output up to 8 bytes, stopping at 0 */
    int bytes_written = 0;
    for (uint32_t i = 0; i < limit; i++) {
        uint8_t b = a->OutData[i];
        if (b == 0) {
            break;  /* Stop at 0 byte */
        }

        mon_terminal_put_byte(device_no, b);
        bytes_written++;
    }

    if (!console || !console->write_char) {
        fflush(stdout);
    }

    mon_log(MON_LOG_DEBUG, MON_ID_22B ": OUT: Wrote %d bytes to device %o", bytes_written, device_no);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
