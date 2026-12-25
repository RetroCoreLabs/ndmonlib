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
 * read (BUGS M219). Not measured, so stopped by name: a number that is no open file, -1 and -2, and the ND-500 form.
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
    const OpenFileEntry* e = mon_file_table_get((int)(int16_t)a->FileNumber);
    if (e == NULL || !e->in_use) {
        mon_request_halt(ctx, "BackupClose (252B) with a number that is no open file: not measured");
        return MON_ERROR;
    }
    /* The same close as 43B of one open file (segment write-back, the scratch-file rule), so it is not copied here. */
    MonArgs_43B close_args;
    close_args.FileNumber = a->FileNumber;
    mon_log(MON_LOG_DEBUG, "252B: closing file %o, flag %o", (unsigned)a->FileNumber, (unsigned)a->Flag);
    return mon_work_43B_CloseFile(ctx, &close_args);
}
