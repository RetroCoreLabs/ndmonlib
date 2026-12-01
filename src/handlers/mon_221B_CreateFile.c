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
 *     067B Contiguous space not available (NoOfPages -1) and 075B No more pages
 *     available for this user (NoOfPages 7777777B): NOT done here, M23 open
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
#include <unistd.h>  /* unlink */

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

    /* Read filename string from descriptor [Length:4][Pointer:4]
     * High-level languages (FORTRAN/Pascal) pass string descriptors */
    char filename[65];
    mon_read_descriptor_string(ctx, 0, filename, 65);

    /* Optional parameters */
    uint32_t start_address = (ctx->arg_count > 1) ? mon_read_param_word(ctx, 1) : 0;
    uint32_t num_pages = (ctx->arg_count > 2) ? mon_read_param_word(ctx, 2) : 1;

    return create_file(ctx, filename, start_address, num_pages);
}

/* The ND-100 work part (the generated entry mon_nd100_70B: X the name ending in an apostrophe,
 * A D the start address, T the address of the page count; the skip return, the code in A at
 * P+1; nd-lang tests/moncall M221 on lane 2). With a page count of 0 the start address is not
 * looked at: A 47B D 155023B and A 0 D 5 both made the file and skipped (nd-lang probe MONPW on
 * lane 2; CC-COM-100 leaves A D so). A start address with a page count other than 0 puts the file
 * at that page of the pack: not measured, it stops by name. */
MonResult mon_work_221B_CreateFile(MonContext* ctx, MonArgs_221B* a) {
    char filename[65];
    mon_text_to_cstring(a->FileName, a->FileName_len, filename, (int)sizeof filename);
    if (a->StartAddress != 0u && a->NoOfPages != 0u) {
        mon_request_halt(ctx, "CreateFile (221B) from an ND-100 program with a start address "
                              "and a page count, both not 0, was not measured");
        return MON_ERROR;
    }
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

    /* Parse filename to check if it's a scratch file */
    char parsed_name[32] = {0};
    mon_parse_sintran_name(filename, NULL, 0, parsed_name, sizeof(parsed_name), NULL, 0);
    int is_scratch_file = (strncmp(parsed_name, "SCRATCH-", 8) == 0);

    /* Translate SINTRAN path to host path
     * mon_translate_path handles:
     * - SCRATCH-NNNNN files auto-routed to SCRATCH directory
     * - Parent directory auto-creation
     * - Extension from filename (NAME:EXT format)
     */
    /* The default type is DATA (the manual, page 125): 'M221-A' made M221-A:DATA under
     * SINTRAN III (nd-lang tests/moncall M221 case 01, golden M221.files; BUGS.md M23). */
    char host_path[256];
    if (mon_translate_path(filename, strchr(filename, ':') ? NULL : "DATA",
                           host_path, sizeof(host_path)) != 0) {
        /* Fallback to simple path construction */
        mon_build_host_path(filename, host_path, sizeof(host_path));
    }

    /* Check if file already exists */
    FILE* test_fp = fopen(host_path, "rb");
    if (test_fp) {
        fclose(test_fp);

        /* For scratch files, delete and recreate (they are temporary) */
        if (is_scratch_file) {
            mon_log(MON_LOG_DEBUG, MON_ID_221B ": Deleting existing scratch file '%s'", host_path);
            unlink(host_path);
        } else {
            mon_log(MON_LOG_WARN, MON_ID_221B ": File '%s' already exists", host_path);
            mon_set_error(ctx, MON_ERR_FILE_ALREADY_EXISTS);  /* 076B File already exists */
            return MON_ERROR;
        }
    }

    /* Create empty file */
    FILE* fp = fopen(host_path, "wb");
    if (!fp) {
        mon_log(MON_LOG_WARN, MON_ID_221B ": Failed to create file '%s'", host_path);
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);  /* 141B Transfer error */
        return MON_ERROR;
    }

    /* The new file holds 0 bytes, indexed or contiguous: under SINTRAN III the contiguous
     * file of 4 pages (nd-lang tests/moncall M221 case 03) came off the pack with 0 bytes,
     * as CREATE-FILE's do (MC41). It was filled with NoOfPages * 2048 bytes here before
     * (BUGS.md M23). The pages a contiguous file reserves are not kept: a host file has no
     * pages (open in M23, with the page-count errors 067B and 075B). */
    fclose(fp);

    mon_log(MON_LOG_DEBUG, MON_ID_221B ": OUT: Created file '%s' (%o pages)",
            host_path, num_pages);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
