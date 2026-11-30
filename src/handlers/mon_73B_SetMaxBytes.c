/*
 * MON 73B [SMAX/SetMaxBytes]
 *
 * Sets the value of the maximum byte pointer in an opened file (i.e. the
 * number of bytes minus 1). The specified number of bytes are stored when
 * the file is closed. Error code 3 is returned if you later try to read
 * beyond this size.
 *
 * - The file must be opened for write.
 * - This monitor call is only relevant for sequential access.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): File number (64-127 for mass storage)
 *   [I] MaxBytePointer (INTEGER4): Maximum byte pointer value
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
#include "mon_calling_gen.h"
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

/* The ND-500 entry the registry calls: the generated fetch (two CALLG arguments; fewer is 157B),
 * the work below, the generated return. The ND-100 entry (T the file, A and D the last byte
 * pointer as a double word; the skip return, the code in A at P+1: nd-lang probe MONPG) is
 * mon_nd100_73B. Both come from the calling: block of 73B_SetMaxBytes.yaml. */
MonResult mon_73B_SetMaxBytes(MonContext* ctx) {
    return mon_nd500_73B(ctx);
}

/* The work part, the same for both CPUs. The size is the pointer plus one, as SINTRAN III gave
 * it back through 62B after a close (MONPG: 206B -> 207B bytes, 0 -> 1, 2000B -> 2001B). */
MonResult mon_work_73B_SetMaxBytes(MonContext* ctx, MonArgs_73B* a) {
    uint32_t file_no = a->FileNumber;
    uint32_t max_byte_ptr = a->MaxBytePointer;

    mon_log(MON_LOG_DEBUG, MON_ID_73B ": IN: FileNumber=%o, MaxBytePointer=%o",
            file_no, max_byte_ptr);

    /* Validate file number is in mass storage range */
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_73B ": Invalid file number %o (must be %o-%o)", file_no, 64, 127);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* Look up file in open file table */
    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_73B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Check access mode allows writing */
    if (entry->access_mode == ACCESS_SEQ_READ || entry->access_mode == ACCESS_RAND_READ) {
        mon_log(MON_LOG_WARN, MON_ID_73B ": File %o not open for write", file_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Set max bytes (pointer + 1 = number of bytes).
     * Per the carved L07 SMAX: this only RECORDS the logical max-byte length; the
     * physical file length is applied at CLOSE, not now. Immediately ftruncate-ing
     * here shortens a scratch file under the program's feet and makes a later
     * read-back deliver a truncated image. So just record the logical length; do
     * NOT touch the host file. (CLOSE/43B applies it.) */
    /* MaxBytePointer == 0xFFFFFFFF is the SINTRAN "unlimited / do not limit"
     * sentinel. new_size = ptr + 1 would overflow to 0 here, and CLOSE would
     * then truncate the file to zero bytes (silently destroying a just-written
     * object). Treat the sentinel as "no logical max": leave the file's actual
     * length alone and do NOT arm the CLOSE-time truncation. */
    if (max_byte_ptr == 0xFFFFFFFFu) {
        mon_log(MON_LOG_DEBUG, MON_ID_73B ": File %o max=unlimited (0xFFFFFFFF) - no truncation", file_no);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    uint32_t new_size = max_byte_ptr + 1;
    entry->object_entry.bytes_in_file = new_size;
    entry->max_bytes_set = true;  /* CLOSE applies this logical length to the host file */

    mon_log(MON_LOG_DEBUG, MON_ID_73B ": OUT: File %o max bytes set to %o", file_no, new_size);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
