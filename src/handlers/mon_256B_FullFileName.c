/*
 * MON 256B [DEABF/FullFileName]
 *
 * Returns a complete file name from an abbreviated one. The directory, the user,
 * the file name, the file type, and the version are returned.
 *
 * Parameters (ND-500 CALLG form - the default-file-type param 3 exists only on
 * the ND-100 form and is IGNORED on the ND-500; NC/linker call with 2 args):
 *   [I] AbbrevFileName (STRING): Abbreviated file name
 *   [O] FileName (STRING): Full file name output (apostrophe-terminated)
 *   [I] FileType (STRING, optional/ND-100 only): Default file type
 *
 * Return contract (carve 006-S3FS DEABF + NC-oracle tier3): on a name that
 * resolves to an existing file, write the expanded name and return SUCCESS; on
 * an unresolved name, set the K flag and return error 46 (056B NO SUCH FILE
 * NAME) - the exact code NC tests to decide whether to CREATE the file. A
 * pass-through echo that always succeeds silently breaks NC's create-if-missing.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_path.h"
#include "mon_config.h"   /* mon_config_get_current_user, mon_config_get_sintran_root */
#include "mon_file_table.h" /* mon_resolve_abbrev */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The part of a host path after its last folder separator. The path translation writes
 * '\' between the parts on Windows, so there '\' ends a folder name too. */
static const char* host_base_name(const char* path) {
    const char* slash = strrchr(path, '/');
#ifdef _WIN32
    const char* backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    return slash ? slash + 1 : path;
}

MonResult mon_256B_FullFileName(MonContext* ctx) {
    /* ND-500 form takes 2 args (AbrevName, FullName). The default-file-type
     * (arg 3) is ND-100-only and ignored here; require only 2 args so NC's real
     * 2-arg CALLG is not rejected. */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_256B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read the abbreviated name. On ND-500 a STR argument is a [length:4][ptr:4]
     * descriptor, which is how the ND linker passes it: for `OPEN-DOMAIN "A-TEST"`
     * arg 0 is {len=64, ptr-> "A-TEST:DOM'"}. Reading it INLINE (mon_read_sintran_
     * string) read the descriptor's own first byte - the high byte of the length,
     * 0x00 - as a terminator and yielded an EMPTY name, so DEABF returned "no such
     * file" and the linker aborted OPEN-DOMAIN with error 41B. Read the descriptor
     * form first; fall back to inline only if the descriptor is not valid, so a
     * caller that passes an inline string still works. */
    char abbrev_name[65];
    char file_type[5] = {0};
    if (mon_read_descriptor_string(ctx, 0, abbrev_name, sizeof(abbrev_name)) < 0) {
        mon_read_sintran_string(ctx, 0, abbrev_name, sizeof(abbrev_name));
    }
    if (ctx->arg_count >= 3) {
        if (mon_read_descriptor_string(ctx, 2, file_type, sizeof(file_type)) < 0) {
            mon_read_sintran_string(ctx, 2, file_type, sizeof(file_type));
        }
    }

    mon_log(MON_LOG_DEBUG, MON_ID_256B ": IN: AbbrevName='%s', FileType='%s'",
            abbrev_name, file_type[0] ? file_type : "(none)");

    /* Split the abbreviated name into user/name/type so we can resolve it to a
     * host file and check existence. If the name carries no type, fall back to
     * the (ND-100) default file type when one was supplied. */
    /* +1 for the null terminator (matching mon_path.c). Without it a full-length
     * 16-char SINTRAN name like "LINKER-AUTO-FORT" is truncated to 15 chars
     * ("LINKER-AUTO-FOR"), so DEABF then reports NO SUCH FILE NAME and the ND
     * LINKER's CLOSE auto-job (which resolves LINKER-AUTO-<lang>:JOB through
     * DEABF) fails - breaking every link. */
    char user[SINTRAN_MAX_USER + 1];
    char name[SINTRAN_MAX_NAME + 1];
    char ext[SINTRAN_MAX_TYPE + 1];
    if (mon_parse_sintran_name(abbrev_name, user, sizeof(user),
                               name, sizeof(name), ext, sizeof(ext)) != 0) {
        mon_log(MON_LOG_DEBUG, MON_ID_256B ": unparseable name '%s' -> NO SUCH FILE NAME",
                abbrev_name);
        mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME);  /* 056B (46 dec) */
        return MON_ERROR;
    }
    const char* use_type = ext[0] ? ext : (file_type[0] ? file_type : NULL);

    /* Resolve to a host path and check whether the file exists. Rebuild the
     * (USER)NAME form for the translator so its user handling applies. */
    char sintran_for_xlate[96];
    if (user[0]) {
        snprintf(sintran_for_xlate, sizeof(sintran_for_xlate), "(%s)%s", user, name);
    } else {
        snprintf(sintran_for_xlate, sizeof(sintran_for_xlate), "%s", name);
    }
    char host_path[SINTRAN_MAX_PATH];
    int exists = 0;
    /* Resolve for lookup: own directory first, then the SINTRAN (SYSTEM)
     * fallback for an unqualified name (verified GFILI behaviour, carve
     * 006-S3FS). mon_translate_path_lookup leaves host_path on the own-directory
     * path when the file is found in neither, so the not-found (create) path is
     * unchanged. */
    if (mon_translate_path_lookup(sintran_for_xlate, use_type, host_path, sizeof(host_path)) == 0) {
        exists = (access(host_path, F_OK) == 0);
    } else {
        mon_request_halt(ctx, "FullFileName (256B): a file name with / or \\, a user of dots only, or a name whose host path does not fit; what SINTRAN III answers was not measured");
        return MON_ERROR;
    }
    /* Found as given: the full name is the STORED one, as for an abbreviation below. The
     * caller's spelling is not: COBOL-85-K01 asks for CIO1 with default type "cob", and
     * SINTRAN III gave CIO1:COB;1 (its listing on lane 2, nd-lang BUGS.md P15). Host file
     * names are upper case (mon_path), so the host base name is the stored name and type. */
    if (exists) {
        const char* sbase = host_base_name(host_path);
        const char* sdot = strrchr(sbase, '.');
        size_t snlen = sdot ? (size_t)(sdot - sbase) : strlen(sbase);
        if (snlen < sizeof(name) && (!sdot || strlen(sdot + 1) < sizeof(ext))) {
            memcpy(name, sbase, snlen);
            name[snlen] = '\0';
            if (sdot) {
                snprintf(ext, sizeof(ext), "%s", sdot + 1);
                use_type = ext;
            }
        }
    }

    /* The name as given is no file: resolve it as an abbreviation, as 256B is for
     * ("Returns a complete file name from an abbreviated one", Monitor Calls
     * ND-860228.2). The ND Linker's LINKER-AUTO-FORT:JOB says SPECIAL-LOAD
     * (SYSTEM)FORTRAN-LIB LIBRARY (ND Linker manual ND-860289.2 section 4.3 gives
     * (SYSTEM)FORTRAN-LIB-K) and the file on the pack is FORTRAN-LIB-K02:NRF; the
     * linker asks 256B for the full name first, and the literal-only lookup gave
     * 056B, so the FORTRAN library was never loaded (#CLS, #EXCEPT, #FIO undefined).
     * The matching is the one 50B OPEN uses (mon_resolve_abbrev, the COMPS/GOBJI
     * rules of the file system): the own directory first, then SYSTEM for a name
     * that names no user; one match gives that file, more than one 057B. */
    if (!exists) {
        char resolved[SINTRAN_MAX_PATH];
        int arc = mon_resolve_abbrev(host_path, resolved, sizeof(resolved));
        if (arc == -46 && !user[0]) {
            const char* root = mon_config_get_sintran_root();
            const char* base = host_base_name(host_path);
            char sys_host[SINTRAN_MAX_PATH];
            if ((size_t)snprintf(sys_host, sizeof(sys_host), "%s/SYSTEM/%s",
                                 (root && root[0]) ? root : ".", base) < sizeof(sys_host)) {
                arc = mon_resolve_abbrev(sys_host, resolved, sizeof(resolved));
            }
        }
        if (arc == -47) {
            mon_log(MON_LOG_DEBUG, MON_ID_256B ": '%s' is ambiguous -> AMBIGUOUS FILE NAME",
                    abbrev_name);
            mon_set_error(ctx, MON_ERR_AMBIGUOUS_FILE_NAME);  /* 057B (47 dec) */
            return MON_ERROR;
        }
        if (arc == 0) {
            /* The full name is the stored one: NAME and TYPE from the host file name. */
            const char* rbase = host_base_name(resolved);
            const char* rdot = strrchr(rbase, '.');
            size_t nlen = rdot ? (size_t)(rdot - rbase) : strlen(rbase);
            if (nlen < sizeof(name) && (!rdot || strlen(rdot + 1) < sizeof(ext))) {
                memcpy(name, rbase, nlen);
                name[nlen] = '\0';
                if (rdot) {
                    snprintf(ext, sizeof(ext), "%s", rdot + 1);
                    use_type = ext;
                }
                snprintf(host_path, sizeof(host_path), "%s", resolved);
                exists = 1;
                mon_log(MON_LOG_DEBUG, MON_ID_256B ": abbreviation '%s' -> '%s'",
                        abbrev_name, resolved);
            }
        }
    }

    /* No file of that name: TERMINAL, or an abbreviation of it, is the terminal. SINTRAN III
     * answered (PACK-ONE:SYSTEM)TERMINAL:;1 - user SYSTEM, an EMPTY type whatever type was
     * given - for TERMINAL, TERMINAL:SYMB, TERMINAL with type DATA, and TERM (nd-lang probe
     * G256T, lane 2). ADA-COMPILER-A00's run-time asks it in TEXT_IO's start-up. */
    bool terminal = false;
    if (!exists && (!user[0] || strcmp(user, "SYSTEM") == 0) && mon_name_is_terminal(name)) {
        snprintf(name, sizeof(name), "TERMINAL");
        ext[0] = '\0';
        use_type = ext;
        exists = 1;
        terminal = true;
    }

    if (!exists) {
        /* Unresolved name: this is the code NC keys on to create the file. */
        mon_log(MON_LOG_DEBUG, MON_ID_256B ": '%s' (host '%s') not found -> NO SUCH FILE NAME",
                abbrev_name, host_path);
        mon_set_error(ctx, MON_ERR_NO_SUCH_FILE_NAME);  /* 056B (46 dec) */
        return MON_ERROR;
    }

    /* Found: build the canonical expanded name (DIR:USER)NAME:TYPE;VERSION.
     *
     * DEABF returns "the directory, the user, the file name, the file type, AND the
     * VERSION" (Monitor Calls ND-860228, 256B FULLFILENAME). The version is NOT
     * cosmetic: on a name with no explicit ;version, SINTRAN's GFILI resolver walks
     * the file's on-disk version chain and selects the default (highest) version, and
     * the canonical name it hands back carries that ;VERSION field. Byte-verified in
     * the S3FS carve: FLPAR/MDEAB resolver + GFILI @057173 version chain
     * (057276 "no version requested -> pick default", framing NAME:TYPE;VERSION) --
     *   /mnt/e/Dev/Ronny/NDInsight/tools/sintran-segment-carver/versions/L-VSX-500/re/
     *     segments-ref/006-S3FS/{CARVE-ANSWER-FLPAR-MDEAB-FOR-IMPLEMENTER,
     *                            GFILI-COMPLETE-CARVE}.md
     * The ND Linker relies on this: `LOAD B:NRF` resolved to version-less "B:NRF" was
     * rejected with (-677:52) BEFORE any object open; with the ;VERSION it OPENs .NRF.
     *
     * Our host files carry no SINTRAN version chain, so each maps to a single on-disk
     * version whose default is version 1 -- exactly what GFILI's default-version walk
     * yields. So append ";1" UNLESS the resolved name already carries an explicit
     * version (defensive; the linker never sends one). Only FOUND files get a version;
     * a not-yet-created name still returns not-found so NC's create path is unchanged. */
    /* The canonical name is ALWAYS fully qualified "(DIR:USER)NAME:TYPE" -
     * DEABF "returns the directory, the user, ..." even when the caller gave
     * an unqualified abbreviation. CONVERT-DOM-A03 asserts on this: it scans
     * the expanded name for the "(DIR:USER)" prefix (check at 0x080025B6..D1,
     * EASSERT at 0x080025D3) to learn where the old domain's files live, and
     * an unqualified reply is a hard EASSERT VIOLATION. Report the USER the
     * lookup actually resolved to (own dir or the SYSTEM fallback), derived
     * from the host path "<root>/<USER>/<NAME>.<TYPE>"; the directory level
     * does not exist in the host mapping, so use the fixed main-directory
     * name PACK-ONE (the name ND's own manuals use in examples). */
    char owner[SINTRAN_MAX_USER + 1];
    /* '\' separates the parts of a host path on Windows too (mon_path_owner). */
    if (terminal) {
        snprintf(owner, sizeof(owner), "SYSTEM");
    } else {
        mon_path_owner(host_path, owner, sizeof owner);
    }
    if (!owner[0]) {
        /* Fallback: the user the parse gave, or the current user. */
        const char* cu = user[0] ? user : mon_config_get_current_user();
        snprintf(owner, sizeof(owner), "%s", cu ? cu : "SYSTEM");
    }

    char base_name[128];
    if (use_type) {
        snprintf(base_name, sizeof(base_name), "(PACK-ONE:%s)%s:%s", owner, name, use_type);
    } else {
        snprintf(base_name, sizeof(base_name), "(PACK-ONE:%s)%s", owner, name);
    }
    char full_name[160];
    if (strchr(base_name, ';')) {
        /* Caller already specified a version -> honour it (GFILI explicit-match path). */
        snprintf(full_name, sizeof(full_name), "%s", base_name);
    } else {
        /* No version requested -> GFILI default: highest/only version (1 for host files). */
        snprintf(full_name, sizeof(full_name), "%s;1", base_name);
    }

    /* Write the full name to the OUTPUT argument. On ND-500 arg 1 is also a
     * [length:4][ptr:4] descriptor, so the bytes go to the descriptor's POINTER,
     * not to the descriptor address itself. Writing to the descriptor address
     * corrupted the descriptor; the linker then read its "full name" through a
     * garbage pointer and took a page fault. Terminate with 0x27 (apostrophe).
     * Fall back to writing inline at the arg address if arg 1 is not a valid
     * descriptor (an inline caller). */
    uint32_t write_at = mon_text_out_address(ctx, 1);
    size_t len = strlen(full_name);
    for (size_t i = 0; i < len; i++) {
        ctx->write_byte(ctx->cpu, write_at + (uint32_t)i, (uint8_t)full_name[i]);
    }
    ctx->write_byte(ctx->cpu, write_at + (uint32_t)len, 0x27);

    mon_log(MON_LOG_DEBUG, MON_ID_256B ": OUT: FullName='%s'", full_name);

    /* K=CLEAR on success. An earlier revision set K=1 here, justified by reading
     * `callg ...; if k go <target>` at B004DA08/B004DA13 as a jump-if-success.
     * That reading was wrong on two counts, both byte-verified in
     * /mnt/d/ND/500/nd-linker/linker-b01.dom.asm:
     *
     *   1. B004D9E6-B004DA5B is the linker's GENERIC indirect MON trampoline
     *      (one `callg b.0x40,$N,...` per arity 1..6). It is not DEABF-specific,
     *      so it says nothing about this call's private convention.
     *   2. In that trampoline the if-k target is the ERROR arm:
     *        B004DBF1: w move b.0x44,b.0xC   <- returned W1 into the error slot
     *      while the fall-through (K clear) arm is the SUCCESS one:
     *        B004DBED: w stz b.0xC           <- error slot zeroed
     *      The wrapper at B004D8DE treats a NONZERO b.0xC as an error code.
     *
     * The OPEN-DOMAIN call site agrees and tests K directly with no masking:
     *   B0000A6D: call $0xFFFFFFFFF80000AE,$0x3   ; MON 256B DEABF
     *   B0000A76: if k go $0x3                    ; -> B0000A79 ... retk (error)
     *   B0000A78: ret                             ; K clear = success
     * With K=1 the linker took the error arm out of OPEN-DOMAIN and reported
     * "SINTRAN (0000:00)" even though every MON call had succeeded. The old K=1
     * was invisible at the LOAD site only because the companion I1=0 below makes
     * the error arm copy 0 into b.0xC, which the wrapper reads as "no error".
     *
     * So: K clear on success, which is what mon_set_success already does. */
    mon_set_success(ctx);
    /* Success return value: W1/i1 = 0. The linker's generic MON trampoline
     * (callg at B004DA08; B004DA11 `w1 =: b.0x44`) copies our returned I1 into
     * the caller's result slot b.0xC, and the wrapper at B004D8DE treats a
     * NONZERO b.0xC as an error code (b.0xC!=0 -> retk with w1=b.0xC). Neither
     * mon_set_success nor the executor writes I1 on success, so without this I1
     * kept the trampoline's leftover call-target value 0xF80000AE
     * (0xF8000000 + 0xAE; 0xAE = 256B octal = DEABF's own routine number). The
     * linker then read 0xF80000AE as an error code from LOAD's name-resolve and
     * re-prompted the object-file field forever instead of opening the file.
     * The DEABF contract is that the caller distinguishes success by W1/i1 == 0
     * (see 256B_FULLFILENAME.yaml return_contract), so set it here. */
    if (ctx->set_i1) {
        ctx->set_i1(ctx->cpu, 0);
    }
    return MON_SUCCESS;
}
