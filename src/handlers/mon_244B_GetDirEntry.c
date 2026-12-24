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
#include "mon_host_files.h"
#include <stdio.h>
#include <string.h>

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
 * Other directory indexes, measured on lane 2 with nd-lang probes MONRH and MONRI
 * (docs/measurements/moncall-244b-260b-221b-nd100-2026-12-11.md): 1 to 55B skip with A 1 and an
 * entry of 25B words of 0 (no directory entered there: the host has one directory, index 0);
 * 56B to 77777B come back at P+1 with 174B ILLEGAL PARAMETER; an index with bit 15 set at P+1 with
 * 021B ILLEGAL CHARACTER IN PARAMETER. At P+1 the buffer is not written. 55B is the last index of
 * the lane-2 SINTRAN's directory table.
 *
 * Stop by name (BUGS M105): a root whose pages cannot be counted or pass the 1 GB ceiling. */
#define GDIEN_FLAG_PACK_ONE 1u
#define GDIEN_LAST_INDEX 055u   /* lane 2: 55B skipped, 56B gave 174B (MONRI) */

MonResult mon_work_244B_GetDirEntry(MonContext* ctx, MonArgs_244B* a) {
    static char why[300];   /* mon_request_halt keeps the pointer */
    char reason[200];
    const uint16_t index = (uint16_t)a->DirectoryIndex;
    if (index & 0100000u) {          /* MONRH 177776B, MONRI 100000B 140000B 177775B */
        mon_set_error(ctx, 021);
        return MON_ERROR;
    }
    if (index > GDIEN_LAST_INDEX) {  /* MONRH 77B to 1000B, MONRI 56B to 76B */
        mon_set_error(ctx, 0174);
        return MON_ERROR;
    }
    if (index != 0u) {
        /* A directory entered at this index (sintranx: a floppy at DIR INDEX 40 = 050B). Lane 2 (application lane,
         * probe APPGB, ~/app-keep/gdir, 2026-12-24) gave the skip with A 3 and the directory's own record: words 5 to
         * 20 are the bytes 2016 to 2047 of the floppy's first page (the name, the object, user and bit file pointers,
         * the unreserved pages; compared with both floppy images), words 0 to 4 are written by SINTRAN when it enters
         * the directory (filler on the disc). The host gives no such record (MonDirectoryInfo has none), so stop by
         * name rather than answer "nothing entered" (BUGS M207). */
        const int listed = mon_hf_dir_count();
        for (int i = 0; i < listed; i++) {
            MonDirectoryInfo d;
            if (mon_hf_dir_entry(i, &d) == 0 && !d.is_main && d.index == (int)index) {
                snprintf(why, sizeof why,
                         "GetDirEntry (244B) from the ND-100, directory %oB (%s on %s unit %d): the host gives "
                         "no directory record for an entered directory", /* BUGS.md M207 */
                         (unsigned)index, d.name, d.device, d.unit);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
        }
        if (listed < 0) {
            mon_request_halt(ctx, "GetDirEntry (244B) from the ND-100: the host gives no list of entered "
                                  "directories"); /* BUGS.md M207 */
            return MON_ERROR;
        }
        /* MONRH 1 to 40B, MONRI 41B to 55B, APPGB 051B and 052B: no directory entered */
        memset(a->DirEntry, 0, MON_FILE_DIR_ENTRY_BYTES);
        a->DirEntry_len = MON_FILE_DIR_ENTRY_BYTES;
        a->Flag = GDIEN_FLAG_PACK_ONE;
        return MON_SUCCESS;
    }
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
