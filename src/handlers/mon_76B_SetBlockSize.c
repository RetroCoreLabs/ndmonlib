/*
 * MON 76B [SETBS/SetBlockSize]
 *
 * Sets the block size of an opened file. Monitor calls which read randomly
 * from, or write randomly to a file, operate on blocks. See ReadFromFile
 * and WriteToFile.
 *
 * - The standard block size is 512 bytes. This block size is set when the
 *   file is opened.
 * - The block size is reset when the file is closed.
 * - Factors of 2048 bytes are the most efficient block sizes.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): File number (64-127 for mass storage)
 *   [I] BlockSize (LONGINT): Block size in bytes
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

/* Maximum reasonable block size */
/* The largest size taken, 2 x 177777B = 131070 bytes. From an ND-100 program 177776B and 177777B
 * words were taken (nd-lang tests/moncall M76 ND-100 cases 04 and 18), the most the ND-100 form
 * can give. From a PLANC-500 program on the ND-5000 (M76 cases 10 to 17, twice on two boots,
 * 2026-12-01): 65536, 100000 and 131070 bytes were taken; 131072, 1048576 and 2147483646 gave
 * 174B Illegal parameter, as did the odd 65535 and 131071. Between 131070 and 131072 there is
 * no even size, so the limit is measured on both sides. */
#define MAX_BLOCK_SIZE (2u * 0177777u)

/* The ND-500 entry the registry calls: the generated fetch (two CALLG arguments; fewer is 157B),
 * the work below, the generated return. The ND-100 entry (T the file number, A the size in
 * words, which the fetch gives here in bytes; the skip return on success, the code in A at P+1)
 * is mon_nd100_76B. Both come from the calling: block of 76B_SetBlockSize.yaml. */
MonResult mon_76B_SetBlockSize(MonContext* ctx) {
    return mon_nd500_76B(ctx);
}

/* The work part, the same for both CPUs. BlockSize is in bytes. */
MonResult mon_work_76B_SetBlockSize(MonContext* ctx, MonArgs_76B* a) {
    uint32_t file_no = a->FileNumber;
    uint32_t block_size = a->BlockSize;

    mon_log(MON_LOG_DEBUG, MON_ID_76B ": IN: FileNumber=%o, BlockSize=%o bytes",
            file_no, block_size);

    /* SINTRAN III, from a PLANC-500 program on the ND-5000, twice on two boots (nd-lang
     * tests/moncall M76, BUGS.md M18): -1 gave 127B File number out of range; 777B and
     * 101B (no file open) 132B No file opened with this number. Other numbers outside the
     * file range were not measured: they get 132B (inference from 777B). */
    if (file_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }
    /* Below 100B (nd-lang probe MF117 on lane 2, from an ND-100 program, 2026-12-22): 73B and 1, logical devices of
     * the lane-2 system (mon_logical_device_defined), gave 133B Not mass storage file; 0, no device, 132B. The same
     * split as 327B gives (MONWA, G32C). From the ND-500 below 100B was not measured; it takes the same SINTRAN
     * worker (SBSIZ, 006-S3FS 103752B), so it answers the same (inference). */
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_76B ": File number %o is no file", file_no);
        mon_set_error(ctx, file_no < 0100u && mon_logical_device_defined(file_no)
                               ? MON_ERR_NOT_MASS_STORAGE /* 133B Not mass storage file */
                               : MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Look up file in open file table */
    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_76B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* The size, measured on the scratch file 100B (M76 cases 01 to 05): 0 gave the normal
     * return (so did 0 BLOCKSIZE in nd-lang tests/oracle/filelib/H03, BUGS.md M16); 1 (odd)
     * and -2 gave 174B Illegal parameter; 512 and 2048 the normal return. What size 0
     * leaves in force was not measured: the size is left as it was (inference; BUGS.md
     * M18). From an ND-100 program, where the size is in words, 1 and 177776B were taken
     * (M76 ND-100 cases 03, 04): 2 and 377774B bytes here. */
    if (block_size == 0) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if ((block_size & 1u) != 0 || block_size > MAX_BLOCK_SIZE) {
        mon_log(MON_LOG_WARN, MON_ID_76B ": Invalid block size %o (must be 1-%o)",
                block_size, MAX_BLOCK_SIZE);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Set block size */
    entry->block_size = block_size;

    mon_log(MON_LOG_DEBUG, MON_ID_76B ": OUT: File %o block size set to %o", file_no, block_size);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
