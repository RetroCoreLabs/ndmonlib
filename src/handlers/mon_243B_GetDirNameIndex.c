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
 * (probes MONFH a to f, MONFI a to e). A name with no apostrophe in 16 bytes was not measured and
 * stops by name. */
MonResult mon_work_243B_GetDirNameIndex(MonContext* ctx, MonArgs_243B* a) {
    char name[17];
    size_t n = 0;
    int ended = 0;
    for (uint32_t i = 0; i < a->DirName_len && i < sizeof a->DirName; i++) {
        const unsigned c = a->DirName[i];
        if (c == 047u) { ended = 1; break; }
        if (n >= 16u) break;
        name[n++] = (char)toupper((int)(c & 0177u));
    }
    name[n] = 0;
    if (!ended) {
        mon_request_halt(ctx, "GetDirNameIndex (243B): a directory name with no apostrophe in 16 bytes (not measured)");
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, "MON 243B GetDirNameIndex: IN: DirName='%s'", name);
    if (mon_sintran_comps(name, "PACK-ONE") != 0) {
        a->NameIndex = 0;
        a->DirIndex = 0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    mon_set_error(ctx, 026);   /* DIRECTORY NOT ENTERED */
    return MON_ERROR;
}
