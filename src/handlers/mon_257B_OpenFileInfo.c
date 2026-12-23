/*
 * MON 257B (175 decimal): OpenFileInfo (FOPEN)
 *
 * Gets information about an ALREADY-OPEN file. The caller specifies the file
 * name (+ type); the call returns the open file number and the access code.
 * For peripheral files it returns the logical device number.
 *
 * The ND Linker (B01) uses this on the "MON 257B present" code path (SINTRAN L
 * has it: MCTAB[257B]=0111212B, non-zero, carve-verified in segment
 * 044-S3IDPIT of L-VSX-500) to find the file number of its already-open
 * error-message file (UE-ERMSG-EN-C:ERR) before reading a message block from
 * it, instead of re-opening the file on every message.
 *
 * ND-500 CALLG form as issued by the linker takes 5 args:
 *   [I] FileName   (STRING descriptor [len:4][ptr:4])
 *   [I] FileType   (STRING descriptor [len:4][ptr:4])
 *   [O] FileNo     (INTEGER word)  - open file number (64..127) if found
 *   [O] AccessCode (INTEGER word)  - 0=read, 1=write, 2=read+write
 *   [O] DevNo      (INTEGER word)  - LDN for peripheral files, else 0
 * On "file not open" the call returns error (K clear) with a SINTRAN error code
 * in W1, matching how the linker distinguishes open from not-open.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN), 257B FOPEN.
 */

#include "mon.h"
#include "mon_config.h"
#include "mon_host_files.h" /* the host's file entry */
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_path.h"
#include "mon_calling_gen.h"
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* Read an ND-500 STRING argument that is a [len:4][ptr:4] descriptor. Copies
 * up to max-1 bytes of the target text into out (NUL-terminated), stripping a
 * trailing 0x27 apostrophe if present. Returns the logical length. */
static uint32_t read_desc_string(MonContext* ctx, int arg, char* out, size_t max) {
    uint32_t ea = ctx->arg_addresses[arg];
    uint32_t len = ctx->read_word(ctx->cpu, ea);
    uint32_t ptr = ctx->read_word(ctx->cpu, ea + 4);
    uint32_t n = 0;
    for (uint32_t i = 0; i < len && n < max - 1; i++) {
        uint8_t b = ctx->read_byte(ctx->cpu, ptr + i);
        if (b == 0x27 || b == 0) break;
        out[n++] = (char)b;
    }
    out[n] = 0;
    return n;
}

/* Compare a table object_name (may be 0x27- or NUL-terminated, fixed field)
 * against a C string, case-insensitively. */
static int name_eq(const char* field, size_t field_max, const char* want) {
    size_t i = 0;
    for (; i < field_max; i++) {
        char c = field[i];
        if (c == 0x27 || c == 0) break;
        if (!want[i]) return 0;
        if (tolower((unsigned char)c) != tolower((unsigned char)want[i])) return 0;
    }
    return want[i] == 0;
}

MonResult mon_257B_OpenFileInfo(MonContext* ctx) {
    if (ctx->arg_count < 3) {
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);
        return MON_ERROR;
    }

    char want_name[64];
    char want_type[16];
    read_desc_string(ctx, 0, want_name, sizeof(want_name));
    read_desc_string(ctx, 1, want_type, sizeof(want_type));

    mon_log(MON_LOG_DEBUG, MON_ID_257B ": IN: FileName='%s', FileType='%s'",
            want_name, want_type);

    /* Search the open-file table for a matching name (+ type when supplied). */
    int found_no = -1;
    OpenFileEntry* found = NULL;
    for (int fn = FILE_NUMBER_MIN; fn <= FILE_NUMBER_MAX; fn++) {
        OpenFileEntry* e = mon_file_table_get(fn);
        if (!e || !e->in_use) continue;
        if (!name_eq(e->object_entry.object_name, sizeof(e->object_entry.object_name), want_name))
            continue;
        if (want_type[0] &&
            !name_eq(e->object_entry.type, sizeof(e->object_entry.type), want_type))
            continue;
        found_no = fn;
        found = e;
        break;
    }

    if (found_no < 0) {
        /* Not open. Return the SINTRAN "no such open file" style error via K clear
         * so the linker's if-not-k branch opens the file itself (fallback path). */
        mon_log(MON_LOG_DEBUG, MON_ID_257B ": '%s:%s' is not open -> not found",
                want_name, want_type[0] ? want_type : "(any)");
        mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME); /* 056B */
        return MON_ERROR;
    }

    /* Map access_mode (SINTRAN open code) to FOPEN AccessCode {0 read,1 write,
     * 2 read+write}. */
    uint32_t acc;
    switch (found->access_mode) {
        case ACCESS_SEQ_WRITE:
        case ACCESS_SEQ_APPEND:
            acc = 1; break;                 /* write */
        case ACCESS_SEQ_READ:
        case ACCESS_RAND_READ:
        case ACCESS_RAND_READ_CTG:
            acc = 0; break;                 /* read */
        default:
            acc = 2; break;                 /* read+write */
    }
    uint32_t devno = found->object_entry.device_number;

    if (ctx->arg_count >= 3) mon_write_param_word(ctx, 2, (uint32_t)found_no);
    if (ctx->arg_count >= 4) mon_write_param_word(ctx, 3, acc);
    if (ctx->arg_count >= 5) mon_write_param_word(ctx, 4, devno);

    mon_log(MON_LOG_DEBUG, MON_ID_257B ": OUT: FileNo=%d (0%oB) AccessCode=%u DevNo=%u",
            found_no, found_no, acc, devno);

    /* Found -> success, K set (open-file query succeeded). */
    mon_set_success(ctx);
    if (ctx->set_k_flag) ctx->set_k_flag(ctx->cpu, 1);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_257B: X the name, A the default type; the
 * skip with the file number in T and the access code in A; the code in A at P+1). Measured on
 * SINTRAN III VSX/500 L by nd-lang probe MONQA (lane 2): a name of no file 056B; MQA-A:DATA
 * opened with 50B access 0: the skip, T 101B, A 1; the same name with type ERR (no such file)
 * 056B; MQA-A:DATA after 43B closed it: 255B FILE NOT OPEN. Probe M2QAC: open with access 0 to 5,
 * the code 1 0 2 0 2 1 in A and in D. Access 6 and up was not measured and stops by name. */
MonResult mon_work_257B_OpenFileInfo(MonContext* ctx, MonArgs_257B* a) {
    char want_name[65];
    char want_type[17];
    mon_text_to_cstring(a->FileName, a->FileName_len, want_name, (int)sizeof want_name);
    mon_text_to_cstring(a->FileType, a->FileType_len, want_type, (int)sizeof want_type);
    if (strchr(want_name, '"'))
    {
        mon_request_halt(
            ctx,
            "OpenFileInfo (257B) from an ND-100 program with quotes in the name was not measured");
        return MON_ERROR;
    }
    /* The own user and a type in the name (nd-lang probe M2QT on lane 2, SYSTEM, 2026-12-22; XIN0001U-A00 asks
     * for UE-ERMSG--C:ERR with A the type ERR): (SYSTEM)MQT-AB-CD:ERR answered as MQT-AB-CD:ERR, and the type
     * in the name is the one used (MQT-AB-CD:DATA with A ERR gave 056B, the file being ERR). Another user's
     * name, or a directory in it, was not measured and stops by name. */
    const int named_user = want_name[0] == '(';
    if (named_user)
    {
        const char *close = strchr(want_name, ')');
        const char *me = mon_config_get_current_user();
        const size_t ulen = close ? (size_t)(close - want_name - 1) : 0u;
        if (!close || !me || ulen == 0u || ulen != strlen(me) ||
            strncasecmp(want_name + 1, me, ulen) != 0 || memchr(want_name + 1, ':', ulen) != NULL)
        {
            mon_request_halt(
                ctx, "OpenFileInfo (257B) from an ND-100 program with another user or a directory "
                     "in the name was not measured");
            return MON_ERROR;
        }
        memmove(want_name, close + 1, strlen(close + 1) + 1u);
    }
    char *colon = strchr(want_name, ':');
    if (colon)
    {
        snprintf(want_type, sizeof want_type, "%s", colon + 1);
        *colon = '\0';
    }
    if (strchr(want_name, '(') || strchr(want_type, ':') || strchr(want_type, ';') ||
        strchr(want_name, ';'))
    {
        mon_request_halt(
            ctx, "OpenFileInfo (257B) from an ND-100 program with a version or a second user part "
                 "in the name was not measured");
        return MON_ERROR;
    }
    /* A shortened name answers as the full one (nd-lang probe M2QAB on lane 2, 2026-12-22: MQAB-ABC for
     * MQAB-ABCDEF:ERR, closed 255B, open the skip; NOTIS-DRAW-B asks for UE-ERMSG-EN-C:ERR). The name is
     * matched with SINTRAN's comparator COMPS: the same name first, then the one open file it shortens; two
     * open files it shortens were not measured and stop by name. The type is compared whole (only a whole
     * type was measured). */
    char want_up[65];
    size_t wn = 0;
    for (; want_name[wn] && wn + 1u < sizeof want_up; wn++)
        want_up[wn] = (char)toupper((unsigned char)want_name[wn]);
    want_up[wn] = '\0';
    int exact_fn = -1, short_fn = -1, short_count = 0;
    for (int fn = FILE_NUMBER_MIN; fn <= FILE_NUMBER_MAX; fn++) {
        const OpenFileEntry *e = mon_file_table_get(fn);
        if (!e || !e->in_use) continue;
        if (want_type[0] && !name_eq(e->object_entry.type, sizeof(e->object_entry.type), want_type))
            continue;
        char stored[sizeof(e->object_entry.object_name) + 1u];
        size_t sn = 0;
        for (; sn < sizeof(e->object_entry.object_name); sn++)
        {
            const char ch = e->object_entry.object_name[sn];
            if (ch == 0x27 || ch == 0)
                break;
            stored[sn] = (char)toupper((unsigned char)ch);
        }
        stored[sn] = '\0';
        const int m = want_up[0] ? mon_sintran_comps(want_up, stored) : 0;
        if (m == 2 && exact_fn < 0)
            exact_fn = fn;
        if (m == 1)
        {
            short_fn = fn;
            short_count++;
        }
    }
    if (exact_fn < 0 && short_count > 1)
    {
        mon_request_halt(
            ctx, "OpenFileInfo (257B) from an ND-100 program with a name that shortens two open "
                 "files was not measured");
        return MON_ERROR;
    }
    /* A short name that fits one open file but two files of the directory: P+1 with 057B AMBIGUOUS FILE
     * NAME, the open file is not answered (nd-lang probe M2QAD on lane 2, SYSTEM, 2026-12-23, case 03:
     * MQAD--C:ERR with MQAD-EN-C1:ERR open and MQAD-SW-C1:ERR closed). */
    if (exact_fn < 0 && short_count == 1)
    {
        char dir_path[256], dir_resolved[256];
        if (mon_translate_path(want_name, want_type[0] ? want_type : NULL, dir_path,
                               sizeof dir_path) == 0 &&
            !mon_hf_exists(dir_path) &&
            mon_resolve_abbrev(dir_path, dir_resolved, sizeof dir_resolved) == -47)
        {
            mon_set_error(ctx, MON_ERR_AMBIGUOUS_FILE_NAME);
            return MON_ERROR;
        }
    }
    const int hit = exact_fn >= 0 ? exact_fn : short_fn;
    if (hit >= 0)
    {
        const int fn = hit;
        const OpenFileEntry *e = mon_file_table_get(fn);
        /* The code for each access, the same in A and in D (nd-lang probe M2QAC on lane 2: D loaded with
         * 125252B came back as the code; MONQA 02 for access 0): 0 write, 1 read, 2 read and write.
         * Access 6 and up was not measured (6 and 7 did not open on M2QAC's file, which is not
         * contiguous) and stops by name. */
        static const uint8_t code_of_access[6] = {1u, 0u, 2u, 0u, 2u, 1u};
        if (e->access_mode >= 6) {
            mon_request_halt(ctx, "OpenFileInfo (257B) from an ND-100 program on a file opened "
                                  "with access 6 or above was not measured");
            return MON_ERROR;
        }
        a->FileNo = (uint32_t)fn;
        a->AccessCode = code_of_access[e->access_mode];
        a->ValueD = 0u; /* D 0 on the skip (M2QAC rerun with D stored alone, lane 2) */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Not open: a file that is there 255B FILE NOT OPEN, else 056B NO SUCH FILE NAME (MONQA) */
    char host_path[256];
    int there = mon_translate_path(want_name, want_type[0] ? want_type : NULL, host_path,
                                   sizeof host_path) == 0;
    if (there && !mon_hf_exists(host_path))
    {
        /* the one file the name shortens is there too (M2QAB 01 and 05); two such files were not measured */
        char resolved[256];
        const int ra = mon_resolve_abbrev(host_path, resolved, sizeof resolved);
        if (ra == -47)
        {
            /* Two or more files of the directory, none open: P+1 with 057B AMBIGUOUS FILE NAME in A and D
             * (nd-lang probe M2QAD on lane 2, SYSTEM, 2026-12-23, cases 01 and 04: MQAD--C:ERR with
             * MQAD-EN-C1:ERR and MQAD-SW-C1:ERR) */
            mon_set_error(ctx, MON_ERR_AMBIGUOUS_FILE_NAME);
            return MON_ERROR;
        }
        there = ra == 0;
    }
    if (!there && !named_user)
    {
        /* With no user named, the own directory first and then SYSTEM's, the whole name and then the one
         * file it shortens, as 50B looks (nd-lang probe M2QU on lane 2, run as LANE2: SYSTEM's FMAC-1408D
         * and the shortened FMAC-14, not open, 255B; UE-RUN-C03 asks for UE-ERMSG-SW-D:ERR, the file being
         * (SYSTEM)UE-ERMSG-SW-D00:ERR). */
        char sys_path[256];
        if (mon_translate_path_lookup(want_name, want_type[0] ? want_type : NULL, sys_path,
                                      sizeof sys_path) == 0 &&
            mon_hf_exists(sys_path))
        {
            there = 1;
        }
        else
        {
            char sys_spec[96];
            snprintf(sys_spec, sizeof sys_spec, "(SYSTEM)%s", want_name);
            if (mon_translate_path(sys_spec, want_type[0] ? want_type : NULL, sys_path,
                                   sizeof sys_path) == 0)
            {
                char resolved[256];
                const int rs = mon_hf_exists(sys_path)
                                   ? 0
                                   : mon_resolve_abbrev(sys_path, resolved, sizeof resolved);
                if (rs == -47)
                {
                    /* Two or more of SYSTEM's files, none open: P+1 with 057B AMBIGUOUS FILE NAME, the type
                     * in A or in the name alike (nd-lang probe M2QV on lane 2, run as LANE2, 2026-12-23:
                     * UE-ERMSG--C with SYSTEM's UE-ERMSG-EN-C05, -EN-C09 and -SW-C09:ERR; XIN0001U-A00, user
                     * UTILITY, asks for UE-ERMSG--C:ERR) */
                    mon_set_error(ctx, MON_ERR_AMBIGUOUS_FILE_NAME);
                    return MON_ERROR;
                }
                there = rs == 0;
            }
        }
    }
    mon_set_error(ctx, there ? 0255 : MON_ERR_NO_SUCH_FILE_NAME);
    return MON_ERROR;
}
