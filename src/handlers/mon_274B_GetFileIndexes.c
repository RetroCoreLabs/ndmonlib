/*
 * MON 274B (188 decimal): GetFileIndexes (FOBJN)
 *
 * Gets the directory index, the user index, and the object index of a file. These are indexes in the file system. See the SINTRAN III System Supervisor {ND-830003} for more details.
 *
 * - The file need not be open.
 *
 * Parameters:
 *   [I] FileName (STRING): input
 *   [I] FileType (STRING): input
 *   [O] DirIndex (INTEGER2): output
 *   [O] UserIndex (INTEGER2): output
 *   [O] ObjectIndex (INTEGER2): output
 *   [O] NextObjectIndex (INTEGER2): output
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2); the ND-500 entry stops by name (BUGS M105).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>

MonResult mon_274B_GetFileIndexes(MonContext* ctx) {
    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M105). It gave -1 before. */
    mon_request_halt(ctx, "GetFileIndexes (274B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M105 */
    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML): X the file name ended by an apostrophe; skip with A the
 * object index, D the object index of the next version, T the directory index in the left byte and
 * the user index in the right; the code in A at P+1, D T X as loaded. Measured on lane 2 with
 * nd-lang probe MONWE rows g to i (docs/measurements/nd100-calling-forms-batch4-2026-12-09.md):
 * FMAC-1408D:PROG of SYSTEM A 13B D 13B T 0; ZZNOFIL:DATA 056B; FMAC-1408 with no type 056B (there
 * is no FMAC-1408:SYMB; the manual says the type is not used on the ND-100). The file is looked up
 * as the other file calls do (mon_file_indexes_of_name); the host keeps one version of a file, so
 * the next version is the file itself, as SINTRAN gave for FMAC-1408D:PROG. */
MonResult mon_work_274B_GetFileIndexes(MonContext* ctx, MonArgs_274B* a) {
    static char why[1200];   /* mon_request_halt keeps the pointer */
    char name[65];
    size_t n = 0;
    int ended = 0;
    for (uint32_t i = 0; i < a->FileName_len; i++) {
        const unsigned c = a->FileName[i];
        if (c == 047u) { ended = 1; break; }
        if (c > 0177u || n + 1u >= sizeof name) break;
        name[n++] = (char)c;
    }
    if (!ended) {
        mon_request_halt(ctx, "GetFileIndexes (274B) from the ND-100: a name with no apostrophe in 64 bytes, "
                              "or a byte with bit 7 set, was not measured"); /* BUGS.md M105 */
        return MON_ERROR;
    }
    name[n] = '\0';
    unsigned di = 0, ui = 0, oi = 0;
    const int r = mon_file_indexes_of_name(name, &di, &ui, &oi, why, sizeof why);
    if (r == MON_FILE_DELETE_STOP) {
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_set_error(ctx, r);   /* 056B: MONWE rows h and i */
        return MON_ERROR;
    }
    if (di > 0377u || ui > 0377u || oi > 0177777u) {
        snprintf(why, sizeof why, "GetFileIndexes (274B) from the ND-100: indexes %u %u %u do not fit the "
                 "registers; not measured", di, ui, oi); /* BUGS.md M105 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->ObjectIndex = oi;
    a->NextObjectIndex = oi;
    a->DirUserIndex = (di << 8) | ui;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
