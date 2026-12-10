/*
 * MON 250B (168 decimal): GetDefaultDir (FDFDI)
 *
 * Gets the user?s default directory. The directory index and the user index are returned.
 * 
 * - Use ExecutionInfo to get the user index and the directory index of the user executing the program.
 *
 * Parameters:
 *   [I] UserName (STRING): input
 *   [O] DirectoryIndex (INTEGER): output
 *   [O] UserIndex (INTEGER): output
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2); the ND-500 entry stops by name (BUGS M104).
 */

#include "mon.h"
#include <string.h>
#include <stdio.h>
#include "mon_errors.h"
#include "mon_config.h"
#include "mon_calling_gen.h"

MonResult mon_250B_GetDefaultDir(MonContext* ctx) {
    /* TODO: Implement GetDefaultDir (FDFDI) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "UserName");

    /* Implementation goes here */

    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M104). */
    mon_request_halt(ctx, "GetDefaultDir (250B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M104 */

    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML), measured on lane 2 with nd-lang probes MONWA to MONWD
 * (docs/measurements/nd100-calling-forms-batch2-2026-12-09.md and -batch3-): X the user name ended
 * by an apostrophe; skip with the user index in A and the directory index in T (UTILITY A 2,
 * RONNY 7, TEST 10B, DOMAIN-USER 6, SYSTEM 0, T 0 for each), D and X as loaded. A name that is no
 * user gave 047B at P+1. The user RT (index 5 on the pack) gave 073B. Stop by name (BUGS M104): a
 * user in a directory other than 0, a name with a directory, a remote system or a colon in it, a
 * name with no apostrophe in 16 bytes, a byte with bit 7 set. */
MonResult mon_work_250B_GetDefaultDir(MonContext* ctx, MonArgs_250B* a) {
    static char why[200];   /* mon_request_halt keeps the pointer */
    char name[17];
    size_t n = 0;
    int ended = 0;
    for (uint32_t i = 0; i < a->UserName_len; i++) {
        const unsigned c = a->UserName[i];
        if (c == 047u) { ended = 1; break; }
        if (c > 0177u || c == '(' || c == ')' || c == ':' || c == '.' || n >= 16u) { n = 17u; break; }
        name[n++] = (char)c;
    }
    if (!ended || n == 0u || n > 16u) {
        mon_request_halt(ctx, "GetDefaultDir (250B) from the ND-100: a user name that is not 1 to 16 "
                              "characters ended by an apostrophe was not measured"); /* BUGS.md M104 */
        return MON_ERROR;
    }
    name[n] = 0;
    if (strcmp(name, "RT") == 0) {   /* MONWB row b: 073B */
        mon_set_error(ctx, MON_ERR_NO_SPACE_DEFAULT_DIR);
        return MON_ERROR;
    }
    unsigned di, ui;
    if (!mon_config_get_user_index(name, &di, &ui)) {   /* MONWA row d, MONWC rows a and b: 047B */
        mon_set_error(ctx, MON_ERR_NO_SUCH_USER_MAIN);
        return MON_ERROR;
    }
    if (di != 0u) {
        snprintf(why, sizeof why, "GetDefaultDir (250B) from the ND-100: user %s is in directory %u; only "
                 "directory 0 was measured", name, di); /* BUGS.md M104 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->UserIndex = ui;
    a->DirectoryIndex = di;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
