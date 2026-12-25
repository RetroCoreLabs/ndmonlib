/*
 * MON 77B (63 decimal): SetStartBlock (SETBL)
 *
 * Sets the next block to be read or written in an opened file. You may access the first bytes in the block with the monitor calls to read and write bytes.
 * 
 * - The standard block size is 512 bytes. This block size is set when the file is opened. You can change this with SetBlockSize.
 * - The first block of a file is number 0.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): input
 *   [I] BlockNumber (INTEGER): input
 *
 */

#include "mon.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "mon_errors.h"

/* The work part of the ND-100 entry (calling.nd100 of 77B_SetStartBlock.yaml: T the file, A the block, the skip
 * on success). As SINTRAN III answered probe M77A on lane 2 (boot 11b, 2026-12-25), the call is SetStartByte with
 * the block times the file's block size (the L07 carve, NDInsight L-VSX-500 mon-analysis/77B-SetStartBlock: SETBC
 * 103735B): blocks 0, 1 and 2 of a file opened with access 1 put the next byte at 0, 512 and 1024 (the default
 * block of 512 bytes). Not built, stopped by name: a block past the end of the file's bytes (access 1 gave 022B for
 * 177777B, access 2 and 3 the skip: the file's space on the disc decides, which is not known here, as for 74B), and
 * a file number below 100B other than 1 (lane 2 gave 133B for 77B, one point). */
MonResult mon_work_77B_SetStartBlock(MonContext* ctx, MonArgs_77B* a) {
    if (a->FileNumber != 1u && a->FileNumber < 0100u) {
        mon_request_halt(ctx, "SetStartBlock (77B) from an ND-100 program on a file number below 100B other "
                              "than 1: SINTRAN III's answer is known only for file number 77B");
        return MON_ERROR;
    }
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNumber);
    if (!entry) return MON_ERROR;
    uint32_t size = 0;
    if (mon_file_size(entry, &size) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    const uint64_t pointer = (uint64_t)a->BlockNumber * (uint64_t)entry->block_size;
    if (pointer > size) {
        mon_request_halt(ctx, "SetStartBlock (77B) from an ND-100 program past the end of the file: SINTRAN III "
                              "gave 022B or the skip by the open's access and the file's space on the disc, which "
                              "is not known here");
        return MON_ERROR;
    }
    entry->current_position = (uint32_t)pointer;
    if (entry->host_file && mon_file_host_seek(entry, (uint32_t)pointer) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_77B_SetStartBlock(MonContext* ctx) {
    /* The ND-500 form (calling.nd500 available: false in 77B_SetStartBlock.yaml): stopped by name, never a made-up
     * answer. Registered in progress, so mon_dispatch comes here instead of its own not-implemented stop. */
    mon_request_halt(ctx, "SetStartBlock (77B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
