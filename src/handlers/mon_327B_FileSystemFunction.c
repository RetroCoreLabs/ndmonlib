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
 *   2 block size - the own terminal: 133B; a disk file: not known, stopped by name.
 *   3 full file name of an open file (into a buffer descriptor), as SINTRAN III.
 *   4 file/device info - five parameters gave 1015B; stopped by name.
 * Functions 5 to 13B are not measured and stop by name.
 */

#include "ndmon/mon.h"
#include "ndmon/mon_log.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_path.h"     /* SINTRAN_MAX_USER */
#include "ndmon/mon_config.h"   /* mon_config_get_current_user */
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
        uint32_t u = ctx->arg_count > 1 ? mon_read_param_word(ctx, 1) : 0u;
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
        /* SINTRAN III, lane 2, probe MC31: 327B(2, 1, bs) on the own terminal took the
         * error return with 133B (91, Not mass storage file). On a disk file (65) it gave
         * no error return and bs, set to -7 before, was still -7 after: what it gives
         * there is not known, so a disk file stops by name. No traced program calls
         * function 2 (2026-11-30); this handler gave 512 for any number before. */
        uint32_t u = ctx->arg_count > 1 ? mon_read_param_word(ctx, 1) : 0u;
        if (u == 1u) {
            mon_set_error(ctx, MON_ERR_NOT_MASS_STORAGE);   /* 133B */
            return MON_ERROR;
        }
        mon_request_halt(ctx, "FileSystemFunction (327B) function 2: the answer for a disk "
                              "file is not known (SINTRAN III wrote nothing that #MON_P "
                              "handed back, probe MC31)");
        return MON_ERROR;
    }

    case 3: {  /* [1] open file no, [2] buffer descriptor to receive NAME:TYPE */
        uint32_t u = mon_read_param_word(ctx, 1);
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
        char name[24];
        char ext[8];
        char owner[SINTRAN_MAX_USER + 1];
        char full[96];
        copy_sintran_field(e->object_entry.object_name, 16, name);
        int tn = copy_sintran_field(e->object_entry.type, 4, ext);
        owner[0] = '\0';
        {
            const char* last = strrchr(e->host_path, '/');
            if (last && last > e->host_path) {
                const char* prev = last - 1;
                while (prev > e->host_path && *prev != '/') prev--;
                if (*prev == '/') prev++;
                size_t n = (size_t)(last - prev);
                if (n >= sizeof(owner)) n = sizeof(owner) - 1;
                memcpy(owner, prev, n);
                owner[n] = '\0';
            }
        }
        if (!owner[0]) {
            const char* cu = mon_config_get_current_user();
            snprintf(owner, sizeof owner, "%s", cu ? cu : "SYSTEM");
        }
        if (tn > 0)
            snprintf(full, sizeof full, "(PACK-ONE:%s)%s:%s;1", owner, name, ext);
        else
            snprintf(full, sizeof full, "(PACK-ONE:%s)%s;1", owner, name);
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
        mon_request_halt(ctx, "FileSystemFunction (327B) function 4: not measured in a form "
                              "SINTRAN III takes (five parameters gave 1015B, probe MC31)");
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
