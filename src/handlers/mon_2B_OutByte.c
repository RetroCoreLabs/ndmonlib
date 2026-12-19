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

#include "mon_session.h"
#include "mon_batch.h"
#include "mon.h"
#include "mon_terminal_state.h"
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
    /* The number of a second TERMINAL open (130B) is the own terminal: SINTRAN III wrote 2B on
     * it to the terminal (nd-lang probes G5TM, G5TN case 3; mon_file_table.c terminal_open). */
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);
    uint8_t byte_out = (uint8_t)(a->OutputValue & 0xFF);

    mon_log(MON_LOG_DEBUG, MON_ID_2B ": IN: DeviceNumber=%o, OutputValue=0x%02X ('%c')",
            device_no, byte_out,
            (byte_out >= 32 && byte_out < 127) ? byte_out : '.');

    /* A number above 177777B: 127B "File number out of range". SINTRAN III gave 127B for
     * device -1 from a PLANC-500 program on the ND-5000 (CALLG word 37777777777B) and 123B
     * for device -1 from an ND-100 program (T = 177777B); nd-lang tests/moncall M2 case 06,
     * docs/measurements/moncall-t1-2b-2026-11-30.md, BUGS.md M14. Only the ND-500 entry
     * (mon_fetch_nd500_2B, a 32-bit word) can hand over such a number; the ND-100 entry
     * gives 16 bits from T, and 177777B falls to the 123B case at the end. Measured for -1
     * only: where in 200000B..37777777777B the 127B answer starts is not known. */
    if (device_no > 0177777u) {
        mon_log(MON_LOG_WARN, MON_ID_2B ": device %o above 177777B", device_no);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* Device 0: SINTRAN III takes the byte, prints nothing and returns normally, from both
     * CPUs (nd-lang tests/moncall M2 case 05, moncall-t1-2b-2026-11-30.md, BUGS.md M13).
     * What SINTRAN does with the byte is not known; nothing was seen on the terminal. */
    if (device_no == 0u) {
        mon_log(MON_LOG_DEBUG, MON_ID_2B ": device 0, byte taken, nothing written");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    /* An RT program (MonSession.rt_program): OUTBT to device 1 wrote the byte on the console, skip
     * return, A kept, with the console logged in (nd-lang probes DEV1A and DEV1B, lane 2 run 3,
     * rt-loading-lane2-2026-12-05.md section 4) and with nobody logged in on it (probe DEV1L, after
     * LOGOUT on the console: test-content-lane2-2026-12-17.md section 12); the host's ConsoleIO of the
     * RT session carries it to the console, through the path below.
     * Device 2, the error device, from an RT program (nd-lang probe DEV2E, docs/measurements/
     * rt-device2-lane2-2026-12-19.md): with the error device 1 (GET-ERROR-DEVICE gave 1 before any
     * SET-ERROR-DEVICE, and after SET-ERROR-DEVICE 1) the byte went to the console, skip return, A kept:
     * written here as device 1 is. Another error device (SET-ERROR-DEVICE 37, as UE-FUNC-C gives) was not
     * measured and stops by name. */
    if (mon_session()->rt_program != NULL && device_no == 2u) {
        uint16_t err = 1u;
        (void)mon_error_device_get(&err);   /* not set: 1, as GET-ERROR-DEVICE answered */
        if (err != 1u) {
            static char why[120];
            snprintf(why, sizeof why,
                     "OutByte (2B) of device 2 from an RT program with error device %oB: not measured", (unsigned)err);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        device_no = 1u;
    }

    /* Character devices 3-77B (appendix B): a device the program has not reserved is
     * error 5 "Device not reserved"; one it reserved (122B) would take the byte, and no
     * such device exists here, so the program is stopped by name. Measured under
     * SINTRAN III (new-planc probes DEV502, DEV503; BUGS.md H19). 1 (own terminal)
     * and 2 (error device) go to the console below; 0 is handled above. */
    if (device_no > 2 && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B: 11B, from both CPUs (MONTN, GTNA) */
        return MON_ERROR;
    }
    switch (mon_terminal_put_other(ctx, device_no, &byte_out, 1u)) {
    case MON_OUT_STOPPED: return MON_ERROR;
    case MON_OUT_DONE: mon_set_success(ctx); return MON_SUCCESS;
    case MON_OUT_REFUSED:
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B, also when another session has it reserved */
        return MON_ERROR;
    case MON_OUT_NOT_OTHER: default: break;
    }
    if (is_character_device(device_no) && device_no > 2 && !is_terminal(device_no)) {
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
        mon_terminal_put_byte(device_no, byte_out);
        fflush(stdout);

        mon_log(MON_LOG_DEBUG, MON_ID_2B ": OUT: Wrote byte 0x%02X to console", byte_out);
    }
    else if (is_mass_storage_file(device_no)) {
        /* Mass storage file: write to open file table */
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        MON_FILE_ACCESS_UNMEASURED(ctx, entry, "OutByte (2B)");  /* BUGS.md M23 */
        if (!entry || !entry->in_use) {
            /* 123B, not 132B: SINTRAN III answered 2B to file number 101B (no file open) with
             * 123B "Not open for sequential write" from an ND-100 program (nd-lang probe MONP4
             * test 1), and to 100B after 43B had closed it (MONP5 test 3);
             * nd-lang docs/measurements/moncalls-m10b-errors-2026-11-30.md, BUGS.md M10. */
            mon_log(MON_LOG_WARN, MON_ID_2B ": File %o not open", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
            return MON_ERROR;
        }

        /* Only a file open for sequential writing takes a byte: anything else is 123B "Not
         * open for sequential write". Measured for random read or write (access 2): file
         * 101B opened by 50B with access 2 gave 123B (nd-lang probe MONP5 test 1), and the
         * scratch file 100B, which SINTRAN III has open at login (43B closed it, MONP5 test
         * 2; ndmonlib opens it with access 2), gave 123B from both CPUs (MONP1 test 3, MC47
         * test 2). The modes 0 (sequential write), 4 (sequential read or write) and 5
         * (append) are taken as sequential writing from their names; only access 2 and the
         * scratch file were measured. BUGS.md M10. */
        if (entry->access_mode != ACCESS_SEQ_WRITE && entry->access_mode != ACCESS_SEQ_RDWR &&
            entry->access_mode != ACCESS_SEQ_APPEND) {
            mon_log(MON_LOG_WARN, MON_ID_2B ": File %o not open for writing", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
            return MON_ERROR;
        }

        if (entry->host_file) {
            uint8_t one = (uint8_t)byte_out;
            if (mon_file_host_write(entry, &one, 1) != 1) {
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
    else if (device_no >= 0200u && device_no <= 03777u) {
        /* 200B to 3777B, measured one by one from an ND-100 program on lane 2 (nd-lang probes
         * MONUE, MONUF, MONUG, MONUH, MONUI, MONUJ, MONUK, MONUL; docs/measurements/
         * moncall-2b-devices-200b-3777b-2026-12-11.md): the numbers of mon_lane2_device_not_reserved
         * gave 5 DEVICE NOT RESERVED, every other number up to 3400B gave 123B. 1206B took the byte
         * (skip return) and 3401B ended the program with ERROR 14 OUTSIDE SEGMENT BOUNDS in BAK01;
         * what those two are, and 3402B to 3777B (the run hung there), is not known. BUGS.md M10. */
        if (mon_lane2_device_not_reserved(device_no)) {
            mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B Device not reserved */
            return MON_ERROR;
        }
        if (device_no == 01206u || device_no > 03400u) {
            static char why[192];
            snprintf(why, sizeof why,
                     "OutByte (2B) to device %oB: %s on SINTRAN III", device_no,
                     device_no == 01206u ? "took the byte with the skip return, which device it is is not known,"
                     : device_no == 03401u ? "ended the program with ERROR 14 OUTSIDE SEGMENT BOUNDS"
                                           : "not measured (the lane-2 run hung)");
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
        return MON_ERROR;
    }
    else {
        /* A number that is no character device, file or terminal: 123B "Not open for
         * sequential write", not 030B. Measured for device 777B only: ND-100 program
         * (nd-lang probe MONP1 test 2, and MONP2 test 1 with 1102B in A) and PLANC-500
         * program on the ND-5000 (probe MC47 test 1); nothing printed.
         * nd-lang docs/measurements/moncalls-m10b-errors-2026-11-30.md, BUGS.md M10.
         * Other numbers in this range were not measured. */
        mon_log(MON_LOG_WARN, MON_ID_2B ": Unsupported device %o", device_no);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_WRITE);  /* 123B Not open for sequential write */
        return MON_ERROR;
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
