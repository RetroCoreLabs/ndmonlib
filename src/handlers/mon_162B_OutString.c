/*
 * MON 162B [OUTST/OutString]
 *
 * Writes a string of characters to a peripheral file, e.g., a terminal or a printer.
 *
 * - You cannot use this monitor call for mass-storage files.
 * - The output buffer of the device may be too small. Then the program waits
 *   until the required buffer space becomes available.
 * - Parameters are fetched and returned through the alternative page table.
 * - The maximum string length is 2048 bytes (as in OutputString).
 * - For performance reasons, it is inadvisable to use this call from the ND-500.
 *   Use OutputString (504B) instead.
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER): Logical device number. Cannot use 1 for own terminal.
 *       Use ExecutionInfo to get its logical device number. File numbers are illegal.
 *   [I] TextWrite (STRING): Address of character string to be output (max 2048 bytes).
 *   [I] NoOfBytes (INTEGER): Number of characters to write.
 *   [O] ReturnStatus (INTEGER): Return status (output).
 *
 * Returns:
 *   K flag set on error, error code in I1
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_state.h"
#include <stdlib.h>
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "mon_dump.h"
#include <stdio.h>

#define MAX_OUTSTRING_LENGTH 2048

/* Output-string control bytes (carve 162B-OutString OUTST loop, byte-verified):
 *   047B (0x27, apostrophe ') = STRING TERMINATOR - stop output here.
 *   044B (0x24, dollar '$')   = emit '$' then a line feed (012B).
 * The ND LINKER calls OUTST in a 2-ARG, terminator-driven form (DeviceNo, Text)
 * with NO byte count; our old code required a 3-arg count form and errored,
 * so the linker's banner/prompt never appeared. Accept 2 or 3+ args: an
 * explicit NoOfBytes (arg2) caps the length, and the 0x27 terminator always
 * stops output. */
#define OUTST_TERMINATOR 0x27u
#define OUTST_DOLLAR     0x24u

/* The ND-100 status in A on a refusal, read in the L07 carve (025-S3IRPIT; MCTAB[162B] = 3OUTS 112671B, nd-lang
 * docs/measurements/linker-214b-162b-2026-12-12.md section 3): 3OUTS calls 112130B with the device number. A number
 * 100B-177B (masked with 177700B, cell 112173B, giving 100B: a file number) or a device with no datafield (112201B
 * JXZ) goes to 112247B: SAA 2, ORA 12 (cell 112262B = 140000B), STA ,B 12, so A = 140000B OR 2 = 140002B. The same
 * ORA makes 140005B on the path at 112211B (SAA 5, the device reserved by another). What bits 15 and 14 mean is not
 * named in the carve; the NPL source of 3OUTS is not in the P2 build. */
#define OUTS_ND100_FLAGS 0140000u
#define OUTS_ND100_NOT_DEVICE  (OUTS_ND100_FLAGS | 2u)   /* 140002B: a file number or no datafield */
#define OUTS_ND100_RESERVED    (OUTS_ND100_FLAGS | 5u)   /* 140005B: reserved by another (5 DEVICE NOT RESERVED) */

/* The ND-500 entry the registry calls: the generated fetch (fewer than 2 arguments is 157B;
 * 2 = descriptor, 3 or more = the text and NoOfBytes; the bytes copied up to the apostrophe),
 * the work below, the generated return (ReturnStatus to a fourth argument when there is one,
 * and to W1 on success). The ND-100 entry (A = address of a list of three addresses: device,
 * text, count; no skip; the status in A; nd-lang
 * docs/measurements/moncalls-nd100-first-2026-11-30.md) is mon_nd100_162B. Both are generated
 * from the calling: block of 162B_OutString.yaml (mon_calling_gen.h). */
MonResult mon_162B_OutString(MonContext* ctx) {
    return mon_nd500_162B(ctx);
}

/* The text for another terminal, as the loop of the own one below writes it: it ends at an apostrophe, and a
 * line feed follows a dollar sign. */
static MonOutResult put_other(MonContext* ctx, uint32_t device_no, const uint8_t* text, uint32_t count) {
    uint8_t out[2u * MAX_OUTSTRING_LENGTH];
    size_t n = 0;
    for (uint32_t i = 0; i < count && text[i] != OUTST_TERMINATOR && n + 1u < sizeof out; i++) {
        out[n++] = text[i];
        if (text[i] == OUTST_DOLLAR) out[n++] = '\n';
    }
    return mon_terminal_put_other(ctx, device_no, out, n);
}

/* The work part, the same for both CPUs: a->TextWrite holds the bytes the caller gave, already
 * cut to the count and to 2048, and ending at the apostrophe when there is one. */
MonResult mon_work_162B_OutString(MonContext* ctx, MonArgs_162B* a) {
    uint32_t device_no = mon_file_terminal_device(a->DeviceNo);
    uint32_t limit = a->TextWrite_len;

    mon_log(MON_LOG_DEBUG, MON_ID_162B ": IN: DeviceNo=%o, %u bytes", device_no, limit);
    /* File numbers, and numbers that are no character device or terminal: error 123B "Not
     * open for sequential write", nothing printed. Measured for 100B (the scratch file, open),
     * 101B (no file open) and 777B: from a PLANC-500 program on the ND-5000 the call takes the
     * error return with 123B (nd-lang probes MC47 tests 5 and 6, MC48 test 6); from an ND-100
     * program (100B and 777B measured) there is no error return
     * and A holds 140002B (probes MONP1 tests 7, 8 and MONP3 tests 0, 2, with counts 5, 3
     * and 0) - that value (OUTS_ND100_NOT_DEVICE above, 140000B OR 2 as 3OUTS makes it) is the
     * nd100 return's error_status in 162B_OutString.yaml, not set here. ReturnStatus is left alone: the ND-500 return writes it only on success.
     * (Before 2026-11-30 a file number gave 174B and 52 in ReturnStatus, from no source,
     * and 777B printed the text.)
     * nd-lang docs/measurements/moncalls-m10b-errors-2026-11-30.md, BUGS.md M10. */
    if (ctx->caller_nd100) {
        /* Another terminal not reserved (below), and the error device (2) away from the console: nothing printed, 140005B
         * in A, at P+1 as always (nd-lang probe MONTW at the console and at 47B: 44B, 47B, 61B, 1040B, 2). After 122B of
         * its output part another terminal takes the text, A 0 (probe MONOT); 2 does not from an ND-100 program. */
        if (device_no == 2u && mon_session()->terminal_no > 1u) {
            a->ReturnStatus = OUTS_ND100_RESERVED;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    switch (put_other(ctx, device_no, a->TextWrite, limit)) {
    case MON_OUT_STOPPED: return MON_ERROR;
    case MON_OUT_DONE:
        a->ReturnStatus = 0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    case MON_OUT_REFUSED:
        if (ctx->caller_nd100) {
            a->ReturnStatus = OUTS_ND100_RESERVED;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);   /* 1003B, nd-lang probe GTNA */
        return MON_ERROR;
    case MON_OUT_NOT_OTHER: default: break;
    }
    /* 3, paper tape punch 1: 5 not reserved; reserved, SINTRAN III took the text (normal return, ReturnStatus 0), and
     * there is no punch here (nd-lang probe DEV504, BUGS.md H19) */
    if (mon_is_plain_char_device(device_no)) {
        return mon_terminal_put_plain(ctx, device_no, "OutString (162B)", 0);
    }
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);   /* 123B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    if (is_mass_storage_file(device_no) ||
        (!is_character_device(device_no) && !is_terminal(device_no))) {
        mon_log(MON_LOG_WARN, MON_ID_162B ": device %o refused", device_no);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
        return MON_ERROR;
    }

    /* String-source resolution:
     *  - 2-arg form (the LINKER): arg1 is the address of an ND-500 STRING
     *    DESCRIPTOR {element_count@+0, base_address@+4} (big-endian words), the
     *    same layout SCOMP/SCOPA use. Output element_count bytes from base.
     *  - 3+-arg form: arg1 is the raw character address, bounded by NoOfBytes.
     * Both still honour the 0x27 terminator. (Verified: the linker's arg1
     * 0xB0056B34 = {count=0xC8, base=0xB0056A6C}; the raw bytes there are the
     * descriptor, not text.)
     * Since 2026-11-30 this choice is made by the generated ND-500 fetch
     * (mon_fetch_nd500_162B, from the nd500 part of the calling: block), which copies
     * the bytes into a->TextWrite; the ND-100 has one form only (a list in A). */

    /* Device 0: SINTRAN III took the text, printed nothing and answered normally with
     * function value 0, as 2B does with one byte (BUGS.md M13). Measured on lane 2:
     * ADA-COMPILER-A00 writes "  SOURCE FILE : " and the file name to device 0 in
     * COMPILE ADA-DEMO 0 (nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md
     * section 3). What SINTRAN does with the text is not known. Measured from the ND-500
     * only; that an ND-100 program gets the same is inference from 2B, where both CPUs
     * agreed. */
    if (device_no == 0u) {
        mon_log(MON_LOG_DEBUG, MON_ID_162B ": device 0, %u bytes taken, nothing written", limit);
        a->ReturnStatus = 0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    ConsoleIO* console = mon_file_table_get_console();
    uint32_t written = 0;
    for (uint32_t i = 0; i < limit; i++) {
        uint8_t b = a->TextWrite[i];
        if (b == OUTST_TERMINATOR) {
            break;  /* apostrophe terminates the string */
        }
        if (b == OUTST_DOLLAR) {
            /* '$' emits itself followed by a line feed (carve 41043-41052). */
            mon_terminal_page_before();   /* stop on a full page (TERMO bit 2) */
            mon_console_ring_put('$');
            if (console && console->write_char) console->write_char(console->context, (char)OUTST_DOLLAR);
            else putchar('$');
            mon_terminal_page_after('$');
            mon_terminal_page_before();
            mon_console_ring_put('\n');
            if (console && console->write_char) console->write_char(console->context, '\n');
            else putchar('\n');
            mon_terminal_page_after('\n');
            written += 2;
            continue;
        }
        mon_terminal_put_byte(device_no, (uint8_t)b);
        written++;
    }

    if (!console || !console->write_char) fflush(stdout);

    /* Status output slot (only present in the extended arg form). */
    a->ReturnStatus = 0;  /* 0 = success; the generated return puts it where the CPU wants it */

    /* The status also comes back in W1. PLANC-500's #MON_P hands 162B the
     * two-argument form (device, descriptor with the count cut to NoOfBytes) and
     * stores W1 into the program's status parameter after the call. Measured under
     * SINTRAN III VSX/500 L (nd100x with its ND-5000, probe MC22 of nd-lang,
     * docs/measurements/power-and-moncalls-2026-11-29.md section 4):
     * MONITOR_CALL(162B, dev, msg, 5, st) prints the first 5 bytes and st is 0.
     * Left alone, W1 still held the address of the call (F8000072H) and that
     * became st. The generated ND-500 return sets W1 from a->ReturnStatus on success. */

    mon_log(MON_LOG_DEBUG, MON_ID_162B ": OUT: Wrote %u bytes to device %o", written, device_no);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
