/*
 * MON 252B [BCLOS/BackupClose]
 *
 * Closes a file. The manual: the version number and the last date accessed are unchanged, and the pages of temporary
 * and spooling files are not affected. ndmonlib's close (mon_file_close) writes no date and no version, so the close
 * here is 43B's close of one open file.
 *
 * ND-100 form, measured on lane 2 (nd-lang probes CPDLA, MON lane low's boot 3, cases 10 and 11, and M252C, boot 35,
 * case 04; SINTRAN III VSX/500 L on nd100x, base8, SYSTEM): T a file open for write, A the flag (0 and 1 both): skip,
 * A and T as loaded, the file closed (LIST-OPEN-FILES no longer shows it). After 252B and after 43B the object entry
 * differed only in its last word (043133B against 043135B); what that word is, and so what 252B leaves out, is not
 * read (BUGS M219). A number that is no file number, -1 and -2 are 43B's answers too (M252F, boot 139: below).
 * Not measured, so stopped by name: a file number that is not open, and the ND-500 form.
 */
#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"

/* The ND-500 entry: no ND-500 form was measured. Stop by name, never a made-up answer. */
MonResult mon_252B_BackupClose(MonContext* ctx) {
    mon_request_halt(ctx, "BackupClose (252B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

MonResult mon_work_252B_BackupClose(MonContext* ctx, MonArgs_252B* a) {
    /* T is the ND-100's 16-bit word; widened with its sign, as 43B reads its number. */
    const int32_t n = (int32_t)(int16_t)a->FileNumber;
    const OpenFileEntry* e = mon_file_table_get((int)n);
    /* Measured with probe M252F (MON lane low's boot 139, 2026-12-25, as SYSTEM, each checked after with 62B): 377B (no
     * file number: the skip, nothing closed), -1 (the skip, every file closed but 100B, the scratch file) and -2 (the
     * skip, every file closed), 43B's answers for the same numbers. A file number (100B-177B) that is not open was
     * not measured for 252B: a stop by name. */
    if ((e == NULL || !e->in_use) && n != -1 && n != -2 && mon_file_table_is_valid_file_number((int)n)) {
        mon_request_halt(ctx, "BackupClose (252B) with a file number that is not open: not measured");
        return MON_ERROR;
    }
    /* The same close as 43B (segment write-back, the scratch-file rule), so it is not copied here. */
    MonArgs_43B close_args;
    close_args.FileNumber = (uint32_t)n;
    mon_log(MON_LOG_DEBUG, "252B: closing file %o, flag %o", (unsigned)a->FileNumber, (unsigned)a->Flag);
    return mon_work_43B_CloseFile(ctx, &close_args);
}
