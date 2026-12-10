/*
 * MON 244B (164 decimal): GetDirEntry (GDIEN)
 *
 * Gets information about a directory. The directory entry is returned. Appendix C describes the file system in more detail.
 * 
 * - You may access directories on remote systems. The computers must be connected through a COSMOS network.
 *
 * Parameters:
 *   [I] DirectoryIndex (INTEGER2): input
 *   [O] DirEntry (INTEGER2[21]): output
 *   [O] Flag (INTEGER2): output
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2): the file layer's directory entry
 * (mon_file_directory_entry). The ND-500 entry stops by name (BUGS M105).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include <stdio.h>

MonResult mon_244B_GetDirEntry(MonContext* ctx) {
    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M105). It gave -1 before. */
    mon_request_halt(ctx, "GetDirEntry (244B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M105 */
    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): T the directory index, X the buffer; skip with the
 * flag in A and the 42-byte directory entry in the buffer, the code in A at P+1. Measured on lane 2
 * with nd-lang probe MONWE rows e and f (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md):
 * directory 0 gave PACK-ONE's entry with A 1.
 *
 * The entry is mon_file_directory_entry's, the same the COSMOS file server sends for a remote
 * GetDirEntry (the owner's decision 2026-12-09: name PACK-ONE', the table pointers 0, the free pages
 * from the host files). The flag is 1, what lane 2 gave for PACK-ONE (the manual: 1 or 5 spare-track
 * allocation, 3 none).
 *
 * Stop by name (BUGS M105): a directory index other than 0 (lane 2 gave an entry of zeros and A 1
 * for directory 1; which indexes give an error was not measured), and a root whose pages cannot be
 * counted or pass the 1 GB ceiling. */
#define GDIEN_FLAG_PACK_ONE 1u

MonResult mon_work_244B_GetDirEntry(MonContext* ctx, MonArgs_244B* a) {
    static char why[300];   /* mon_request_halt keeps the pointer */
    char reason[200];
    if (mon_file_directory_entry(a->DirectoryIndex, a->DirEntry, reason, sizeof reason) != 0) {
        snprintf(why, sizeof why, "GetDirEntry (244B) from the ND-100, directory %oB: %s", /* BUGS.md M105 */
                 (unsigned)a->DirectoryIndex, reason);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->DirEntry_len = MON_FILE_DIR_ENTRY_BYTES;
    a->Flag = GDIEN_FLAG_PACK_ONE;
    return MON_SUCCESS;
}
