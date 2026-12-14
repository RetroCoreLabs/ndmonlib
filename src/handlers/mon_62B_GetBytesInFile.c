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
#include "mon_calling_gen.h"
#include <stdio.h>

/* The ND-500 entry the registry calls: the generated fetch (two CALLG arguments; fewer is 157B),
 * the work below, the generated return (NoOfBytes written on success). The ND-100 entry (T the
 * file number; the skip return with the size as a double word in A and D, the code in A at P+1:
 * nd-lang tests/moncall M62) is mon_nd100_62B. Both come from the calling: block of
 * 62B_GETBYTESINFILE.yaml. */
MonResult mon_62B_GetBytesInFile(MonContext* ctx) {
    return mon_nd500_62B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_62B_GetBytesInFile(MonContext* ctx, MonArgs_62B* a) {
    uint32_t file_no = a->FileNumber;

    mon_log(MON_LOG_DEBUG, MON_ID_62B ": IN: FileNumber=%o", file_no);

    /* SINTRAN III, from a PLANC-500 program on the ND-5000 and from an ND-100 program, twice
     * on two boots (nd-lang tests/moncall M62, BUGS.md M18): -1 gave 127B File number out of
     * range; 1 (the own terminal) 133B Not mass storage file; 0, 777B and 101B (no file
     * open) 132B No file opened with this number. Other numbers were not measured: they get
     * 132B (inference from 0 and 777B). */
    OpenFileEntry* entry = mon_file_for_transfer(ctx, file_no);
    if (!entry) {
        mon_log(MON_LOG_WARN, MON_ID_62B ": File %o: error %o", file_no, ctx->error_code);
        return MON_ERROR;
    }

    /* Get file size from object entry */
    uint32_t bytes_in_file = entry->object_entry.bytes_in_file;

    /* After 73B the size is the pointer 73B set plus one (and later writes past it), not the
     * length of the host file: SINTRAN III VSX/500 L, scratch file 100B, a word written at byte
     * 62B (the host file 64B bytes), then 73B 0 62B, then 74B 0 63B: 62B gave 0 63B before any
     * close (nd-lang probe MONQB on lane 2). 62B reads the open file's max byte pointer, which
     * 73B sets; CC-100-A ends its scratch file this way and CC-COM-100 then reads it with 62B.
     * Without 73B the host length is given, as before (not measured against SINTRAN for the
     * write calls that do not go through mon_file_note_write, such as 10B). */
    /* A 120B write at the byte pointer sets the count the same way (nd-lang probe FLG,
     * mon_work_120B_WriteToFile). The rule is the file layer's mon_file_bytes_in_file. */
    if (entry->host_file && mon_file_bytes_in_file(entry, &bytes_in_file) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }

    mon_log(MON_LOG_DEBUG, MON_ID_62B ": OUT: File %o has %o bytes", file_no, bytes_in_file);

    /* The ND-500 return writes it to the second argument, the ND-100 one puts it in A and D */
    a->NoOfBytes = bytes_in_file;

    mon_set_success(ctx);
    return MON_SUCCESS;
}
