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
 * AUTO-GENERATED STUB - Implementation required (ND-500). The ND-100 form is in the YAML (measured on lane 2);
 * its work part below stops by name: sintranx keeps no directory entry to give (BUGS M105).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include <stdio.h>

MonResult mon_244B_GetDirEntry(MonContext* ctx) {
    /* TODO: Implement GetDirEntry (GDIEN) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "DirectoryIndex");

    /* Implementation goes here */

    /* Set error - not yet implemented */
    mon_set_error(ctx, -1);

    return MON_ERROR;
}

/* The ND-100 form (calling.nd100 in the YAML): T the directory index, X the buffer; skip with the
 * flag in A (1 on the lane-2 pack: spare-track allocation) and the 42-byte directory entry in the
 * buffer, the code in A at P+1. Measured on lane 2 with nd-lang probe MONWE rows e and f
 * (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md): directory 0 gave PACK-ONE's entry,
 * directory 1 an entry of zeros, both with A 1. The directory entry describes a disk pack (its
 * name, its pages, where its bit file and user file lie); a sintranx root is a host folder and
 * keeps no such entry, so there is nothing measured to give: every case stops by name until the
 * owner decides where the entry comes from (BUGS M105). */
MonResult mon_work_244B_GetDirEntry(MonContext* ctx, MonArgs_244B* a) {
    static char why[200];   /* mon_request_halt keeps the pointer */
    snprintf(why, sizeof why, "GetDirEntry (244B) from the ND-100, directory %oB: no directory entry is kept "
             "for the SINTRAN root (measured on lane 2, BUGS M105)", (unsigned)a->DirectoryIndex);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
