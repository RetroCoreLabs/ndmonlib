/*
 * MON 41B [ROBJE/ReadObjectEntry]
 *
 * Gets information about a file or device. An object entry describes each file.
 * It contains the file name, the access rights, the date last opened for read
 * and write, the size, and more.
 *
 * Device Classification (SINTRAN Appendix B):
 *   0, 1, 2, the terminals, numbers with no device: refused (device_refused)
 *   Octal 3-77 that is another device: -> Synthetic terminal ObjectEntry (names made up, not measured: BUGS.md M55)
 *   Octal 100-177 (64-127):   Open mass storage files -> OpenFileTable lookup
 *   All others:               Unsupported -> Error 46
 *
 * Object Entry Structure (64 bytes):
 *   Offset  Size  Field
 *   ------  ----  -----
 *   0       2     Header (bit 15=Used, 14=Write, 13=Reserved, 12=Modified)
 *   2       16    ObjectName (0x27 terminated)
 *   18      4     Type/Extension (0x27 terminated)
 *   22      2     NextVersion pointer
 *   24      2     PrevVersion pointer
 *   26      2     AccessBits (Public/Friend/Own)
 *   28      2     FileType (T/P/S/I/C/A/M/L flags)
 *   30      2     DeviceNumber
 *   32      2     (Reserved)
 *   34      2     ObjectIndex (UserIndex << 8 | EntryOffset)
 *   36      2     CurrentOpenCount
 *   38      2     TotalOpenCount
 *   40      4     DateCreated
 *   44      4     LastDateOpenedForRead
 *   48      4     LastDateOpenedForWrite
 *   52      4     PagesInFile
 *   56      4     BytesInFile (stored as value-1)
 *   60      4     FilePointer (block pointer)
 *
 * Parameters:
 *   [I] FileNumber (WORD): The file/device number
 *   [O] Buff (BYTES[64]): The 64-byte object entry buffer
 *   [O] W1: Standard Error Code on error (K flag set). See appendix A.
 *
 * Errors:
 *   46 = No such filename (unsupported device type)
 *   52 = Invalid parameter (missing arguments)
 *   53 = File not open (mass storage file not in OpenFileTable)
 *
 * Reference: SINTRAN III System Supervisor (ND-830003), Appendix C
 *            ND-60052-04-EN NORD FILE SYSTEM, Section 3.1.4
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <string.h>
#include <stdio.h>

/* Helper: Write object entry to memory buffer */
static void write_object_entry_to_memory(MonContext* ctx, uint32_t addr,
                                         const uint8_t* buffer) {
    for (int i = 0; i < 64; i++) {
        ctx->write_byte(ctx->cpu, addr + i, buffer[i]);
    }
}

/* Handle character devices (0-63): Return synthetic terminal ObjectEntry */
static MonResult handle_character_device(MonContext* ctx, uint32_t device_no,
                                         uint32_t buff_addr) {
    ObjectEntry entry;
    char name[17];

    /* Generate name based on device number */
    switch (device_no) {
        case 3:
            snprintf(name, sizeof(name), "ERROR-LOG");
            break;
        default:
            snprintf(name, sizeof(name), "DEVICE-%u", device_no);
            break;
    }

    object_entry_init_terminal(&entry, name, (uint16_t)device_no);

    /* Serialize and write to memory */
    uint8_t buffer[64];
    object_entry_to_buffer(&entry, buffer);
    write_object_entry_to_memory(ctx, buff_addr, buffer);

    mon_log(MON_LOG_INFO, MON_ID_41B ": OUT: Device %o -> '%s'",
            device_no, name);

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* Handle mass storage files (64-127): Look up in OpenFileTable */
static MonResult handle_mass_storage_file(MonContext* ctx, uint32_t file_number,
                                          uint32_t buff_addr) {
    OpenFileEntry* entry = mon_file_table_get((int)file_number);

    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_41B ": File %o not open", file_number);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Serialize ObjectEntry to buffer */
    uint8_t buffer[64];
    char why[1200];
    if (mon_file_object_entry((int)file_number, buffer, why, sizeof why) != 0) {
        mon_log(MON_LOG_WARN, MON_ID_41B ": %s", why);
        mon_request_halt(ctx, "ReadObjectEntry (41B): the side file of the open file or USERS.JSON holds a key of the wrong form; the log names it");
        return MON_ERROR;
    }
    write_object_entry_to_memory(ctx, buff_addr, buffer);

    /* Fixed fields: up to 16/4 chars, possibly with no terminator - never %s. */
    mon_log(MON_LOG_INFO, MON_ID_41B ": OUT: File %o -> '%.16s.%.4s'",
            file_number, entry->object_entry.object_name, entry->object_entry.type);

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* A device that is no mass storage file, as SINTRAN III answered (nd-lang probes MONPQ, MONTM and GTNA on lane 2,
 * at the console and at terminal 47B): 133B for 1, 2 and every terminal, the own number and the TADs too (a TAD and 2
 * from an ND-100 program only); 132B for 0 (ND-100 program only), 11B and 777B. The buffer is
 * not written. */
static bool device_refused(MonContext* ctx, uint32_t dev) {
    if (dev == 1u || dev == 2u || is_terminal(dev)) {
        mon_set_error(ctx, MON_ERR_NOT_MASS_STORAGE);   /* 133B */
        return true;
    }
    if (dev == 0u || mon_is_no_device(dev)) {
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);      /* 132B */
        return true;
    }
    return false;
}

/* The work part of the ND-100 entry (calling.nd100 of 41B_ReadObjectEntry.yaml: T the file
 * number, A the buffer, skip return; the generated return writes the 40B words). As SINTRAN III
 * answered nd-lang probe MONPQ on lane 2: an open file (the probe's file and the scratch file
 * 100B) gave its object entry, the same 64-byte layout object_entry_to_buffer writes; file 121B
 * (not open) 132B; device 1 133B (not a mass storage file), not a terminal entry as the
 * ND-500 entry above makes. Other devices were not measured and stop by name. */
MonResult mon_work_41B_ReadObjectEntry(MonContext* ctx, MonArgs_41B* a) {
    const uint32_t file_number = a->FileNumber;
    if (is_mass_storage_file(file_number)) {
        OpenFileEntry* entry = mon_file_table_get((int)file_number);
        if (!entry || !entry->in_use) {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B, MONPQ case 04 */
            return MON_ERROR;
        }
        char why[1200];
        if (mon_file_object_entry((int)file_number, a->Buff, why, sizeof why) != 0) {
            mon_log(MON_LOG_WARN, MON_ID_41B ": %s", why);
            mon_request_halt(ctx, "ReadObjectEntry (41B): the side file of the open file or USERS.JSON holds a key of the wrong form; the log names it");
            return MON_ERROR;
        }
        a->Buff_len = 64;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (device_refused(ctx, file_number)) return MON_ERROR;
    mon_request_halt(ctx, "ReadObjectEntry (41B) from an ND-100 program on a device other than "
                          "an open file or device 1 was not measured on SINTRAN III");
    return MON_ERROR;
}

MonResult mon_41B_ReadObjectEntry(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_41B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read input parameter: FileNumber (WORD = 32-bit) */
    uint32_t file_number = mon_read_param_word(ctx, 0);
    uint32_t buff_addr = ctx->arg_addresses[1];

    MON_LOG_IN_WORD(ctx, 0, "FileNumber");

    mon_log(MON_LOG_DEBUG, MON_ID_41B ": IN: FileNumber=%o, BuffAddr=0x%08X",
            file_number, buff_addr);

    /*
     * Route by device class (SINTRAN Appendix B):
     *   - Character devices (0-63): Console I/O
     *   - Mass storage files (64-127): OpenFileTable lookup
     *   - 0, 1, 2, terminals, numbers with no device: 133B or 132B
     *   - All others: Error 46 (unsupported)
     */
    if (!is_mass_storage_file(file_number) && device_refused(ctx, file_number)) return MON_ERROR;

    if (is_character_device(file_number)) {
        return handle_character_device(ctx, file_number, buff_addr);
    }

    if (is_mass_storage_file(file_number)) {
        return handle_mass_storage_file(ctx, file_number, buff_addr);
    }

    /* Unsupported device class */
    mon_log(MON_LOG_WARN, MON_ID_41B ": Unsupported device %o", file_number);
    mon_set_error(ctx, MON_ERR_NO_SUCH_DEVICE_NAME);  /* 030B No such device name */
    return MON_ERROR;
}
