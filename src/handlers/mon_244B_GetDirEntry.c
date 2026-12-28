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
 * An entered directory other than the main one: entered_directory below (BUGS M207).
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

/* The answer for an entered directory other than the main one: skip, A and 21 words. Lane 2 measured it for floppies
 * on FLOPPY-DISC-1 (APPGB at 050B and 051B; MON lane low's boot 4; boots 308 and 584; boot 248 the skip and A 3), and
 * the L07 code says where each word comes from (new-planc docs/measurements/244b-colde-trace-2026-12-26.md; the ND-500
 * lane's live reads, nd500-registers-2026-12-23.md sections 27 to 30):
 *   - A: GDIEN asks GNFLA 050323B for word 13B of the device-name entry; 3 when its bits 10 (002000B) and 6 (000100B)
 *     are both 0, else 1 (FLOPPY-DISC-1 020401B: 3).
 *   - word 0: 100000B when bit 13 (single user) of that word is set, else 0: COLDE leaves A 0 after GDIRT
 *     (133013B-133017B) and BSET ONE 150 DA at 133023B sets bit 15 when bit 13 is 1 (244b-colde-trace section 3.4).
 *   - word 1: word 16B of the device-name entry with the unit in the top four bits (001145B, 011145B for unit 1).
 *   - word 2: the high byte as measured for the device (044B; the low byte of B+2, built from a D whose source was not
 *     followed, section 3.4), the low byte the name index (GNFLA reads it back).
 *   - word 3: the directory index * 2 + 2500B (MPY and ADD at 133035B-133036B, the words at 133165B and 133166B).
 *   - word 4: the unit's word through word 17B of the device-name entry (117732B unit 0, 117735B unit 1).
 *   - words 5 to 20: the directory's record on the disc, bytes 2016 to 2047 of its first page, from the host.
 * Not measured, so stopped by name: no record from the host, a device name with no measured entry (DISC-SCSI-1,
 * FLOPPY-DISC-2 ...), a unit past the measured ones, and no name index. */
static MonResult entered_directory(MonContext* ctx, MonArgs_244B* a, const MonDirectoryInfo* d, char* why,
                                   size_t why_max) {
    const MonSintranDevice* dev = mon_sintran_device(d->device);
    const char* miss = NULL;
    if (!d->has_dir_record) miss = "the host gives no directory record for an entered directory";
    else if (!dev) miss = "the device-name entry of this device was not measured on SINTRAN III";
    else if (d->unit < 0 || (unsigned)d->unit >= dev->units) miss = "this unit was not measured on SINTRAN III";
    else if (!d->has_name_index || d->name_index < 0 || d->name_index > 0377) miss = "the host gives no name index";
    if (miss) {
        snprintf(why, why_max, "GetDirEntry (244B) from the ND-100, directory %oB (%s on %s unit %d): %s", /* M207 */
                 (unsigned)d->index, d->name, d->device, d->unit, miss);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    const uint16_t flags = dev->entry[013];
    uint16_t w[21];
    w[0] = (flags & 020000u) ? 0100000u : 0u;
    w[1] = (uint16_t)(dev->entry[016] | ((unsigned)d->unit << 12));
    w[2] = (uint16_t)(((unsigned)dev->dir_w2_high << 8) | (unsigned)d->name_index);
    w[3] = (uint16_t)((unsigned)d->index * 2u + 02500u);
    w[4] = dev->unit_word[d->unit];
    for (int k = 0; k < 16; k++) w[5 + k] = d->dir_record[k];
    for (int k = 0; k < 21; k++) {
        a->DirEntry[2 * k] = (uint8_t)(w[k] >> 8);
        a->DirEntry[2 * k + 1] = (uint8_t)(w[k] & 0377u);
    }
    a->DirEntry_len = MON_FILE_DIR_ENTRY_BYTES;
    a->Flag = ((flags & 002000u) == 0u && (flags & 000100u) == 0u) ? 3u : 1u;
    return MON_SUCCESS;
}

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
        /* A directory entered at this index (sintranx: a floppy at DIR INDEX 40 = 050B): the 21 words SINTRAN
         * gives (the owner's answer to Question 67, 2026-12-28; BUGS M207). */
        const int listed = mon_hf_dir_count();
        for (int i = 0; i < listed; i++) {
            MonDirectoryInfo d;
            if (mon_hf_dir_entry(i, &d) == 0 && !d.is_main && d.index == (int)index)
                return entered_directory(ctx, a, &d, why, sizeof why);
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
