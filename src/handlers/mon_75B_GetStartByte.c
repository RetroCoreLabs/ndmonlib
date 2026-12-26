/*
 * MON 75B (61 decimal): GetStartByte (REABT)
 *
 * Gets the number of the next byte to access in a file. The bytes in a file are numbered from 0.
 * 
 * - The file must be opened for sequential access.
 * - You cannot use this monitor call for peripheral files.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): input
 *   [O] BytePointer (INTEGER4): output
 *
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"

/* The work part of the ND-100 entry (calling.nd100 of 75B_GetStartByte.yaml: T the file, the
 * pointer in A and D on the skip return). As SINTRAN III answered nd-lang probe MONPS on lane 2:
 * the scratch file 100B gave 0 at the program's start; a file the pointer of the next byte
 * (5 after 5 bytes written, 1 after one byte read); a file not open 132B. The ND-500 entry is
 * below (probe G144W). */
MonResult mon_work_75B_GetStartByte(MonContext* ctx, MonArgs_75B* a) {
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNumber);
    if (!entry) return MON_ERROR;
    a->BytePointer = entry->current_position;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_75B_GetStartByte(MonContext* ctx) {
    /* The ND-500 form, as SINTRAN III VSX/500 L answered nd-lang probe G144W on lane 2
     * (MONITOR_CALL(75B, fno, bp), bp an INTEGER4): 0 just after 50B OpenFile, the byte after the
     * last 144B write or read (6, 12; 2048 after 2048 bytes; 64 after a read of 64 from 0), the
     * value of a 74B before it. A closed file took the error return (case 17; the code was not
     * printed). The file-number checks are those of the ND-100 form (mon_file_for_transfer,
     * measured there; for the ND-500 an inference). */
    if (ctx->arg_count < 2) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B */
        return MON_ERROR;
    }
    MON_LOG_IN_WORD(ctx, 0, "FileNumber");
    OpenFileEntry* entry = mon_file_for_transfer(ctx, (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0))); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
    if (!entry) return MON_ERROR;
    mon_write_param_word(ctx, 1, entry->current_position);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
