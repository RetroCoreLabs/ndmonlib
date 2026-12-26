/*
 * MON 74B (60 decimal): SetStartByte (SETBT)
 *
 * Sets the next byte to be read or written in an opened mass-storage file.
 * 
 * - The bytes in a file are numbered upwards from 0.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): input
 *   [I] BytePointer (INTEGER4): input
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* The work part of the ND-100 entry (calling.nd100 of 74B_SetStartByte.yaml: T the file, A and
 * D the pointer, skip on success). As SINTRAN III answered nd-lang probe MONPS on lane 2: a
 * pointer inside the file, or past its end inside the space the file has on the disc, is set
 * (the scratch file 100B to 1000B; a 5-byte file to 40B, where 1B then gave 003B); 20000B on
 * the 5-byte file gave 022B; a file not open 132B. How much space a file has on the disc is not
 * known here (the host file holds only its bytes), so a pointer past the end of the file's bytes
 * stops by name. */
MonResult mon_work_74B_SetStartByte(MonContext* ctx, MonArgs_74B* a) {
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNumber);
    if (!entry) return MON_ERROR;
    uint32_t size = 0;
    if (mon_file_size(entry, &size) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    if (a->BytePointer > size) {
        mon_request_halt(ctx, "SetStartByte (74B) from an ND-100 program past the end of the file: "
                              "SINTRAN III set it or gave 022B by the file's space on the disc, "
                              "which is not known here");
        return MON_ERROR;
    }
    entry->current_position = a->BytePointer;
    if (entry->host_file && mon_file_host_seek(entry, a->BytePointer) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_74B_SetStartByte(MonContext* ctx) {
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_74B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* FileNumber [I], BytePointer [I] - both 32-bit words on ND-500 */
    uint32_t file_no = (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
    uint32_t byte_ptr = mon_read_param_word(ctx, 1);

    MON_LOG_IN_WORD(ctx, 0, "FileNumber");
    MON_LOG_IN_WORD(ctx, 1, "BytePointer");

    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_74B ": Invalid file number %o", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_74B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Set the sequential read/write position to the given byte (first byte
     * is 0). Track it in the entry and seek the host file if present. */
    entry->current_position = byte_ptr;
    if (entry->host_file) {
        if (mon_file_host_seek(entry, byte_ptr) != 0) {
            mon_log(MON_LOG_WARN, MON_ID_74B ": Seek to byte %u failed on file %o",
                    byte_ptr, file_no);
            mon_set_error(ctx, MON_ERR_NO_SUCH_BLOCK);  /* 143B No such block */
            return MON_ERROR;
        }
    }

    mon_log(MON_LOG_DEBUG, MON_ID_74B ": File %o byte pointer set to %u", file_no, byte_ptr);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
