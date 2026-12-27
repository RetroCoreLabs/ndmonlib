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
 *   - five arguments (also RemoteFlag and RemoteSystem) through MON-CALL-LIB: error 21B, nothing
 *     written, for (0,0) and (0,11B); not understood, stopped by name. As a direct call with a
 *     16-byte name descriptor and remote flag 0 (probe M2U5, 2026-12-22): the normal return with
 *     W1 1015B, nothing written; built.
 *   - a second call in the same program answers as the first: ADA-COMPILER-A00 made five
 *     214B calls in one compile on lane 2, (0,13B) three times and (0,11B) twice, each a
 *     normal return with the name and an apostrophe (nd-lang
 *     docs/measurements/moncall-237b-214b-2026-12-01.md section 3). The 260B that PLANC
 *     probes G2A/G2B got for a second call came through MON-CALL-LIB-A00 (probe G2K traps
 *     inside that library on its second call instead).
 *   - the bytes after the apostrophe: zero through MON-CALL-LIB (G2A to G2J), and zero in a
 *     direct call with a 16-byte descriptor over 043B bytes (probe M2U5: SYSTEM', LANE2', SYSTEM'
 *     again, each then 0 to byte 16). ADA's direct calls got bytes that are not zero there (for
 *     example LANE2'DEMO-A00'); why was not measured; zero is kept.
 *
 * The user list is USERS.JSON in the SINTRAN root (mon_config_get_user_name), the same
 * file 143B and 217B read. A name of 16 characters (no room for the apostrophe): from the
 * ND-100 (nd-lang probe M2UL) and the ND-500 (M2U6) the 16 bytes and no apostrophe. More than
 * 16: SINTRAN III refuses such a user, stopped by name.
 *
 * ND-100 form: the manual's MAC example (ND-860228.2 EN page 299), measured on lane 2 with nd-lang
 * probes MONUX and M2UL (see the ND-100 notes below): A the address of the 16 bytes, X the directory index in its left byte and the user index
 * in its right byte, the skip return on success, P+1 with the error in A. Bit 15 of X asks
 * for a remote user (T: the remote system's name); not measured, stopped by name. The
 * answers are the ND-500 ones above. The fetch and return are generated from the YAML
 * calling: block (mon_calling_gen.h); this file holds the work part.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include "mon_calling_gen.h"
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

/* The ND-500 entry the registry calls: the generated one (CALLG GetUserName, 3, ...). */
MonResult mon_214B_GetUserName(MonContext* ctx) {
    return mon_nd500_214B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_214B_GetUserName(MonContext* ctx, MonArgs_214B* a) {
    char name[64];
    size_t len, i;
    int r;

    /* Five arguments as a direct call (DEFINE-ENTRY 37000000214B), the name a descriptor of 16 bytes: the normal
     * return with 1015B in W1 and nothing written, for (0,0) and (0,11B) with remote flag 0 (nd-lang probe M2U5 on
     * lane 2, 2026-12-22) and for (0,0) with remote flag 1 and -1 (M2U7, 2026-12-23). 1015B is SINTRAN's error
     * number for "ND-500(0) error:  Wrong number of parameters in monitor call" (its 334B text, measured:
     * metadata/sintran_334b_texts_high.txt); the probes saw no error return because SINTRAN left it in W1 without
     * one. The 21B of the G probes came through MON-CALL-LIB with a 32-byte name, a form not told apart here, so a
     * five-argument call whose name is not a 16-byte descriptor still stops. */
    if (!ctx->caller_nd100 && ctx->arg_count == 5u &&
        ctx->read_word(ctx->cpu, ctx->arg_addresses[0]) == 16u)
    {
        a->UserName_len = 0u; /* nothing written */
        a->RemoteFlag =
            ctx->read_word(ctx->cpu, ctx->arg_addresses[3]); /* written back as it was */
        a->RemoteSystem_len = 0u;
        if (ctx->set_i1)
            ctx->set_i1(ctx->cpu, 01015u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Four arguments as a direct call: answered as three, the remote flag (0 or 1) neither used nor changed
     * (nd-lang probe M2U7 cases 2 and 3 on lane 2, 2026-12-23: LANE2', routine value 0, the flag after the call as
     * before; with five the flag was kept too, 1 and -1). It is written back as it was. */
    if (!ctx->caller_nd100 && ctx->arg_count == 4u)
        a->RemoteFlag = ctx->read_word(ctx->cpu, ctx->arg_addresses[3]);
    if (!ctx->caller_nd100 && ctx->arg_count != 3 && ctx->arg_count != 4)
    {
        char why[160];
        snprintf(why, sizeof why,
                 "%u arguments: only three, four and five (a 16-byte name descriptor) are measured",
                 (unsigned)ctx->arg_count);
        return gusna_stop(ctx, why);
    }
    if (ctx->caller_nd100 && (a->DirectoryIndex & 0200u)) {
        return gusna_stop(ctx, "bit 15 of X set: a remote user (COSMOS) is not measured");
    }
    mon_log(MON_LOG_DEBUG, MON_ID_214B ": IN: DirectoryIndex=%o UserIndex=%o",
            (unsigned)a->DirectoryIndex, (unsigned)a->UserIndex);

    r = mon_config_get_user_name(a->DirectoryIndex, a->UserIndex, name, sizeof name);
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
    /* SINTRAN III keeps no name longer than 16 characters: CREATE-USER refused 17 with TOO LONG
     * PARAMETER (nd-lang probe M2UL on lane 2, 2026-12-22), so such a name in USERS.JSON is not a
     * SINTRAN user. A name of exactly 16 was measured from the ND-100 (M2UL 03: the 16 bytes, no
     * apostrophe, the word after them kept), and from the ND-500 (M2U6 case 2, a direct call: the same
     * 16 bytes, the words after the area kept). */
    if (len > GUSNA_NAME_BYTES)
    {
        return gusna_stop(ctx, "a user name of more than 16 characters in USERS.JSON: SINTRAN III "
                               "refuses such a name (CREATE-USER: TOO LONG PARAMETER)");
    }

    /* The name in capitals as the user file holds it, the apostrophe, zero bytes to 16. The
     * return writes them: on the ND-500 at a descriptor's address (ADA-COMPILER-A00) or the
     * buffer itself (MON-CALL-LIB), on the ND-100 as words at A, left byte first. */
    for (i = 0; i < GUSNA_NAME_BYTES; i++) {
        uint8_t b = 0;
        if (i < len) b = (uint8_t)name[i];
        else if (i == len) b = '\'';
        if (b >= 'a' && b <= 'z') b = (uint8_t)(b - 'a' + 'A');
        a->UserName[i] = b;
    }
    /* On the ND-100 only the name and the apostrophe are written, byte by byte; the byte after
     * the apostrophe and the words after it keep what they held (nd-lang probe MONUX on lane 2,
     * docs/measurements/moncall-214b-nd100-2026-12-11.md: SYSTEM' then 377B of the 177777B fill). */
    a->UserName_len =
        ctx->caller_nd100 ? (uint32_t)(len < GUSNA_NAME_BYTES ? len + 1u : len) : GUSNA_NAME_BYTES;
    mon_log(MON_LOG_INFO, MON_ID_214B ": OUT: (%o,%o) %s'", (unsigned)a->DirectoryIndex,
            (unsigned)a->UserIndex, name);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
