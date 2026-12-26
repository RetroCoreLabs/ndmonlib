/*
 * MON 327B (215 decimal) - FSMTY (File System Multifunction), ND-100/ND-500.
 *
 * A multifunction call; the function is selected by the first argument (ND-500
 * CALLG) / the T-register (ND-100). Introduced J-version, extended J..M.
 * Sources: ND-860228-2-EN SINTRAN III Monitor Calls (327B FSMTY); the SINTRAN
 * release docs (ndfs-extensions.md section 3, function table 1..13B). See
 * Developer/MON/calls/327B_FileSystemFunction.yaml.
 *
 * Functions, each as measured under SINTRAN III (lane 2, nd-lang probes MC23 and MC31,
 * docs/measurements/moncalls-m8-2026-11-30.md):
 *   1 WRBIX - an open disk file: success (written through on the host).
 *   2 block size - the own terminal: 133B; an open disk file: 400B words into the third argument (G327W).
 *   3 full file name of an open file (into a buffer descriptor), as SINTRAN III.
 *   4 file/device info - five parameters gave 1015B; stopped by name.
 * Functions 5 to 13B are not measured and stop by name.
 */

#include "mon_file_table.h"
#include "ndmon/mon.h"
#include "ndmon/mon_log.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_path.h"     /* SINTRAN_MAX_USER */
#include "ndmon/mon_config.h"   /* mon_config_get_current_user */
#include "mon_calling_gen.h"
#include <stdio.h>
#include <string.h>

/* Copy a 0x27-terminated SINTRAN field (object_name / type) into a C string. */
static int copy_sintran_field(const char* src, int max, char* dst) {
    int i = 0;
    for (; i < max; i++) {
        char c = src[i];
        if (c == 0x27 /* ' */ || c == '\0' || (unsigned char)c < 0x20) break;
        dst[i] = c;
    }
    dst[i] = '\0';
    return i;
}

/* The full name SINTRAN III gives for an open file, "(PACK-ONE:<owner>)<name>:<type>;1", without the
 * apostrophe: the directory is PACK-ONE and the version 1, as in 256B FullFileName (host files have one
 * directory level and one version); the user is the folder the host file lies in. Measured with 327B
 * function 3 from the ND-500 (MC23) and the ND-100 (MONWA row i). */
static void full_name_of(const OpenFileEntry* e, char* full, size_t full_max) {
    char name[24];
    char ext[8];
    char owner[SINTRAN_MAX_USER + 1];
    copy_sintran_field(e->object_entry.object_name, 16, name);
    int tn = copy_sintran_field(e->object_entry.type, 4, ext);
    /* '\' separates the parts of a host path on Windows too (mon_path_owner); looking
     * for '/' only gave the root's folder name there (nd-lang host_unit_mon on Windows). */
    mon_path_owner(e->host_path, owner, sizeof owner);
    if (!owner[0]) {
        const char* cu = mon_config_get_current_user();
        snprintf(owner, sizeof owner, "%s", cu ? cu : "SYSTEM");
    }
    if (tn > 0)
        snprintf(full, full_max, "(PACK-ONE:%s)%s:%s;1", owner, name, ext);
    else
        snprintf(full, full_max, "(PACK-ONE:%s)%s;1", owner, name);
}

MonResult mon_327B_FileSystemFunction(MonContext* ctx) {
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, "MON 327B FSMTY: missing function code");
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);   /* 157B */
        return MON_ERROR;
    }

    uint32_t func = mon_read_param_word(ctx, 0);

    switch (func) {
    case 1: {  /* WRBIX - write back the index blocks of an open file */
        /* SINTRAN III, lane 2, probe MC31: 327B(1, 65) on a disk file opened with 50B
         * gave no error return. The host file is written through, so there is nothing
         * to write back. Called by BM-FILERE-B02 (traced under nd500x, 2026-11-30).
         * A number that is not an open disk file was not measured: stopped by name. */
        uint32_t u = ctx->arg_count > 1 ? (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 1)) : 0u; /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
        OpenFileEntry* e = mon_file_table_get((int)u);
        if (!e || !e->in_use || !e->host_file) {
            mon_request_halt(ctx, "FileSystemFunction (327B) function 1: only an open disk "
                                  "file was measured under SINTRAN III");
            return MON_ERROR;
        }
        mon_log(MON_LOG_DEBUG, "MON 327B FSMTY fn 1 (WRBIX): file=%u, written through", u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    case 2: {  /* [1] open file no, [2] block size */
        /* SINTRAN III VSX/500 L, lane 2: 327B(2, 1, bs) on the own terminal took the error
         * return with 133B (91, Not mass storage file), from an ND-100 program (probe MC31)
         * and from a PLANC-500 program (nd-lang probe G327 case 3). On an open disk file it
         * gave the normal return and did not write bs: set to -7 before, it was -7 after,
         * for file 65 from the ND-100 (MC31) and for G503D:DATA open with access 1 and with
         * access 2 from the ND-500 through MONITOR_CALL (G327 cases 1 and 2); called directly
         * from the ND-500 it wrote 400B (G327W, below). A number that is not open: see below. The N500-KJEMI and N5000-SUPER-TEST SUPER programs call
         * function 2 on a disk file. */
        uint32_t u = ctx->arg_count > 1 ? (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 1)) : 0u; /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
        if (u == 1u) {
            mon_set_error(ctx, MON_ERR_NOT_MASS_STORAGE);   /* 133B */
            return MON_ERROR;
        }
        /* Below 100B: the worker MFFSC (006-S3FS 111563B) takes the datafield from LOGPH; none
         * gives 132B (111645B), a datafield with bit 14 of word 3 set gives 133B (111654B).
         * Every logical device below 100B of the lane-2 system gave 133B and every other number
         * 132B (nd-lang probe G32C), BlockSize not written: the table of those numbers is
         * mon_logical_device_defined. */
        if (u < 0100u) {
            mon_set_error(ctx, mon_logical_device_defined(u) ? MON_ERR_NOT_MASS_STORAGE   /* 133B */
                                                             : MON_ERR_FILE_NOT_OPEN);    /* 132B */
            return MON_ERROR;
        }
        /* A file number (100B to 177B) that is not open: 132B (NO FILE OPEN WITH THIS NUMBER),
         * BlockSize not written (nd-lang probe G32B, 110B). */
        OpenFileEntry* e = is_mass_storage_file(u) ? mon_file_table_get((int)u) : NULL;
        if (is_mass_storage_file(u) && (!e || !e->in_use)) {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);   /* 132B */
            return MON_ERROR;
        }
        if (!e || !e->in_use || e->is_terminal) {
            char why[128];  /* mon_request_halt keeps its own copy */
            snprintf(why, sizeof why, "FileSystemFunction (327B) function 2 on %oB, no open disk "
                     "file, was not measured on SINTRAN III", (unsigned)u);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        /* The block size, in words, into the third argument: SINTRAN III's worker MFFSC puts word 14B of the
         * file's object entry into B-frame word 2 (L07 carve of 006-S3FS, 111677B), and from the ND-500 that
         * word comes back in the third argument: nd-lang probe G327W (lane 2, 2026-12-23), a direct call
         * 0xf80000d7 with three arguments on G503D:DATA open with access 1 and with access 2, gave the normal
         * return, W1 0 and 400B there. Through MONITOR_CALL (probe G327) the PLANC variable kept -7: the
         * package does not hand SINTRAN the variable itself. Only 512-byte blocks were measured (as from
         * the ND-100, MONWA row h). */
        if (ctx->arg_count < 3) {
            mon_request_halt(ctx, "FileSystemFunction (327B) function 2 with fewer than three arguments was not "
                                  "measured on SINTRAN III");
            return MON_ERROR;
        }
        if (e->block_size != 512u) {
            char why2[128];
            snprintf(why2, sizeof why2, "FileSystemFunction (327B) function 2 on a file whose block size is %u "
                     "bytes: only 512 bytes was measured", (unsigned)e->block_size);
            mon_request_halt(ctx, why2);
            return MON_ERROR;
        }
        mon_write_param_word(ctx, 2, e->block_size / 2u);   /* 400B: G327W cases 1 and 2 */
        mon_log(MON_LOG_DEBUG, "MON 327B FSMTY fn 2: file %o open, block size %u words", u, e->block_size / 2u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    case 3: {  /* [1] open file no, [2] buffer descriptor to receive NAME:TYPE */
        uint32_t u = (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 1)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
        OpenFileEntry* e = mon_file_table_get((int)u);
        if (!e || !e->in_use) {
            mon_log(MON_LOG_WARN, "MON 327B FSMTY fn 3 (get name): bad file number %u", u);
            mon_set_error(ctx, MON_ERR_BAD_FILE_NUMBER);   /* 2B */
            return MON_ERROR;
        }
        /* SINTRAN III gives the FULL name, written where the descriptor points and
         * ended by an apostrophe. Measured under SINTRAN III VSX/500 L (nd100x with
         * its ND-5000, nd-lang probe MC23, docs/measurements/moncalls-lane2-2026-11-30.md):
         * a file opened as MC23:PLNC by user SYSTEM came back as
         * "(PACK-ONE:SYSTEM)MC23:PLNC;1'" in a 64-byte BYTES array, through the
         * [count:4][address:4] descriptor that PLANC-500's #MON_P hands over.
         * This handler wrote "MC23:PLNC" and a 0 byte over the descriptor itself.
         * The directory is PACK-ONE and the version 1, as in 256B FullFileName
         * (host files have one directory level and one version); the user is the
         * folder the host file lies in. The name is cut at the descriptor's count:
         * what SINTRAN does with a buffer too short for the name was not measured. */
        char full[96];
        full_name_of(e, full, sizeof full);
        if (ctx->arg_count > 2) {
            uint32_t d = ctx->arg_addresses[2];
            uint32_t count = ctx->read_word(ctx->cpu, d);
            uint32_t at = ctx->read_word(ctx->cpu, d + 4u);
            uint32_t len = (uint32_t)strlen(full);
            for (uint32_t i = 0; i < len && i < count; i++) {
                ctx->write_byte(ctx->cpu, at + i, (uint8_t)full[i]);
            }
            if (len < count) ctx->write_byte(ctx->cpu, at + len, 0x27);
        }
        mon_log(MON_LOG_DEBUG, "MON 327B FSMTY fn 3 (get name): file=%u -> '%s'", u, full);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    case 4:   /* file/device info == GTYPR */
        /* SINTRAN III, lane 2, probe MC31: 327B(4, fno, t, s, sfn) - five parameters -
         * took the error return with 1015B (525, Wrong number of parameters in monitor
         * call), for a disk file and for the own terminal. The right form was not found
         * and no traced program calls function 4 (2026-11-30): stopped by name. Until
         * 2026-11-30 this answered as 45B GetTypeRing with success. */
        mon_request_halt(ctx, "FileSystemFunction (327B) function 4 is not built");
        return MON_ERROR;

    default:
        /* Functions 5 to 13B: no traced program calls them and none was measured under
         * SINTRAN III. Until 2026-11-30 they gave success without doing anything
         * (BUGS.md M8). */
        mon_log(MON_LOG_WARN, "MON 327B FSMTY: function %oB not implemented", func);
        mon_request_halt(ctx, "FileSystemFunction (327B): this function is not implemented "
                              "(not measured under SINTRAN III)");
        return MON_ERROR;
    }
}

/* The ND-100 entry mon_nd100_327B (generated from the calling: block of
 * 327B_FileSystemFunction.yaml): T the function, A the file number; the skip return on success
 * with RegA in A, the code in A at P+1, D T X as loaded. Measured on SINTRAN III VSX/500 L on
 * nd100x (lane 2), nd-lang probes MONWA (twice) and MONWB, 2026-12-09
 * (docs/measurements/nd100-calling-forms-batch2-2026-12-09.md):
 *   function 1 on QQWA:DATA open as 101B (access 2, and access 0): skip, A as loaded;
 *   function 2 on the same file: skip, A 400B - the block size in words, the file at its first
 *   size (512 bytes here);
 *   function 2 with A 0 132B, A 1 133B, A 2 133B, A 77B 133B, A 116B (not open) 132B, the
 *   numbers the ND-500 measurement G32C gave and mon_logical_device_defined holds;
 *   function 1 with A 0 132B, A 1 and A 73B 133B (lane B MF327, 2026-12-22).
 * Function 3 on QQWA:DATA (MONWA row i): skip, A D T X as loaded, "(PACK-ONE:SYSTEM)QQWA:DATA;1" and
 * an apostrophe byte by byte at X, the byte after it kept. Every case not listed stops by name
 * (BUGS M103). */
MonResult mon_work_327B_FileSystemFunction(MonContext* ctx, MonArgs_327B* a) {
    const uint32_t func = a->FuncCode;
    const uint32_t u = a->FileNo;
    char why[160];  /* mon_request_halt keeps its own copy */
    OpenFileEntry* e = is_mass_storage_file(u) ? mon_file_table_get((int)u) : NULL;
    const int open_disk = e && e->in_use && e->host_file && !e->is_terminal;

    /* D and X as loaded unless the function gives them (MONWA, MONWB: functions 1 to 3) */
    a->RegD = a->LoadedD;
    a->RegX = a->LoadedX;

    /* Function 4 (MFFSC 111630B calls GTYPR 113312B, the L07 carve of 006-S3FS): measured with nd-lang probe M327F on
     * lane 2 (2026-12-23), D 22B before: on a file opened with access 0 the skip, A as loaded, D 140000B (TYPRING:
     * bit 14 5RFILE and bit 15 5IOBT), X 1 (GTYPR's status, open for write), the words at X kept; on the terminal (A 1)
     * D 114054B (the TYPRING 45B gives for unit 1) and X 3. Every other file or device was not measured and stops. */
    if (func == 4u)
    {
        if (u == 1u)
        {
            a->RegA = u;
            a->RegD = 0114054u;
            a->RegX = 3u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (open_disk && e->access_mode == ACCESS_SEQ_WRITE)
        {
            a->RegA = u;
            a->RegD = 0140000u;
            a->RegX = 1u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }

    if (func == 1u || func == 2u) {
        if (open_disk) {
            if (func == 1u) {
                a->RegA = u;   /* MONWA row g, MONWB row e: A as loaded */
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            if (e->block_size == 512u) {
                a->RegA = e->block_size / 2u;   /* 400B words: MONWA row h, MONWB row d */
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
            snprintf(why, sizeof why, "FileSystemFunction (327B) function 2 from the ND-100 on a file "
                     "whose block size is %u bytes: only the first size (512 bytes) was measured", e->block_size);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (u == 0u) {   /* MONWA rows j and l */
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);   /* 132B */
            return MON_ERROR;
        }
        /* Functions 1 and 2 below 100B: MFFSC (006-S3FS 111640B) sends functions 1 to 3 the same
         * way through LOGPH. Function 2: MONWA row k, MONWB rows h and i, G32C on the ND-500;
         * function 1: 133B on 1 and 73B (nd-lang lane B MF327, 2026-12-22). */
        if (u < 0100u)
        {
            mon_set_error(ctx, mon_logical_device_defined(u) ? MON_ERR_NOT_MASS_STORAGE   /* 133B */
                                                             : MON_ERR_FILE_NOT_OPEN);    /* 132B */
            return MON_ERROR;
        }
        if (func == 2u && is_mass_storage_file(u) && (!e || !e->in_use)) {   /* MONWB row g */
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);   /* 132B */
            return MON_ERROR;
        }
    }
    if (func == 3u && open_disk) {
        /* MONWA row i: skip, A D T X as loaded, the full name and an apostrophe byte by byte at X, the
         * byte after it kept (the generated return writes FileName so). Function 3 on anything but an
         * open disk file was not measured from the ND-100 and stops by name below. */
        char full[96];
        full_name_of(e, full, sizeof full);
        const size_t n = strlen(full);
        if (n + 1u > sizeof a->FileName) {
            mon_request_halt(ctx, "FileSystemFunction (327B) function 3 from the ND-100: a full name longer "
                                  "than the buffer the call was measured with");
            return MON_ERROR;
        }
        memcpy(a->FileName, full, n);
        a->FileName[n] = 0x27;
        a->FileName_len = (uint32_t)n + 1u;
        a->RegA = u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    snprintf(why, sizeof why, "FileSystemFunction (327B) from the ND-100: function %oB on %oB is not "
             "built", (unsigned)func, (unsigned)u);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
