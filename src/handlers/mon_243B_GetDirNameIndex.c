/*
 * MON 243B (163 decimal): GetDirNameIndex (FDINA)
 *
 * Gets directory index and name index. The name index identifies the device description of the
 * disk. You have to specify the directory name.
 *
 * Parameters:
 *   [I] DirName (STRING): input
 *   [O] DirIndex (INTEGER): output
 *   [O] NameIndex (INTEGER): output
 *
 * ND-100 form (mon_nd100_243B, generated from the calling.nd100 block of 243B_GetDirNameIndex.yaml):
 * X the word address of the directory name, ending with an apostrophe; the skip return with the
 * name index in A and the directory index in T, D and X as loaded; P+1 with the error in A, D T X
 * as loaded. Measured on lane 2 (nd-lang probe MONFH, as SYSTEM; nd-lang
 * docs/measurements/moncall-256b-nd100-2026-12-09.md section 5). The ND-500 entry stops by name:
 * no ND-500 form was measured.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"
#include "mon_host_files.h"
#include <stdio.h>
#include <ctype.h>
#include <string.h>

/* The ND-500 entry. No ND-500 form was measured: stop by name, never a made-up answer. */
MonResult mon_243B_GetDirNameIndex(MonContext* ctx) {
    mon_request_halt(ctx, "GetDirNameIndex (243B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

/* The work part. The root holds one directory, PACK-ONE, directory index 0
 * (mon_file_directory_entry, mon_file_table.h), whose name index was 0 on lane 2. The name is
 * matched with the carved comparator COMPS (mon_sintran_comps): on lane 2 PACK-ONE, PACK,
 * pack-one, an empty text, P-O, PACK- and P-ONE gave name index 0 and directory index 0; NODIR,
 * PACK-ONE:, PACK-ONE-X and ND-10624A (INSTALL-GAMES-NO's call) gave 026B DIRECTORY NOT ENTERED
 * (probes MONFH a to f, MONFI a to e). A name with no apostrophe in 17 bytes (16 characters and the
 * apostrophe were taken, MONFJ) was not measured and stops by name. */
MonResult mon_work_243B_GetDirNameIndex(MonContext* ctx, MonArgs_243B* a) {
    char name[18];
    size_t n = 0;
    int ended = 0;
    for (uint32_t i = 0; i < a->DirName_len && i < sizeof a->DirName; i++) {
        const unsigned c = a->DirName[i];
        if (c == 047u) { ended = 1; break; }
        if (n >= 17u)
            break;
        name[n++] = (char)toupper((int)(c & 0177u));
    }
    name[n] = 0;
    if (!ended) {
        mon_request_halt(ctx, "GetDirNameIndex (243B): a directory name with no apostrophe in 17 "
                              "bytes (not measured)");
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, "MON 243B GetDirNameIndex: IN: DirName='%s'", name);
    /* The entered directories, whole name or short, as GDIRI looks them up (mon_directory_find). With the floppy
     * 210518C03-SW-01D entered on FLOPPY-DISC-1 unit 0 (nd-lang probe MONFJ, lane 2 as SYSTEM, 2026-12-23):
     * 210518C03-SW-01D, 210518C03-SW (UE-INSTALL-C's call) and 210518C gave the skip with A 1 and T 050B, the
     * directory index LIST-DIRECTORIES-ENTERED printed (DIR INDEX 40); PACK-ONE A 0, T 0; QQNONE 026B. So T is the
     * directory index and A the name index. The name index of FLOPPY-DISC-1 unit 0 was 1 and of the main directory 0.
     * nd-lang probe MONFK (lane 2, 2026-12-24; floppy unit 1, floppy unit 0, SCSI ID 1 refused, SCSI ID 0 entered in
     * that order): both floppy units gave A 1 (T 050B and 051B), SCSI-PACK on DISC-SCSI-1 A 2 with T 2. MONFK2 (DISC-SCSI-1
     * entered first, then the floppy): SCSI-PACK A 1 T 1, the floppy A 2 T 050B. So A is a number per device name in
     * the order the names were first entered, kept by the host (MonDirectoryInfo.name_index). A short name that fits
     * two directories (027B in GDIRI) was not measured at 243B and stops by name. */
    MonDirectoryInfo d;
    const int found = mon_directory_find(name, &d);
    if (found == 026)
    {
        /* The names the host lists, so a run log shows why the name fitted none (application lane, UE-INSTALL-C01
         * on sintranx, 2026-12-23: it aborted with "Floppy directory not found" straight after this call). */
        const int listed = mon_hf_dir_count();
        mon_log(MON_LOG_DEBUG,
                "MON 243B GetDirNameIndex: OUT: P+1 026B, '%s' fits none of %d entered directories",
                name, listed);
        for (int i = 0; i < listed; i++)
        {
            MonDirectoryInfo e;
            if (mon_hf_dir_entry(i, &e) == 0)
                mon_log(MON_LOG_DEBUG,
                        "MON 243B GetDirNameIndex:   entered %d: '%s' index %u %s unit %d", i,
                        e.name, (unsigned)e.index, e.device, e.unit);
        }
        mon_set_error(ctx, 026); /* DIRECTORY NOT ENTERED */
        return MON_ERROR;
    }
    if (found != 0)
    {
        mon_request_halt(
            ctx, found == 027
                     ? "GetDirNameIndex (243B): a short name that fits two entered directories "
                       "(not measured)"
                     : "GetDirNameIndex (243B): the host gives no list of entered directories");
        return MON_ERROR;
    }
    /* A is SINTRAN's number for the directory's device name, which the host keeps with its entered directories
     * (MonDirectoryInfo.name_index: the order the device names were first entered, lane 2 probes MONFK and MONFK2).
     * The main directory's is 0 (MONFH a, MONFJ c). */
    uint32_t name_index;
    if (d.is_main)
    {
        name_index = 0;
    }
    else if (d.has_name_index && d.name_index >= 0)
    {
        name_index = (uint32_t)d.name_index;
    }
    else
    {
        char why[192];
        snprintf(why, sizeof why,
                 "GetDirNameIndex (243B): the host gives no name index for %s on %s unit %d",
                 d.name, d.device, d.unit);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->NameIndex = name_index;
    a->DirIndex = (uint32_t)d.index;
    mon_log(MON_LOG_DEBUG,
            "MON 243B GetDirNameIndex: OUT: skip, '%s' is '%s', A (name index) %o, T (directory "
            "index) %oB",
            name, d.name, (unsigned)name_index, (unsigned)d.index);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
