/*
 * MON 232B (154 decimal): RenameFile (MRNFI)
 *
 * Gives a file a new name or a new type. See also @RENAME-FILE.
 *
 * Parameters:
 *   [I] OldFileName (STRING): the file's name
 *   [I] NewFileName (STRING): the new name with its type, e.g. ADDRESS-LIST:TEXT
 *
 * ND-100 form (mon_nd100_232B, generated from the calling.nd100 block of 232B_RenameFile.yaml): X the
 * word address of the old name, A that of the new one, each left byte first and ending with an
 * apostrophe (manual ND-860228.2 EN page 413, the MAC example). The skip return when done, A D T X as
 * loaded; P+1 with the error number in A, D T X as loaded.
 *
 * Measured on lane 2, SINTRAN III VSX/500 L, as SYSTEM (nd-lang probe MONRN,
 * docs/measurements/moncall-232b-nd100-2026-12-14.md): a closed file renamed (R2A:DATA to R2B:DATA)
 * and its type changed (R2E:DATA to R2E:SYMB); 056B NO SUCH FILE NAME when the old file is not there;
 * 105B FILE ALREADY OPEN for a file the program holds open, which keeps its name.
 *
 * Carve: NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/232B-RenameFile/ -
 * the worker MRNFI 106060B (006-S3FS) shares the body of MDLFI (54B DeleteFile) and goes to MRENF
 * 117352B (mode 1). The step from the GOTAB stub F1723 066172B to MRNFI is not carved.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "ndmon/mon_command_line.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The ND-500 entry: the ND-500 form (two descriptors, CALLG RenameFile, 2, ...) was not measured. */
MonResult mon_232B_RenameFile(MonContext* ctx) {
    mon_request_halt(ctx, "RenameFile (232B) from an ND-500 program is not built (only the ND-100 form)");
    return MON_ERROR;
}

/* The text of one parameter up to an apostrophe (047B), a 0 byte or its length. */
static void take_text(const uint8_t* text, uint32_t len, size_t max, char* out) {
    uint32_t n = 0;
    while (n < len && n < max && text[n] != 047u && text[n] != 0u) {
        out[n] = (char)text[n];
        n++;
    }
    out[n] = '\0';
}

/* The work part: both names, then the one rename routine of RENAME-FILE (mon_command_rename_file). Only
 * the answers lane 2 gave from an ND-100 program are given back: done, 056B, 070B, 073B and 105B, and from nd-lang
 * probe MRN32 (lane B, 2026-12-22, as SYSTEM, each case on its own file, no file renamed or made in any of them):
 * 076B for a new name a file has, 021B for a new name with a user part, a '_' or a version, 044B for a new name of
 * 18 characters, 057B for an empty old name, and the skip return with nothing renamed for an empty new name (the
 * routine's answer at the @ prompt too: RENAME-FILE ZZZ:DATA printed nothing). The other answers of the rename
 * routine were not measured for 232B and stop by name (ndmonlib BUGS.md M137). */
MonResult mon_work_232B_RenameFile(MonContext* ctx, MonArgs_232B* a) {
    static char reason[260]; /* halt_reason is kept as a pointer */
    char old_name[sizeof a->OldFileName + 1u];
    char new_name[sizeof a->NewFileName + 1u];
    char why[160] = "";
    bool name_refused = false;
    int r;
    take_text(a->OldFileName, a->OldFileName_len, sizeof a->OldFileName, old_name);
    take_text(a->NewFileName, a->NewFileName_len, sizeof a->NewFileName, new_name);
    mon_log(MON_LOG_DEBUG, MON_ID_232B ": IN: OldFileName='%s' NewFileName='%s'", old_name, new_name);

    r = mon_command_rename_file(old_name, new_name, &name_refused, why, sizeof why);
    if (r == 0) {
        mon_log(MON_LOG_DEBUG, MON_ID_232B ": OUT: '%s' renamed '%s'", old_name, new_name);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (r == MON_FILE_DELETE_STOP) {
        snprintf(reason, sizeof reason, "RenameFile (232B) '%.40s' to '%.40s': %.150s", old_name, new_name, why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    /* 070B: SYSTEM renaming (UTILITY)R7A:DATA got NOT DIRECTORY ACCESS at P+1, nothing printed, D T X as loaded,
     * the file kept (nd-lang probe MB7C, lane 2, docs/measurements/monb7-2026-12-14.md section 3) */
    /* 073B: SYSTEM renaming (ND-OPERATIONS)SSY-SYSF-A04:DATA, not there, with ND-OPERATIONS at 0 pages out of 0:
     * N 000073 000022 000033, X as loaded (nd-lang probe MB73 case 01, lane 2 at 48 bits,
     * docs/measurements/test-system-layout-2026-12-13.md round 40). SINTRAN: RNFIL (117354B) looks the name up
     * through GFILI and SEPOB, which asks GDEFD (055263B, 006-S3FS) for the user's default directory; GDEFD gives
     * SAA 73 at 055372B when no directory holds the user with pages (mon_file_table.c find_existing). */
    /* MRN32 cases 1 to 6: 076B, 021B (three forms), 044B and 057B, P+1, D T X as loaded */
    const bool measured_refusal =
        name_refused ? (r == MON_ERR_ILLEGAL_CHARACTER || r == MON_ERR_TOO_LONG_PARAMETER)
                     : (r == MON_ERR_FILE_ALREADY_EXISTS || r == MON_ERR_AMBIGUOUS_FILE_NAME);
    if (measured_refusal ||
        (!name_refused && (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_FILE_ALREADY_OPEN ||
                           r == MON_ERR_NOT_DIRECTORY_ACCESS || r == MON_ERR_NO_SPACE_DEFAULT_DIR)))
    {
        mon_log(MON_LOG_WARN, MON_ID_232B ": '%s' -> error %o (octal)", old_name, (unsigned)r);
        mon_set_error(ctx, (uint32_t)r);
        return MON_ERROR;
    }
    snprintf(reason, sizeof reason, "RenameFile (232B) '%.40s' to '%.40s': the answer %oB (%s) was not measured "
             "for 232B", old_name, new_name, (unsigned)r, name_refused ? "the new name refused" : "the rename");
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}
