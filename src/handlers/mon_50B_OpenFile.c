/*
 * MON 50B [OPEN/OpenFile]
 *
 * Opens a file for access. You must open a file before reading or writing to it.
 * The access mode determines what operations are allowed.
 *
 * Parameters (from MASTER reference ND-860228.2 EN):
 *   [IO] FileNo (INTEGER): If 0 on input, returns the ND-500 open file number.
 *                          Otherwise specifies the file number to use.
 *   [I]  AccessCode (INTEGER): Access code specifying type of file access:
 *        0 = Sequential write
 *        1 = Sequential read
 *        2 = Random read or write
 *        3 = Random read only
 *        4 = Sequential read or write
 *        5 = Sequential write append
 *        6 = Random read or write common on contiguous files
 *        7 = Random read common on contiguous files
 *        8 = Random read or write on contiguous files (direct transfer for RT)
 *        9 = Random read, write append for WriteToFile
 *   [I]  FileName (STRING): File name string (up to 64 characters, 0x27 terminated)
 *   [I]  FileType (STRING): Default file type string (up to 4 characters, 0x27 terminated)
 *
 * Returns:
 *   File number in W1 register on success
 *   K flag set on error, error code in W1:
 *     46 = File not found
 *     52 = Invalid parameter
 *     55 = No free file slots
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <string.h>

MonResult mon_50B_OpenFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 4) {
        mon_log(MON_LOG_WARN, MON_ID_50B ": Missing parameters (need 4, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Parameter order per MASTER reference (ND-860228.2 EN):
     * [0] FileNo (IO) - If 0, returns allocated file number; otherwise use specified
     * [1] AccessCode (I)
     * [2] FileName (STRING)
     * [3] FileType (STRING)
     */

    /* Read FileNo input - if 0, allocate new; otherwise use specified */
    int32_t file_no_input = (int32_t)mon_read_param_word(ctx, 0);

    /* Read access code */
    uint32_t access_code = mon_read_param_word(ctx, 1);

    /* Read filename string from memory (up to 64 chars per MASTER reference)
     * High-level languages (FORTRAN/Pascal) pass string descriptors [Length:4][Pointer:4] */
    char filename[65];
    mon_read_descriptor_string(ctx, 2, filename, 65);

    /* Read file type string (up to 4 chars) */
    char filetype[5];
    mon_read_descriptor_string(ctx, 3, filetype, 5);

    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "AccessCode");

    mon_log(MON_LOG_DEBUG, MON_ID_50B ": IN: FileNo=%d, AccessCode=%o, FileName='%s', FileType='%s'",
            file_no_input, access_code, filename, filetype);

    /* The access code as SINTRAN III answered an ND-500 program (BUGS.md M23):
     *   - a negative code is 104B before the name is looked at: -1 on a file that does not
     *     exist (nd-lang tests/tutorial ch19/T1902, OPEN with access 'Q', which PLANC-LIB
     *     passes as -1) and on a file open for write (nd-lang tests/moncall M50 case 07);
     *   - 0 to 9 are the manual's codes;
     *   - 10 passed that check (M50 case 10 opened a new file, case 06 gave 105B on a file
     *     open for write), and 11 on a file that does not exist gave 056B (case 11), so 11
     *     is taken to pass it too (inference). Both opened a file that is there (nd-lang
     *     tests/oracle/filelib/H02); the cases not measured come back as -100 and the
     *     program stops by name below; a transfer through such a file stops by name too;
     *   - above 11 was not measured: the program stops by name. */
    if ((int32_t)access_code < 0) {
        mon_set_error(ctx, MON_ERR_NO_SUCH_ACCESS_CODE);  /* 104B No such access code */
        return MON_ERROR;
    }
    if (access_code > 11u) {
        mon_request_halt(ctx, "OpenFile (50B): an access code above 11 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    int file_number = mon_file_open_ex(filename, filetype, (uint8_t)access_code, file_no_input);

    if (file_number < 0) {
        /* Only show filetype if filename doesn't already have extension */
        if (strchr(filename, ':') || filetype[0] == '\0') {
            mon_log(MON_LOG_WARN, MON_ID_50B ": Failed to open '%s' (error %d)",
                    filename, file_number);
        } else {
            mon_log(MON_LOG_WARN, MON_ID_50B ": Failed to open '%s' (type='%s', error %d)",
                    filename, filetype, file_number);
        }

        /* Map internal error codes to SINTRAN error codes.
         *
         * EVERY code mon_file_open_ex can return must appear here. Anything
         * that falls through to the default is reported to the guest as 056B
         * "No such file name", which is a lie about what happened and sends
         * whoever is debugging it looking for a missing file. That is exactly
         * what happened with -62: a quoted create over an existing file is
         * detected correctly in mon_file_table.c (returns -62 "file already
         * exists"), but with no case for it here the guest saw 056B, and
         * CONVERT-DOMAIN's failure to create its destination read as a
         * name-resolution problem instead of the destination simply being
         * there already. -47 had the same defect.
         *
         * Note the return codes are NOT uniformly negated SINTRAN codes:
         * -46/-47/-62 happen to be, but -52/-54/-55 are internal numbers that
         * map to unrelated SINTRAN values. Do not "simplify" this to a
         * negation. */
        switch (file_number) {
            case -46: mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME); break;     /* 056B No such file name */
            case -47: mon_set_error(ctx, MON_ERR_AMBIGUOUS_FILE_NAME); break;   /* 057B Ambiguous file name */
            case -52: mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); break;     /* 174B Illegal parameter */
            case -54: mon_set_error(ctx, MON_ERR_FILE_ALREADY_OPEN); break;     /* 105B File already open */
            case -55: mon_set_error(ctx, MON_ERR_TOO_MANY_MASS_STORAGE); break; /* 121B Attempt to open too many mass storage files */
            case -62: mon_set_error(ctx, MON_ERR_FILE_ALREADY_EXISTS); break;   /* 076B File already exists */
            case -100:                                                          /* access code 11 with a quoted name or on a file open for write (BUGS.md M23) */
                mon_request_halt(ctx, "OpenFile (50B): access code 11 on a new name in quotes or on a file open for write was not measured on SINTRAN III");
                return MON_ERROR;
            case -78: mon_set_error(ctx, MON_ERR_OPEN_FOR_WRITE_BY_YOU); break; /* 116B File already opened for write by you (BUGS.md M23) */
            default:
                mon_log(MON_LOG_WARN, MON_ID_50B
                        ": unmapped open error %d - reporting 056B, which is probably wrong."
                        " Add a case for it.", file_number);
                mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME);  /* 056B No such file name */
        }
        return MON_ERROR;
    }

    /* Only show filetype if filename doesn't already have extension */
    if (strchr(filename, ':') || filetype[0] == '\0') {
        mon_log(MON_LOG_INFO, MON_ID_50B ": OUT: Opened '%s' as file %o (access=%o)",
                filename, file_number, access_code);
    } else {
        mon_log(MON_LOG_INFO, MON_ID_50B ": OUT: Opened '%s:%s' as file %o (access=%o)",
                filename, filetype, file_number, access_code);
    }

    /* Return file number in W1 (I1) register */
    if (ctx->set_error_code) {
        ctx->set_error_code(ctx->cpu, (uint32_t)file_number);
    }

    /* Also write to FileNo output parameter if provided */
    mon_write_param_word(ctx, 0, (uint32_t)file_number);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
