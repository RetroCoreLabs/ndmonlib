/*
 * MON 221B [CRALF/CreateFile]
 *
 * Creates a file. The file may be indexed, contiguous, or allocated.
 * Most files are indexed. The size of indexed files expands automatically
 * when written to.
 *
 * - You need directory access to the user who owns the file.
 * - An indexed file not yet written to may be converted to a contiguous file.
 *
 * Parameters:
 *   [I] FileName (STRING): File name (including optional type after dot)
 *   [I] StartAddress (INTEGER): Start address (for contiguous files)
 *   [I] NoOfPages (INTEGER): Initial size in pages (1 page = 2048 bytes)
 *
 * Returns:
 *   K flag set on error, error code in W1. Measured under SINTRAN III (nd-lang
 *   tests/moncall M221, BUGS.md M23):
 *     076B File already exists (the same name again)
 *     021B Illegal character in parameter (a name in quotes)
 *     067B Contiguous space not available (NoOfPages negative, or no room on the pack)
 *     075B No more pages available for this user (used + NoOfPages over the quota)
 *   The order and the quota from the carved MCRFI/CUSED code (mon_file_create_pages).
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_path.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <string.h>

static MonResult create_file(MonContext* ctx, const char* filename, uint32_t start_address,
                             uint32_t num_pages);

MonResult mon_221B_CreateFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_221B ": Missing parameters (need at least 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* 1 or 2 arguments: what SINTRAN III takes for a start address or page count left out was never measured (every
     * lane-2 case of nd-lang tests/moncall M221 passed all 3); the 0 and 1 filled in here before were not from SINTRAN.
     * BUGS M12. */
    if (ctx->arg_count < 3) {
        mon_request_halt(ctx, "CreateFile (221B) from an ND-500 program with fewer than 3 arguments: not measured");
        return MON_ERROR;
    }

    /* Read filename string from descriptor [Length:4][Pointer:4]
     * High-level languages (FORTRAN/Pascal) pass string descriptors */
    char filename[65];
    mon_read_descriptor_string(ctx, 0, filename, 65);

    uint32_t start_address = mon_read_param_word(ctx, 1);
    uint32_t num_pages = mon_read_param_word(ctx, 2);

    return create_file(ctx, filename, start_address, num_pages);
}

/* The ND-100 work part (the generated entry mon_nd100_70B: X the name ending in an apostrophe,
 * A D the start address, T the address of the page count; the skip return, the code in A at
 * P+1; nd-lang tests/moncall M221 on lane 2). With a page count of 0 the start address is not
 * looked at: A 47B D 155023B and A 0 D 5 both made the file and skipped (nd-lang probe MONPW on
 * lane 2; CC-COM-100 leaves A D so). A start address with a page count other than 0 is refused
 * in create_file (BUGS.md M118). */
MonResult mon_work_221B_CreateFile(MonContext* ctx, MonArgs_221B* a) {
    char filename[65];
    mon_text_to_cstring(a->FileName, a->FileName_len, filename, (int)sizeof filename);
    return create_file(ctx, filename, a->StartAddress, a->NoOfPages);
}

/* The work both entries share: the file made with 0 bytes, or the error. */
static MonResult create_file(MonContext* ctx, const char* filename, uint32_t start_address,
                             uint32_t num_pages) {
    mon_log(MON_LOG_DEBUG, MON_ID_221B ": IN: FileName='%s', StartAddr=%o, NoOfPages=%o",
            filename, start_address, num_pages);

    /* Validate filename */
    if (filename[0] == '\0') {
        mon_log(MON_LOG_WARN, MON_ID_221B ": Empty filename");
        mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME);  /* 056B No such file name */
        return MON_ERROR;
    }

    /* A name in quotes is refused with 021B Illegal character in parameter, as the
     * CREATE-FILE command refuses it (mon_command.c): measured by nd-lang tests/moncall
     * M221 case 07, '"M221-F"', under SINTRAN III VSX/500 L on nd100x, ND-500 and ND-100,
     * twice on two boots (BUGS.md M23). Only the quote is measured; other characters
     * are not checked here. */
    if (filename[0] == '"') {
        mon_log(MON_LOG_WARN, MON_ID_221B ": quoted name '%s' -> 021B", filename);
        mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER);  /* 021B Illegal character in parameter */
        return MON_ERROR;
    }

    /* A start page with a page count, both not 0, places the file at that page of the pack:
     * SINTRAN III answered 072B SPACE ALREADY ALLOCATED for pages in use, 100B OUTSIDE DEVICE
     * LIMITS for start 177777B 177777B, and made the file at free pages (nd-lang probe MONRJ on
     * lane 2, docs/measurements/moncall-244b-260b-221b-nd100-2026-12-11.md). A SINTRAN root that
     * is a PC folder has no pack and no page map, so the call is refused by name, on the ND-500
     * and the ND-100 alike (owner's decision 2026-12-11; BUGS.md M118). Serving it from a
     * mounted ND disc image is not built: ndmonlib does not read NDFS images. */
    if (start_address != 0u && num_pages != 0u) {
        mon_request_halt(ctx, "CreateFile (221B) with a start page and a page count: placing a file "
                              "at a chosen page needs an ND disc image, and this SINTRAN root is a PC folder");
        return MON_ERROR;
    }

    /* Parse filename to check if it's a scratch file */
    char parsed_name[32] = {0};
    mon_parse_sintran_name(filename, NULL, 0, parsed_name, sizeof(parsed_name), NULL, 0);
    int is_scratch_file = (strncmp(parsed_name, "SCRATCH-", 8) == 0);

    /* Translate SINTRAN path to host path
     * mon_translate_path handles:
     * - a SCRATCH-NNNNN name in the current user's folder, like any name (boot 714, BUGS M257)
     * - Parent directory auto-creation
     * - Extension from filename (NAME:EXT format)
     */
    /* The default type is DATA (the manual, page 125): 'M221-A' made M221-A:DATA under
     * SINTRAN III (nd-lang tests/moncall M221 case 01, golden M221.files; BUGS.md M23). */
    char host_path[256];
    if (mon_translate_path(filename, strchr(filename, ':') ? NULL : "DATA",
                           host_path, sizeof(host_path)) != 0) {
        /* The name itself is never taken as a host path: it could name USERS.JSON. */
        mon_request_halt(ctx, "CreateFile (221B): a file name with / or \\, a user of dots only, or a name whose host path does not fit; what SINTRAN III answers was not measured");
        return MON_ERROR;
    }

    /* The new file holds 0 bytes, indexed or contiguous: under SINTRAN III the contiguous
     * file of 4 pages (nd-lang tests/moncall M221 case 03) came off the pack with 0 bytes,
     * as CREATE-FILE's do (MC41). It was filled with NoOfPages * 2048 bytes here before
     * (BUGS.md M23). The page count is checked and charged to the owner in SINTRAN's order
     * by the file layer (mon_file_create_pages: 076B, then 067B for a negative count, 075B
     * over the quota, 067B when there is no room). */
    char why[1200];
    int made = mon_file_create_pages(host_path, is_scratch_file != 0, num_pages, why, sizeof why);
    if (made == MON_FILE_CREATE_EXISTS) {
        mon_log(MON_LOG_WARN, MON_ID_221B ": File '%s' already exists", host_path);
        mon_set_error(ctx, MON_ERR_FILE_ALREADY_EXISTS);  /* 076B File already exists */
        return MON_ERROR;
    }
    if (made == MON_ERR_NO_CONTIGUOUS_SPACE || made == MON_ERR_NO_MORE_PAGES) {
        mon_log(MON_LOG_WARN, MON_ID_221B ": '%s' with %o pages -> %o", host_path, num_pages,
                (unsigned)made);
        mon_set_error(ctx, made);  /* 067B or 075B */
        return MON_ERROR;
    }
    if (made != 0) {
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    mon_log(MON_LOG_DEBUG, MON_ID_221B ": OUT: Created file '%s' (%o pages)",
            host_path, num_pages);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
