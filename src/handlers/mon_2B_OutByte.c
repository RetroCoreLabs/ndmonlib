/*
 * MON 2B [OUTBT/OutByte]
 *
 * Writes one byte to a character device, e.g. a terminal or an opened file.
 * If the device is a word-oriented device, one word is written.
 *
 * - The program waits if the output buffer of the device is full.
 * - The pointer to the next byte is incremented when writing to mass-storage.
 * - You are advised to use the faster OutputString on the ND-500.
 *
 * Parameters:
 *   [I] DeviceNumber (WORD): Logical device number
 *   [I] OutputValue (WORD): Byte to write (low 8 bits used)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch (two 32-bit words at the CALLG
 * addresses; fewer than 2 arguments is 157B), the work below, the generated return. The
 * ND-100 entry (T = device, A = byte, skip on success, the code in A on error) is
 * mon_nd100_2B in mon_calling_gen.h. Both come from the calling: block of 2B_OutByte.yaml. */
MonResult mon_2B_OutByte(MonContext* ctx) {
    return mon_nd500_2B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_2B_OutByte(MonContext* ctx, MonArgs_2B* a) {
    uint32_t device_no = a->DeviceNumber;
    uint8_t byte_out = (uint8_t)(a->OutputValue & 0xFF);

    mon_log(MON_LOG_DEBUG, MON_ID_2B ": IN: DeviceNumber=%o, OutputValue=0x%02X ('%c')",
            device_no, byte_out,
            (byte_out >= 32 && byte_out < 127) ? byte_out : '.');

    /* Character devices 3-77B (appendix B): a device the program has not reserved is
     * error 5 "Device not reserved"; one it reserved (122B) would take the byte, and no
     * such device exists here, so the program is stopped by name. Measured under
     * SINTRAN III (new-planc probes DEV502, DEV503; BUGS.md H19). 0, 1 (own terminal)
     * and 2 (error device) go to the console below. */
    if (is_character_device(device_no) && device_no > 2) {
        if (mon_is_device_reserved(device_no, 1)) {
            static char why[96];
            snprintf(why, sizeof why,
                     "OutByte to logical device %oB: reserved, but there is no such device here",
                     device_no);
            mon_request_halt(ctx, why);
            mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);
            return MON_ERROR;
        }
        mon_log(MON_LOG_DEBUG, MON_ID_2B ": device %o not reserved", device_no);
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B Device not reserved */
        return MON_ERROR;
    }

    /* Route by device class */
    if (is_character_device(device_no) || is_terminal(device_no)) {
        /* Character device or terminal: use console I/O */
        ConsoleIO* console = mon_file_table_get_console();
        if (console && console->write_char) {
            console->write_char(console->context, byte_out);
        } else {
            /* Fallback to stdout */
            putchar(byte_out);
            fflush(stdout);
        }

        mon_log(MON_LOG_DEBUG, MON_ID_2B ": OUT: Wrote byte 0x%02X to console", byte_out);
    }
    else if (is_mass_storage_file(device_no)) {
        /* Mass storage file: write to open file table */
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        if (!entry || !entry->in_use) {
            mon_log(MON_LOG_WARN, MON_ID_2B ": File %o not open", device_no);
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }

        /* Check access mode allows writing */
        if (entry->access_mode == ACCESS_SEQ_READ || entry->access_mode == ACCESS_RAND_READ) {
            mon_log(MON_LOG_WARN, MON_ID_2B ": File %o not open for writing", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
            return MON_ERROR;
        }

        if (entry->host_file) {
            if (fputc(byte_out, entry->host_file) == EOF) {
                mon_log(MON_LOG_WARN, MON_ID_2B ": Write error on file %o", device_no);
                mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);  /* 141B Transfer error */
                return MON_ERROR;
            }
            entry->current_position++;
            mon_file_note_write(entry);
            mon_log(MON_LOG_DEBUG, MON_ID_2B ": OUT: Wrote byte 0x%02X to file %o, pos=%o",
                    byte_out, device_no, entry->current_position);
        } else {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }
    }
    else {
        /* Unsupported device type */
        mon_log(MON_LOG_WARN, MON_ID_2B ": Unsupported device %o", device_no);
        mon_set_error(ctx, MON_ERR_NO_SUCH_DEVICE_NAME);  /* 030B No such device name */
        return MON_ERROR;
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
