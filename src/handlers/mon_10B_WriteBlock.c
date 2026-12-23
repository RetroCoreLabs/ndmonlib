/*
 * MON 10B (8 decimal): WriteBlock (WPAGE)
 *
 * Writes randomly to a file. You write one block at a time. The file must be opened for random write access.
 * 
 * - The standard block size is 512 bytes. You can change this with SetBlockSize. The first block is number 0.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER2): input
 *   [I] BlockNumber (INTEGER2): input
 *   [I] Buffer (ARRAY): input
 *   [O] ErrCode (INTEGER2): output
 *
 * AUTO-GENERATED STUB - Implementation required
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdlib.h>

/* The ND-500 entry the registry calls. No ND-500 form was measured (the YAML has
 * calling.nd500.available: false), so the program is stopped by name; the handler gave
 * error -1 before, a number SINTRAN III never gives. */
MonResult mon_10B_WriteBlock(MonContext* ctx) {
    mon_request_halt(ctx, "WriteBlock (10B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

/* The work part, the ND-100 entry mon_nd100_10B (T the file, A the block, X the area; the
 * skip return on success, the code in A at P+1: nd-lang probe MONPF). One block is the size
 * 76B set, in bytes (512 when 76B was not called). */
MonResult mon_work_10B_WriteBlock(MonContext* ctx, MonArgs_10B* a) {
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNumber);
    if (!entry) return MON_ERROR;
    MON_FILE_ACCESS_UNMEASURED(ctx, entry, "WriteBlock (10B)");
    if (entry->block_size == 0) {   /* after 76B 0: only a 117B read was measured (M18C, BUGS.md M18) */
        mon_request_halt(ctx, "WriteBlock (10B) with block size 0 in force (after 76B 0) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    const uint32_t n = entry->block_size;
    uint8_t* buf = (uint8_t*)malloc(n);
    if (!buf) {
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);   /* 131B No more buffer space */
        return MON_ERROR;
    }
    mon_area_get(&a->Buffer, buf, n);
    const int e = mon_file_write_block(entry, a->BlockNumber, buf, n);
    free(buf);
    if (e != 0) {
        mon_log(MON_LOG_DEBUG, MON_ID_10B ": file %o block %o: error %o", a->FileNumber, a->BlockNumber, (unsigned)e);
        mon_set_error(ctx, e);
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, MON_ID_10B ": file %o block %o, %u bytes", a->FileNumber, a->BlockNumber, n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
