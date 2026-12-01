/*
 * MON 214B (140 decimal): GetUserName (GUSNA)
 *
 * Gets the name of a user. The user may be on a remote computer if the COSMOS network is installed. The remote system name is then returned.
 *
 * - RT programs return the name of user RT.
 *
 * Parameters:
 *   [O] UserName (STRING): output
 *   [I] DirectoryIndex (INTEGER): input
 *   [I] UserIndex (INTEGER): input
 *   [O] RemoteFlag (INTEGER): output
 *   [O] RemoteSystem (STRING): output
 *
 * ND-500 form as measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (lane 2),
 * PLANC-500 probes G2A to G2J, one program each, user LANE2 in user-file slot 11B
 * (nd-lang docs/measurements/moncall-214b-2026-11-30.md):
 *   - three arguments (UserName, DirectoryIndex, UserIndex), the form of the manual's
 *     ND-500 example and of ADA-COMPILER-A00: the first call of a program writes the
 *     16 bytes of UserName: the name, an apostrophe, then zero bytes. (0,0) SYSTEM',
 *     (0,1) FLOPPY-USER', (0,4) SCRATCH', (0,6) DOMAIN-USER', (0,11B) LANE2'.
 *   - (0,377B), a slot no user holds on that pack: error 250B; (1,0), a directory index
 *     the pack has not: error 26B. UserName not written. That 250B means "no user in that
 *     slot" and 26B "no such directory" is inference from these two cases.
 *   - five arguments (also RemoteFlag and RemoteSystem): error 21B, nothing written, for
 *     (0,0) and (0,11B). Not understood, so stopped by name here.
 *   - a second call in the same program answers as the first: ADA-COMPILER-A00 made five
 *     214B calls in one compile on lane 2, (0,13B) three times and (0,11B) twice, each a
 *     normal return with the name and an apostrophe (nd-lang
 *     docs/measurements/moncall-237b-214b-2026-12-01.md section 3). The 260B that PLANC
 *     probes G2A/G2B got for a second call came through MON-CALL-LIB-A00 (probe G2K traps
 *     inside that library on its second call instead).
 *   - the bytes after the apostrophe: zero through MON-CALL-LIB (G2A to G2J); ADA's direct
 *     calls got bytes that are not zero there (for example LANE2'DEMO-A00'). Whether those
 *     are the caller's old bytes or old monitor-buffer bytes was not measured; zero is kept.
 *
 * The user list is USERS.JSON in the SINTRAN root (mon_config_get_user_name), the same
 * file 143B and 217B read. A name of 16 characters or more (no room for the apostrophe)
 * was not measured and stops by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include <stdio.h>
#include <string.h>

#define GUSNA_NAME_BYTES 16
#define GUSNA_ERR_NO_SUCH_SLOT 0250   /* (0,377B) on lane 2 */
#define GUSNA_ERR_NO_SUCH_DIR  026    /* (1,0) on lane 2 */

static MonResult gusna_stop(MonContext* ctx, const char* why) {
    char reason[260];
    snprintf(reason, sizeof reason, "GetUserName (214B): %s", why);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

MonResult mon_214B_GetUserName(MonContext* ctx) {
    char name[64];
    uint32_t dir_index, user_index, addr;
    size_t len, i;
    int r;

    if (ctx->arg_count != 3) {
        char why[160];
        snprintf(why, sizeof why,
                 "%u arguments: only the three-argument form is measured (five gave 21B "
                 "on SINTRAN III, not understood)", (unsigned)ctx->arg_count);
        return gusna_stop(ctx, why);
    }
    dir_index = mon_read_param_word(ctx, 1);
    user_index = mon_read_param_word(ctx, 2);
    mon_log(MON_LOG_DEBUG, MON_ID_214B ": IN: DirectoryIndex=%o UserIndex=%o",
            (unsigned)dir_index, (unsigned)user_index);

    r = mon_config_get_user_name(dir_index, user_index, name, sizeof name);
    if (r == MON_USER_NAME_NO_DIR) {
        mon_set_error(ctx, GUSNA_ERR_NO_SUCH_DIR);
        return MON_ERROR;
    }
    if (r == MON_USER_NAME_NO_USER) {
        mon_set_error(ctx, GUSNA_ERR_NO_SUCH_SLOT);
        return MON_ERROR;
    }
    if (r != MON_USER_NAME_FOUND) {
        return gusna_stop(ctx, "USERS.JSON in the SINTRAN root is missing or not valid JSON");
    }
    len = strlen(name);
    if (len >= GUSNA_NAME_BYTES) {
        return gusna_stop(ctx, "a user name of 16 characters or more is not measured");
    }

    /* The name in capitals as the user file holds it, the apostrophe, zero bytes to 16. */
    /* A descriptor's address (ADA-COMPILER-A00) or the buffer itself (MON-CALL-LIB). */
    addr = mon_text_out_address(ctx, 0);
    for (i = 0; i < GUSNA_NAME_BYTES; i++) {
        uint8_t b = 0;
        if (i < len) b = (uint8_t)name[i];
        else if (i == len) b = '\'';
        if (b >= 'a' && b <= 'z') b = (uint8_t)(b - 'a' + 'A');
        ctx->write_byte(ctx->cpu, addr + (uint32_t)i, b);
    }
    mon_log(MON_LOG_INFO, MON_ID_214B ": OUT: (%o,%o) %s'", (unsigned)dir_index,
            (unsigned)user_index, name);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
