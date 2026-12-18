/*
 * MON 24B [B8OUT/Out8Bytes]
 *
 * Writes 8 bytes to a character device, e.g. a terminal. All 8 bytes are output.
 * Unlike OutUpTo8Bytes which stops at 0 byte.
 *
 * On the ND-500, you are advised to use the faster OutputString.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): Logical device number. See appendix B.
 *   [I] OutData (STRING): Address of buffer containing 8 bytes to write.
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
#include <stdio.h>

MonResult mon_24B_Out8Bytes(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_24B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    uint32_t device_no = mon_file_terminal_device(mon_read_param_word(ctx, 0));
    /* OutData is the address of a descriptor [count:4][address:4], as PLANC-500's
     * #MON_P hands a BYTES parameter over, and min(count, 8) bytes are written.
     * Measured under SINTRAN III VSX/500 L (nd100x with its ND-5000, nd-lang probes
     * MC22 and MC24, docs/measurements/moncalls-lane2-2026-11-30.md), device 1:
     * BYTES(0:9) 'ABCDEFGH..' prints ABCDEFGH; BYTES(0:11) 'ABCDEFGHIJKL' prints
     * ABCDEFGH; BYTES(0:3) 'WXYZ' (followed in memory by 'PQRSTUVW') prints WXYZ.
     * This handler printed the 8 bytes of the descriptor itself (the count and the
     * address). The file-number path below uses the same bytes; a file was not
     * measured. */
    uint32_t desc = ctx->arg_addresses[1];
    uint32_t count = ctx->read_word(ctx->cpu, desc);
    uint32_t data_addr = ctx->read_word(ctx->cpu, desc + 4u);
    uint32_t n = count < 8u ? count : 8u;

    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    mon_log(MON_LOG_DEBUG, MON_ID_24B ": IN: DeviceNo=%o, DataAddr=0x%08X",
            device_no, data_addr);

    /* Device 0: SINTRAN III took the bytes, printed nothing and returned normally to a PLANC-500 program, before and
     * after 122B of 0 (nd-lang probe DEV505, BUGS.md H19), as 2B of 0 (M13). From an ND-100 program not measured. */
    if (device_no == 0u) {
        if (ctx->caller_nd100) {
            mon_request_halt(ctx, "Out8Bytes (24B) to device 0 from an ND-100 program: not measured");
            return MON_ERROR;
        }
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (device_no == 2u && mon_session()->terminal_no > 1u) {   /* the error device away from the console (GTOT) */
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
        return MON_ERROR;
    }
    {
        uint8_t text[8];
        for (uint32_t i = 0; i < n; i++) text[i] = ctx->read_byte(ctx->cpu, data_addr + i);
        switch (mon_terminal_put_other(ctx, device_no, text, n)) {
        case MON_OUT_STOPPED: return MON_ERROR;
        case MON_OUT_DONE: mon_set_success(ctx); return MON_SUCCESS;
        case MON_OUT_REFUSED:
            mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B, nd-lang probe GTNA */
            return MON_ERROR;
        case MON_OUT_NOT_OTHER: default: break;
        }
    }
    /* 3, paper tape punch 1: 5 not reserved, 240B reserved (nd-lang probe DEV504, BUGS.md H19) */
    if (mon_is_plain_char_device(device_no)) {
        return mon_terminal_put_plain(ctx, device_no, "Out8Bytes (24B)", MON_ERR_ILLEGAL_DEVICE_TYPE);
    }
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    /* Route by device class */
    if (is_character_device(device_no) || is_terminal(device_no)) {
        /* Character device or terminal: use console I/O */
        ConsoleIO* console = mon_file_table_get_console();

        /* Output min(count, 8) bytes */
        for (uint32_t i = 0; i < n; i++) {
            uint8_t b = ctx->read_byte(ctx->cpu, data_addr + i);
            mon_terminal_put_byte(device_no, b);
        }

        if (!console || !console->write_char) {
            fflush(stdout);
        }

        mon_log(MON_LOG_DEBUG, MON_ID_24B ": OUT: Wrote %u bytes to device %o", n, device_no);
    }
    else if (is_mass_storage_file(device_no)) {
        /* Mass storage file: write to open file table */
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        MON_FILE_ACCESS_UNMEASURED(ctx, entry, "Out8Bytes (24B)");  /* BUGS.md M23 */
        if (!entry || !entry->in_use) {
            mon_log(MON_LOG_WARN, MON_ID_24B ": File %o not open", device_no);
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }

        /* Check access mode allows writing */
        if (entry->access_mode == ACCESS_SEQ_READ || entry->access_mode == ACCESS_RAND_READ) {
            mon_log(MON_LOG_WARN, MON_ID_24B ": File %o not open for writing", device_no);
            mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
            return MON_ERROR;
        }

        if (entry->host_file) {
            uint8_t buffer[8];
            for (uint32_t i = 0; i < n; i++) {
                buffer[i] = ctx->read_byte(ctx->cpu, data_addr + i);
            }

            size_t written = mon_file_host_write(entry, buffer, n);
            if (written != n) {
                mon_log(MON_LOG_WARN, MON_ID_24B ": Write error on file %o", device_no);
                mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
                return MON_ERROR;
            }
            mon_file_host_flush(entry);
            entry->current_position += n;
            mon_file_note_write(entry);
            mon_log(MON_LOG_DEBUG, MON_ID_24B ": OUT: Wrote %u bytes to file %o, pos=%o", n,
                    device_no, entry->current_position);
        } else {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }
    }
    else {
        /* Unsupported device type */
        mon_log(MON_LOG_WARN, MON_ID_24B ": Unsupported device %o", device_no);
        mon_set_error(ctx, MON_ERR_NO_SUCH_DEVICE_NAME);  /* 030B No such device name */
        return MON_ERROR;
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
