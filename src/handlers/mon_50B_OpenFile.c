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
#include "mon_terminal_input.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_path.h"
#include "mon_calling_gen.h"
#include "mon_terminal_state.h"
#include <stdbool.h>
#include <string.h>

/* The ND-500 entry the registry calls: the generated fetch (four CALLG arguments; fewer is
 * 157B), the work below, the generated return (FileNo written back and in W1 on success). The
 * ND-100 entry (X the name, A the default type, T the access code; the number in A on the skip
 * return, an error code in A at P+1; an access code outside 0..9 is 104B before the name) is
 * mon_nd100_50B. Both come from the calling: block of 50B_OpenFile.yaml. */
MonResult mon_50B_OpenFile(MonContext* ctx) {
    return mon_nd500_50B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_50B_OpenFile(MonContext* ctx, MonArgs_50B* a) {
    /* X = 0 on the ND-100: the name is read from the terminal (manual p369). Measured on SINTRAN
     * III VSX/500 L (nd-lang probe MONQY, lane 2, the program's break table breaking on every
     * character): SINTRAN prints no prompt and reads up to RETURN, whatever the break table
     * says; each byte is echoed as typed, RETURN too, as a bare CR (015B, no LF; raw console
     * bytes of lane 2: "PMONQY" 015B " S 000101 ..."); ctrl-A takes back the byte
     * before it (echoed as the byte 001B); lower case letters open the file as upper case do;
     * "PMONQY XYZ" gave 021B (illegal character in parameter) at P+1. The name then goes the
     * way of a name from memory, with A the default type. Probe MONQZ (lane 2, 2026-12-11): a
     * control byte in the name (ctrl-B, BACKSPACE, DEL, ctrl-X, ctrl-W) gave 021B at P+1 once RETURN
     * came; ctrl-A on the empty line was echoed and did nothing. Not measured, so stopped by name:
     * ctrl-A taking back a control byte, a space with nothing after it. */
    /* A 0 byte anywhere in a name from an ND-100 program's memory, before the apostrophe: 021B (ILLEGAL CHARACTER
     * IN PARAMETER) at P+1, A D T X otherwise as loaded. Lane 2, as SYSTEM: nd-lang probe MDSB (220B, the names
     * DS-BSSEG-D04 gives: 22 or 20 bytes 0 then the apostrophe, a quote, bytes 0, a quote; access 2 and 3;
     * docs/measurements/220b-dsbsseg-lane2-2026-12-17.md) and probe M2ZN (220B and 50B alike, access 2, the type
     * ':SYMB'': "M2ZQ" 0 0 ', "M2ZQ" 0 ' with M2ZQ:SYMB there, "M2" 0 "ZQ" ', "ABC" 0 '). BUGS M156. */
    if (ctx->caller_nd100 && !a->FileName_from_terminal)
    {
        uint32_t k = 0;
        while (k < a->FileName_len && a->FileName[k] != 0u && a->FileName[k] != 047u)
            k++;
        if (k < a->FileName_len && a->FileName[k] == 0u)
        {
            mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER); /* 021B */
            return MON_ERROR;
        }        /* A comma before the apostrophe: 021B at P+1, D T as loaded (nd-lang probe MR50C, lane 2, as SYSTEM,
         * 2026-12-23: "LIST-FILES:PLOTG,TERMINAL" as NOTIS-BG-SW-B02 gives it, "ZZQ,R:SYMB", "ZZQ:SY,MB", "ZZQ,";
         * "ZZQ:SYMB" gave 056B). Measured for 50B. 220B DirectOpen, which comes through here too, gives the same by
         * the L07 carve (BUGS.md M156): DOPEN 103026B and OPFIL 103034B share the body at 103041B, and every mode
         * passes the name through FLPAR (006-S3FS 103176B); FLPAR's character loop (046424B-046534B) sends a comma
         * to 047031B, A 021B, no skip, before 220B's own step (TUSRT at 103207B). Lane-2 check queued: MR50D. */
        for (uint32_t j = 0; j < k; j++)
        {
            if (a->FileName[j] != 054u) continue;
            mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER); /* 021B */
            return MON_ERROR;
        }
    }
    if (a->FileName_from_terminal) {
        /* The name is read with FGET on the terminal (M38), which gives 316B when the line is
         * gone, before the wait (TTGET 5LSTA; nd-lang BUGS.md P14). */
        if (mon_tin_line_dead()) {
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        const int cr = mon_console_cr_waiting();
        if (cr < 0) {
            mon_request_halt(ctx, "OpenFile (50B): X = 0 reads the name from the terminal, and this console cannot show the bytes waiting");
            return MON_ERROR;
        }
        if (cr == 0) {
            ctx->wait_requested = 1;   /* not committed: made again when RETURN is there */
            ctx->wait_device = 1u;
            return MON_SUCCESS;
        }
        uint32_t n = 0;
        bool space_inside = false;
        bool control_inside = false; /* a control byte kept in the name: 021B at RETURN (MONQZ) */
        for (;;) {
            /* From the terminal input buffer (BUGS.md M36). */
            uint8_t tb = 0;
            bool tbrk = false;
            const int got = mon_tin_take(true, &tb, &tbrk);
            if (got == MON_TIN_LINE_GONE) {
                mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
                return MON_ERROR;
            }
            /* ESCAPE in the name: the user break, when RETURN has ended the line (the read starts only then,
             * above). MON lane low boot 380 (new-planc row MLB-TNCT2, lane 2, TNCT-2039B): ESCAPE, ESCAPE
             * printed nothing for 30 s each; RETURN gave "USER BREAK AT    2176B", the 50B with no return.
             * Why SINTRAN III holds the break until RETURN is not in the carve read (STRNG 041413B, SINBT
             * 031000B, FGET 102517B test no escape bit; the terminal byte comes through LOGPH and the driver,
             * not carved): measured only. BUGS M243. */
            if (got == MON_TIN_ESCAPE) {
                (void)mon_escape_ends_program(ctx, "OpenFile (50B)");
                return MON_ERROR;
            }
            const int ch = (got == MON_TIN_BYTE) ? (int)tb : -1;
            if (ch < 0) {
                mon_request_halt(ctx, "OpenFile (50B): the input ended while the file name was read from the terminal");
                return MON_ERROR;
            }
            const uint8_t b = (uint8_t)(ch & 0x7F);
            if (b == 015u) break;
            if (b == 001u) {
                /* echoed by the terminal driver when it came in (BUGS.md M36); on the empty line
                 * it does nothing (MONQZ case 4) */
                if (n == 0u) continue;
                const uint8_t back = (uint8_t)a->FileName[n - 1u];
                if (back < 040u || back == 0177u) {
                    mon_request_halt(ctx, "OpenFile (50B): ctrl-A taking back a control byte in a file name read from the terminal was not measured on SINTRAN III");
                    return MON_ERROR;
                }
                n--;
                continue;
            }
            if (b < 040u || b == 0177u) {
                /* ctrl-B, BACKSPACE, DEL, ctrl-X, ctrl-W: kept, the line read on to RETURN, then
                 * 021B at P+1 (MONQZ cases 1, 2, 3, 5, 6) */
                control_inside = true;
            }
            /* echoed by the terminal driver when it came in (BUGS.md M36, M38). SINTRAN's name read
             * is STRNG (006-S3FS 041413B), each byte through SINBT -> FGET on TTNO, the terminal's
             * ordinary input path with the terminal's own echo table (no table of its own). */
            if (n < sizeof a->FileName - 1u) a->FileName[n++] = b;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (a->FileName[i] != ' ') continue;
            uint32_t k = i;
            while (k < n && a->FileName[k] == ' ') k++;
            if (k == n) {
                mon_request_halt(ctx, "OpenFile (50B): a file name read from the terminal ending in a space was not measured on SINTRAN III");
                return MON_ERROR;
            }
            space_inside = true;
        }
        /* a control byte stays in the name: ctrl-A taking one back stops above */
        if (control_inside) {
            mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER);   /* 021B, MONQZ */
            return MON_ERROR;
        }
        if (space_inside) {
            mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER);   /* 021B, MONQY "PMONQY XYZ" */
            return MON_ERROR;
        }
        a->FileName[n++] = 047u;
        a->FileName_len = n;
        a->FileName_from_terminal = 0;
    }

    /* FileNo in: 0 = give a number back; otherwise the number to use (ND-500 only; the ND-100
     * form has no FileNo input and leaves it 0) */
    int32_t file_no_input = (int32_t)a->FileNo;
    uint32_t access_code = a->AccessCode;

    /* The name and the default type end at an apostrophe, a 0 or 377B; trailing spaces go */
    char filename[65];
    mon_text_to_cstring(a->FileName, a->FileName_len, filename, (int)sizeof filename);
    char filetype[5];
    mon_text_to_cstring(a->FileType, a->FileType_len, filetype, (int)sizeof filetype);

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
    /* 12B and 13B from an ND-100 program: 104B always (nd-lang log-in-out-2026-12-02.md section 4). */
    if ((int32_t)access_code < 0 || (ctx->caller_nd100 && (access_code == ACCESS_ND500_10 ||
                                                           access_code == ACCESS_ND500_11))) {
        mon_set_error(ctx, MON_ERR_NO_SUCH_ACCESS_CODE);  /* 104B No such access code */
        return MON_ERROR;
    }
    if (access_code > 11u) {
        mon_request_halt(ctx, "OpenFile (50B): an access code above 11 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    /* open_owner_rights: 220B DirectOpen for SYSTEM or RT (mon_220B_DirectOpen.c). */
    const int file_number = ctx->open_owner_rights
        ? mon_file_open_owner_rights(filename, filetype, (uint8_t)access_code, file_no_input,
                                     !ctx->caller_nd100)
        : ctx->caller_nd100
        ? mon_file_open_ex(filename, filetype, (uint8_t)access_code, file_no_input)
        : mon_file_open_nd500(filename, filetype, (uint8_t)access_code, file_no_input);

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
            case MON_OPEN_NO_SUCH_USER: mon_set_error(ctx, MON_ERR_NO_SUCH_USER_MAIN); break; /* 047B (probe MONUN) */
            case MON_OPEN_NO_SPACE_DEFAULT_DIR:
                mon_set_error(ctx, MON_ERR_NO_SPACE_DEFAULT_DIR);
                break;                                                          /* 073B (R232) */
            case MON_OPEN_ND500_NUMBERS_FULL:                                   /* S3SM5 103071-103103 */
                mon_request_halt(ctx, "OpenFile (50B): an ND-500 open whose ND-100 number the ND-500 table has, with no number 130B-177B free; not measured on SINTRAN III");
                return MON_ERROR;
            case -100:                                                          /* access code 11 on a file open for write, and other pairs (BUGS.md M23) */
                mon_request_halt(ctx, "OpenFile (50B): a file opened again with this pair of access codes was not measured on SINTRAN III");
                return MON_ERROR;
            case -78: mon_set_error(ctx, MON_ERR_OPEN_FOR_WRITE_BY_YOU); break; /* 116B File already opened for write by you (BUGS.md M23) */
            case -101:                                                          /* TERMINAL opened a second time (mon_file_table.c terminal_open) */
                mon_request_halt(ctx, "OpenFile (50B): TERMINAL opened again while a file holds a number from 130B up, or none is free; not measured on SINTRAN III");
                return MON_ERROR;
            case MON_OPEN_SIDE_FILE_BAD:                                        /* NAME.TYPE.xat or USERS.JSON unreadable (mon_xat.h, mon_file_rights.h) */
            {
                char text[2900];
                snprintf(text, sizeof text, "OpenFile (50B): %s", mon_file_open_why()[0] ? mon_file_open_why()
                         : "a side file or USERS.JSON could not be used (no reason kept)");
                mon_request_halt(ctx, text);
                return MON_ERROR;
            }
            case MON_OPEN_RIGHTS_NOT_MEASURED:                                  /* access codes 6 to 11 against a smaller tier */
                mon_request_halt(ctx, "OpenFile (50B): this access code against the file's access word (a tier without all of R, W, A and C, or a file not known to be indexed or contiguous) was not measured on SINTRAN III");
                return MON_ERROR;
            case MON_OPEN_PARITY_FLAG_BAD:                                      /* flagged, but not 7-bit */
                mon_request_halt(ctx, "OpenFile (50B): the file is flagged ndfs.parity in its .xat side file but holds a byte with bit 7 set");
                return MON_ERROR;
            case -102:                                                          /* "TERMINAL" in quotes (mon_file_table.c) */
                mon_request_halt(ctx, "OpenFile (50B): the name TERMINAL in quotes was not measured on SINTRAN III");
                return MON_ERROR;
            case MON_OPEN_NOT_PLAIN:
                mon_request_halt(ctx, "OpenFile (50B): the host file is a FIFO, a socket or a device, not a plain file");
                return MON_ERROR;
            case MON_FILE_CREATE_TOO_MANY:                                       /* a new name in quotes, every object entry used */
                /* 077B ATTEMPT TO CREATE TOO MANY FILES at P+1 for access codes 0-5 and 11B, nothing made (nd-lang
                 * probe MFULL on lane 2, docs/measurements/50b-create-block-full-2026-12-19.md). Measured from an
                 * ND-100 program only. */
                if (!ctx->caller_nd100) {
                    mon_request_halt(ctx, "OpenFile (50B): a new file when every entry of the user's object blocks is "
                                          "used; measured from an ND-100 program only (077B)");
                    return MON_ERROR;
                }
                mon_set_error(ctx, 077);
                break;
            case MON_OPEN_NAME_REFUSED:                                          /* mon_translate_path refused the name */
            {
                /* "(DIR:USER)" with a directory not entered: 026B at P+1 for every access code, also a new name in
                 * quotes (nd-lang probe MNDIR on lane 2, docs/measurements/50b-directory-not-entered-2026-12-18.md) */
                if (mon_translate_path_directory_error() == 026) {
                    mon_set_error(ctx, 026);
                    break;
                }
                /* a short directory name that fits two entered directories: 027B at P+1
                 * ((21:FLOPPY-USER)UE-RENAME-A01:PROG with 210691C02-EN-01D and 211093A00-EN-01D entered, nd-lang
                 * probe MONFN on lane 2, the NOTIS lane, 2026-12-24); measured from an ND-100 program, access 3 */
                if (mon_translate_path_directory_error() == 027 && ctx->caller_nd100) {
                    mon_set_error(ctx, 027);
                    break;
                }
                char text[2900];
                snprintf(text, sizeof text, "OpenFile (50B): %s; what SINTRAN III answers was not measured",
                         mon_file_open_why()[0] ? mon_file_open_why() : "the name gives no host path (no reason kept)");
                mon_request_halt(ctx, text);
                return MON_ERROR;
            }
            case MON_OPEN_BY_OTHER:                                             /* 155B, 156B: another terminal has it open */
            case MON_OPEN_WRITE_BY_OTHER:
            case MON_OPEN_NO_RIGHT_BASE - 0106:
            case MON_OPEN_NO_RIGHT_BASE - 0110:
            case MON_OPEN_NO_RIGHT_BASE - 0111:
            case MON_OPEN_NO_RIGHT_BASE - 0113:                                 /* refused by the access word (nd-lang probes G50R, G50S) */
            case MON_OPEN_NO_RIGHT_BASE - 0102:                                 /* access codes 6, 7, 10B (nd-lang probe MONDB) */
            case MON_OPEN_NO_RIGHT_BASE - 0112:
            case MON_OPEN_NO_RIGHT_BASE - 0114:
                mon_set_error(ctx, MON_OPEN_NO_RIGHT_BASE - file_number);
                break;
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

    /* The number opened: W1 and the FileNo argument on the ND-500, A on the ND-100 (the
     * generated returns) */
    a->FileNo = (uint32_t)file_number;

    mon_set_success(ctx);
    return MON_SUCCESS;
}
