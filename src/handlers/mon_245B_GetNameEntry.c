/*
 * MON 245B (165 decimal): GetNameEntry (GNAEN)
 *
 * Gets information about devices, e.g. disks and floppy disks. The monitor call returns the name entry of a
 * device. You specify the name index (GetDirNameIndex, 243B, gives it).
 *
 * Parameters:
 *   [I] NameIndex (INTEGER): the name index of the device
 *   [O] NameTableEntry (ARRAY): 28 bytes: device name (16), capacity in pages (4), sector size (2), flags (2),
 *       transfer routine address (2), semaphore LDN (2)
 *
 * SINTRAN III (L07 carve, NDInsight mon-analysis/245B-GetNameEntry): GNAEN 107114B (006-S3FS) sets the name flag
 * and joins the body shared with GDIEN (244B) and WDIEN (311B); on the name path it calls GNAMA 030235B; a
 * range failure loads 174B (107226B).
 *
 * ND-100 form (mon_nd100_245B, generated from the calling.nd100 block of 245B_GetNameEntry.yaml), measured on
 * lane 2 (nd-lang probes MB9B, MB9C, MB9D, SYSTEM on terminal 1, docs/measurements/monb9-2026-12-14.md
 * section 3): T the name index, X the 14-word buffer; A D T X as loaded after the call, nothing printed.
 *   - 1B to 23B: skip, 14 words of 0 (no device at that index on lane 2; 23B: nd-lang probe MB9E, test-system
 *     round 28).
 *   - 24B to 37B, 40B, 77B, 100B, 177B, 400B, 1000B, 4000B, 40000B, 60000B, 70000B: P+1, A 174B, the buffer not
 *     written.
 *   - 0 and 100000B: skip with lane 2's disc entry DISC-75MB-1. Built for a main directory the host puts on
 *     DISC-75MB-1 unit 0 (sintranx: the root's PACK.json, BUGS M153); another drive stops by name. INST-BASY-I05
 *     calls it.
 *   - 10000B, 20000B, 77776B, 77777B, 177777B: skip with words that are not a name entry (77777B and 177777B
 *     the same words). What SINTRAN reads there was not found: stops by name (BUGS M153).
 *   - every index not listed: not measured, stops by name.
 *
 * ND-500: not measured; stopped by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_host_files.h"
#include <stdio.h>
#include <string.h>

/* The ND-500 entry. No ND-500 form was measured: stop by name, never a made-up answer. */
MonResult mon_245B_GetNameEntry(MonContext* ctx) {
    mon_request_halt(ctx, "GetNameEntry (245B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

/* Name indexes that gave 174B at P+1 on lane 2 above the last empty entry (MB9C, MB9D). */
static const uint16_t gnaen_past_table[] = { 024u, 030u, 034u, 036u, 037u, 040u, 077u, 0100u, 0177u, 0400u,
                                             01000u, 04000u, 040000u, 060000u, 070000u };

/* The ND-100 work part: T the name index, X the buffer; skip with the entry, P+1 with 174B. */
MonResult mon_work_245B_GetNameEntry(MonContext* ctx, MonArgs_245B* a) {
    static char why[320]; /* mon_request_halt keeps the pointer */
    const uint16_t index = (uint16_t)a->NameIndex;
    if (index >= 1u && index <= 023u)
    {
        /* A device the host has given this name index (243B's A: FLOPPY-DISC-1 1 when a floppy was entered first,
         * MONFK). Lane 2's zeros below were measured with only the main pack entered; an entered device's entry
         * was not measured, so stop by name rather than answer "no device" (BUGS M209). */
        const int listed = mon_hf_dir_count();
        for (int i = 0; i < listed; i++) {
            MonDirectoryInfo d;
            if (mon_hf_dir_entry(i, &d) == 0 && !d.is_main && d.has_name_index && d.name_index == (int)index) {
                /* The device-name entry as the lane-2 system holds it (mon_sintran_device): words 0 to 15B, the
                 * buffer's words 14 and 15 not written (MON lane high probe MHNE, name index 1 with FLOPPY-DISC-1
                 * entered: the skip, A D T X as loaded). A device with no measured entry stops by name. */
                const MonSintranDevice* dev = mon_sintran_device(d.device);
                if (dev) {
                    for (int w = 0; w < 14; w++) {
                        a->NameTableEntry[2 * w] = (uint8_t)(dev->entry[w] >> 8);
                        a->NameTableEntry[2 * w + 1] = (uint8_t)(dev->entry[w] & 0377u);
                    }
                    a->NameTableEntry_len = sizeof a->NameTableEntry;
                    return MON_SUCCESS;
                }
                snprintf(why, sizeof why,
                         "GetNameEntry (245B) name index %oB, device %s (entered as %s): the name entry of an "
                         "entered device was not measured on SINTRAN III", /* BUGS M209 */
                         (unsigned)index, d.device, d.name);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
        }
        if (listed < 0) {
            mon_request_halt(ctx, "GetNameEntry (245B): the host gives no list of entered directories"); /* M209 */
            return MON_ERROR;
        }
        /* MB9B, MB9C, MB9D, MB9E: skip, 14 words of 0 */
        memset(a->NameTableEntry, 0, sizeof a->NameTableEntry);
        a->NameTableEntry_len = sizeof a->NameTableEntry;
        return MON_SUCCESS;
    }
    for (size_t k = 0; k < sizeof gnaen_past_table / sizeof gnaen_past_table[0]; k++) {
        if (index == gnaen_past_table[k]) {
            mon_set_error(ctx, 0174); /* ILLEGAL PARAMETER, the buffer not written */
            return MON_ERROR;
        }
    }
    /* Index 0 and 100000B: the main directory's drive. The host names it (directory 0 of the host's directory
     * entry: sintranx takes it from the root's SINTRANX/settings/PACK.json, the owner's decision 2026-12-19, BUGS
     * M153). Only lane 2's own drive was measured: DISC-75MB-1 unit 0 gave its entry (MB9B), the same words for
     * both indexes. Another drive or unit, or a host that names none (the built-in), stops by name. */
    if (index == 0u || index == 0100000u) {
        MonDirectoryInfo main_dir;
        memset(&main_dir, 0, sizeof main_dir);
        const int found = mon_hf_dir_entry(0, &main_dir);
        if (found == 0 && strcmp(main_dir.device, "DISC-75MB-1") == 0 && main_dir.unit == 0 &&
            (main_dir.size_pages == 0u || main_dir.size_pages > MON_DIRECTORY_MAX_PAGES))
        {
            snprintf(why, sizeof why,
                     "GetNameEntry (245B) name index %oB: no size, or one larger than SINTRAN can "
                     "hold, is set for the main directory",
                     (unsigned)index); /* BUGS M174 */
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (found == 0 && strcmp(main_dir.device, "DISC-75MB-1") == 0 && main_dir.unit == 0)
        {
            /* name DISC-75MB-1' (16 bytes), capacity (words 8 and 9, a double word: lane 2 gave 0 and 110121B =
             * 36945 pages, the OUT OF of its DIRECTORY-STATISTICS), sector size 1000B, flags 2001B, transfer
             * routine 030346B, semaphore LDN 515B: lane 2's words as read. The capacity is the size the host sets
             * for the main directory, the same number DIRECTORY-STATISTICS prints (the owner's decision 2026-12-21,
             * BUGS M174); 36945 gives lane 2's words. */
            uint16_t lane2[14] = {042111, 051503, 026467,  032515, 041055, 030447, 0,
                                  0,      0,      0110121, 01000,  02001,  030346, 0515};
            lane2[8] = (uint16_t)(main_dir.size_pages >> 16);
            lane2[9] = (uint16_t)(main_dir.size_pages & 0177777u);
            for (int w = 0; w < 14; w++) {
                a->NameTableEntry[2 * w] = (uint8_t)(lane2[w] >> 8);
                a->NameTableEntry[2 * w + 1] = (uint8_t)(lane2[w] & 0377u);
            }
            a->NameTableEntry_len = sizeof a->NameTableEntry;
            return MON_SUCCESS;
        }
        snprintf(why, sizeof why, "GetNameEntry (245B) name index %oB: the entry of the main pack's drive %s unit "
                 "%d was not measured on SINTRAN III (only DISC-75MB-1 unit 0)", (unsigned)index,
                 main_dir.device[0] ? main_dir.device : "(none named)", main_dir.unit);
    } else {
        snprintf(why, sizeof why, "GetNameEntry (245B) name index %oB was not measured on SINTRAN III",
                 (unsigned)index);
    }
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
