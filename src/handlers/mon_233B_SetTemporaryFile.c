/*
 * MON 233B (155 decimal): SetTemporaryFile (STEFI)
 *
 * Defines a file to store information temporarily. The file can be read once. When it is closed, its
 * contents are deleted. The empty file will still exist.
 *
 * - GetObjectEntry and @FILE-STATISTICS shows whether a file is temporary or not.
 * - Files to be printed are commonly defined as temporary. Their contents exist until they have been printed.
 *
 * Parameters:
 *   [I] FileName (STRING): input
 *
 * Returns:
 *   ND-100: the skip return on success; P+1 with the error number in A (mon_nd100_233B, generated from the
 *   calling.nd100 block of 233B_SetTemporaryFile.yaml: X the word address of the name, left byte first,
 *   ending with an apostrophe).
 *
 * The work is the file layer's mon_file_set_temporary, the routine SET-TEMPORARY-FILE uses too: in
 * SINTRAN III both reach the same S3FS body (MCTAB[233B] = STEFI 106052B -> MSTMP 120236B, L07 carve,
 * NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/233B-SetTemporaryFile/README.md).
 * Measured on lane 2 from an ND-100 program: nd-lang probe MOYR, docs/measurements/
 * set-temporary-file-lane2-2026-12-13.md.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include <stdio.h>
#include <string.h>

/* The ND-500 entry: an ND-500 program was not measured. */
MonResult mon_233B_SetTemporaryFile(MonContext* ctx) {
    mon_request_halt(ctx, "SetTemporaryFile (233B) from an ND-500 program: not measured");
    return MON_ERROR;
}

/* The ND-100 work part: the name up to an apostrophe (047B), a 0 byte or its length, then
 * mon_file_set_temporary. */
MonResult mon_work_233B_SetTemporaryFile(MonContext* ctx, MonArgs_233B* a) {
    static char reason[240]; /* halt_reason is kept as a pointer */
    char filename[sizeof a->FileName + 1u];
    char why[300];
    uint32_t n = 0;
    while (n < a->FileName_len && n < sizeof a->FileName && a->FileName[n] != 047u && a->FileName[n] != 0u) {
        filename[n] = (char)a->FileName[n];
        n++;
    }
    filename[n] = '\0';
    mon_log(MON_LOG_DEBUG, MON_ID_233B ": IN: FileName='%s'", filename);
    if (mon_session()->rt_program != NULL) {
        mon_request_halt(ctx, "SetTemporaryFile (233B) from an RT program: not measured");
        return MON_ERROR;
    }
    if (filename[0] == '\0') {
        mon_request_halt(ctx, "SetTemporaryFile (233B) with an empty name: not measured");
        return MON_ERROR;
    }
    int r = mon_file_set_temporary(filename, why, sizeof why);
    if (r == MON_FILE_DELETE_STOP) {
        snprintf(reason, sizeof reason, "SetTemporaryFile (233B) '%.40s': %.140s", filename, why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r != 0) {
        mon_log(MON_LOG_WARN, MON_ID_233B ": '%s' -> error %o (octal)", filename, (unsigned)r);
        mon_set_error(ctx, (uint32_t)r);
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, MON_ID_233B ": OUT: '%s' is temporary", filename);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
