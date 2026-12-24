/*
 * MON 236B (158 decimal): SetPermanentOpen (SPERD)
 *
 * Sets a file permanently open: CloseFile (43B) with -1 and the program's end leave it open; 43B with its own number
 * or -2 closes it (manual ND-860228.2 EN).
 *
 * What SINTRAN III does (L07 carve, NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/
 * 236B-SetPermanentOpen): SETPO 072465B checks the file number, walks the open-file table for its entry, tests bit 14
 * of entry word 7 and sets bit 15 of that word (072575B-072577B), the permanent mark. Nothing is opened. FCLOS's
 * per-file step FCL1 (070003B-070011B, 006-S3FS) passes over an entry with bit 15 set when the close argument is -1.
 *
 * Measured on lane 2 from an ND-100 program (probes MHPOA and MHPOB, BUGS M215; the calling: block of
 * 236B_SetPermanentOpen.yaml): an open file (101B): skip, A D T X as loaded, twice; 43B -1 and the program's end left
 * it open, while a file not marked was closed. 77B (no file) and 1 (the terminal): skip, nothing done. The carve's
 * error paths (132B, 133B) were not reached by those numbers; every other number stops by name, and so does the
 * ND-500 form (not measured).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"

MonResult mon_236B_SetPermanentOpen(MonContext* ctx) {
    mon_request_halt(ctx, "SetPermanentOpen (236B) from an ND-500 program: not measured"); /* BUGS M215 */
    return MON_ERROR;
}

/* The work part (ND-100 form). */
MonResult mon_work_236B_SetPermanentOpen(MonContext* ctx, MonArgs_236B* a) {
    const int n = (int)(uint16_t)a->FileNumber;
    if (mon_file_table_set_permanent(n) == 0) {
        mon_set_success(ctx);   /* probe MHPOA cases b and c: skip, A D T X as loaded */
        return MON_SUCCESS;
    }
    if (n == 1 || n == 077) {
        mon_set_success(ctx);   /* MHPOA case e (the terminal) and case d (no file): skip, nothing done */
        return MON_SUCCESS;
    }
    char why[120];
    snprintf(why, sizeof why, "SetPermanentOpen (236B) of %oB, no open file of the program: not measured",
             (unsigned)n); /* BUGS M215 */
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
