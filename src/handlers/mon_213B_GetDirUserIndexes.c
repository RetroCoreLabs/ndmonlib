/*
 * MON 213B (139 decimal): GetDirUserIndexes (MUIDI)
 *
 * Gets a directory index and a user index. You have to specify a directory name and a user name.
 *
 * - Use ExecutionInfo to get the user index and the directory index of the user executing a program.
 *
 * Parameters:
 *   [I] UserName (STRING): input
 *   [O] DirIndex (INTEGER): output
 *   [O] UserIndex (INTEGER): output
 *
 * ND-100 form (mon_nd100_213B, generated from the calling.nd100 block of
 * 213B_GetDirUserIndexes.yaml): X the word address of [directory:]user, ending with an apostrophe;
 * the skip return with the directory index in the left byte of T and the user index in the right
 * byte, A D X as loaded; P+1 with the error in A, D T X as loaded. Measured on lane 2 (nd-lang
 * probe MONFH, as SYSTEM; nd-lang docs/measurements/moncall-256b-nd100-2026-12-09.md section 5).
 * The ND-500 entry stops by name: no ND-500 form was measured.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include "mon_host_files.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <string.h>

/* The ND-500 entry. No ND-500 form was measured: stop by name, never a made-up answer. */
MonResult mon_213B_GetDirUserIndexes(MonContext* ctx) {
    mon_request_halt(ctx, "GetDirUserIndexes (213B) from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

/* The work part. On lane 2 (MONFH g to p): SYSTEM T 0; RONNY, PACK-ONE:RONNY and RON (the start
 * of RONNY only) T 000007B; UTIL T 000002B (UTILITY); NOUSER 047B; an empty text and R (the start
 * of RONNY and RT) 045B; NODIR:RONNY 026B; (RONNY) 021B. The user list is USERS.JSON
 * (mon_user_match_shortened, which takes the user's indexes from there). A character other than a
 * letter, a digit, '-' or one colon was not measured (only '(' was) and stops by name, as does a
 * text with no apostrophe. */
MonResult mon_work_213B_GetDirUserIndexes(MonContext* ctx, MonArgs_213B* a) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    char text[35], user[64], why[160];
    size_t n = 0;
    int ended = 0;
    for (uint32_t i = 0; i < a->UserName_len && i < sizeof a->UserName; i++) {
        const unsigned c = a->UserName[i];
        if (c == 047u) { ended = 1; break; }
        if (n >= sizeof text - 1u) break;
        text[n++] = (char)c;
    }
    text[n] = 0;
    if (!ended) {
        mon_request_halt(ctx, "GetDirUserIndexes (213B): a name with no apostrophe in 34 bytes (not measured)");
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, "MON 213B GetDirUserIndexes: IN: UserName='%s'", text);
    for (size_t i = 0; i < n; i++) {
        const char c = text[i];
        /* 021B at P+1: (RONNY) (MONFH p); "@" in SET-PAR:@DA', @DA' and SY@STEM' (MON lane high's probe M213A, lane-2
         * boot 460). The L07 carve shows where "@" is turned away: FLPAR's character loop (006-S3FS 046424B-046534B,
         * called by MUIDI at 105104B) sends every byte outside letters, digits, "-", "'", ":" and the kind-dependent
         * ones to 046616B -> 047031B, A 021B. ";" and "*" (021B) and "." (260B) were measured too, but they pass FLPAR
         * for the user part's kind letter and where they are turned away is not carved, so they stop by name below
         * (BUGS M247). */
        if (c == '(' || c == ')' || c == '@') {
            mon_set_error(ctx, 021);
            return MON_ERROR;
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == ':')) {
            snprintf(reason, sizeof reason, "GetDirUserIndexes (213B) '%.34s': the character %03o (not measured)",
                     text, (unsigned)(unsigned char)c);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
    }
    /* A directory before a colon: PACK-ONE, the root's one directory, is taken off; any other gave
     * 026B DIRECTORY NOT ENTERED (NODIR:RONNY). */
    const char* colon = strchr(text, ':');
    /* A colon with nothing before it (":SYSTEM'", nd-lang probe MONFQ q, boot 22): the same answer as the name
     * alone. By the L07 carve (MUIDI 105012B in 006-S3FS, NDInsight 0eb093b0) SEPST leaves an empty directory part
     * and MUIDI then takes GMUSI, the look-up with no directory name. A second colon was not measured. */
    if (colon == text) {
        if (strchr(text + 1, ':') != NULL) {
            snprintf(reason, sizeof reason, "GetDirUserIndexes (213B) '%.34s': a second colon (not measured)", text);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        memmove(text, text + 1, n);
        n--;
        colon = NULL;
    }
    if (colon && (colon - text != 8 || strncasecmp(text, "PACK-ONE", 8) != 0)) {
        /* An entered directory other than the main one (nd-lang probe M2DUI, boot 23: the floppy's names gave
         * T 024000B, its SYSTEM and QQNOUSER 046B): the host gives no user indexes for it (Ronny's question Q99),
         * so it stops by name instead of the wrong 026B. */
        char dname[35];
        MonDirectoryInfo d;
        const size_t dl = (size_t)(colon - text);
        memcpy(dname, text, dl);
        dname[dl] = '\0';
        if (mon_directory_find(dname, &d) == 0 && !d.is_main) {
            snprintf(reason, sizeof reason, "GetDirUserIndexes (213B) '%.34s': a user of the entered directory %.34s: "
                     "the host gives no user indexes for it (not built)", text, dname);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        mon_set_error(ctx, 026);
        return MON_ERROR;
    }
    int r = mon_user_match_shortened(text, n, user, sizeof user, why, sizeof why);
    if (r < 0) {
        snprintf(reason, sizeof reason, "GetDirUserIndexes (213B) '%.34s': %.120s", text, why);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r > 0) {
        mon_set_error(ctx, (uint32_t)r);   /* 045B or 047B */
        return MON_ERROR;
    }
    unsigned dir_index = 0, user_index = 0;
    if (!mon_config_get_user_index(user, &dir_index, &user_index)) {
        snprintf(reason, sizeof reason, "GetDirUserIndexes (213B): the user %.20s has no indexes in USERS.JSON", user);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    a->DirUserIndexes = ((dir_index & 0377u) << 8) | (user_index & 0377u);
    mon_log(MON_LOG_DEBUG, "MON 213B GetDirUserIndexes: OUT: %s -> %06o", user, (unsigned)a->DirUserIndexes);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
