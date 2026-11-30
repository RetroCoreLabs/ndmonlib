/*
 * MON 62B [RMAX/GetBytesInFile]
 *
 * Gets the number of bytes in a file. Only the bytes containing data are counted.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): File number (64-127 for mass storage)
 *   [O] NoOfBytes (INTEGER4): Number of bytes in file (returned in W1)
 *
 * Returns:
 *   K flag set on error, error code in W1:
 *     52 = Invalid parameter
 *     53 = File not open
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>

MonResult mon_62B_GetBytesInFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_62B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read file number */
    uint32_t file_no = mon_read_param_word(ctx, 0);

    MON_LOG_IN_WORD(ctx, 0, "FileNumber");

    mon_log(MON_LOG_DEBUG, MON_ID_62B ": IN: FileNumber=%o", file_no);

    /* SINTRAN III, from a PLANC-500 program on the ND-5000 and from an ND-100 program, twice
     * on two boots (nd-lang tests/moncall M62, BUGS.md M18): -1 gave 127B File number out of
     * range; 1 (the own terminal) 133B Not mass storage file; 0, 777B and 101B (no file
     * open) 132B No file opened with this number. Other numbers were not measured: they get
     * 132B (inference from 0 and 777B). */
    if (file_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }
    if (file_no == 1u) {
        mon_set_error(ctx, MON_ERR_NOT_MASS_STORAGE);   /* 133B Not mass storage file */
        return MON_ERROR;
    }
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_62B ": File number %o is no file", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);      /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Look up file in open file table */
    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_62B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Get file size from object entry */
    uint32_t bytes_in_file = entry->object_entry.bytes_in_file;

    /* If we have a host file, get actual size */
    if (entry->host_file) {
        long current_pos = ftell(entry->host_file);
        if (fseek(entry->host_file, 0, SEEK_END) == 0) {
            bytes_in_file = (uint32_t)ftell(entry->host_file);
            fseek(entry->host_file, current_pos, SEEK_SET);
        }
    }

    mon_log(MON_LOG_DEBUG, MON_ID_62B ": OUT: File %o has %o bytes", file_no, bytes_in_file);

    /* Write bytes to output parameter (arg[1]) */
    if (ctx->arg_count >= 2) {
        mon_write_param_word(ctx, 1, bytes_in_file);
        MON_LOG_OUT_WORD(ctx, 1, "NoOfBytes");
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
