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
 * AUTO-GENERATED STUB - Implementation required
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"

/* The work part of the ND-100 entry (calling.nd100 of 75B_GetStartByte.yaml: T the file, the
 * pointer in A and D on the skip return). As SINTRAN III answered nd-lang probe MONPS on lane 2:
 * the scratch file 100B gave 0 at the program's start; a file the pointer of the next byte
 * (5 after 5 bytes written, 1 after one byte read); a file not open 132B. The ND-500 entry below
 * is still not implemented. */
MonResult mon_work_75B_GetStartByte(MonContext* ctx, MonArgs_75B* a) {
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNumber);
    if (!entry) return MON_ERROR;
    a->BytePointer = entry->current_position;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_75B_GetStartByte(MonContext* ctx) {
    /* Only the ND-100 form is measured (nd-lang probe MONPS, mon_work_75B_GetStartByte); the
     * ND-500 form was not, so an ND-500 program stops here by name. */
    MON_LOG_IN_WORD(ctx, 0, "FileNumber");
    mon_request_halt(ctx, "GetStartByte (75B) from an ND-500 program was not measured");
    return MON_ERROR;
}
