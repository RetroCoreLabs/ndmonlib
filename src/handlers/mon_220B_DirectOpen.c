/*
 * MON 220B (144 decimal): DirectOpen (DOPEN)
 *
 * Opens a file. For public users this monitor call is identical to OpenFile (50B); user SYSTEM
 * and user RT are given the same access rights as the owner of a file (ND-860228.2 EN).
 *
 * Parameters (the same as 50B):
 *   [O] FileNumber (INTEGER2), [I] AccessCode (INTEGER2), [I] FileName (STRING),
 *   [I] FileType (STRING)
 *
 * Measured on SINTRAN III VSX/500 L (nd-lang probe G220 on lane 2, user LANE2, a PLANC-500
 * program, 2026-12-01): 220B answered exactly as 50B. G503D:DATA access 1 and access 0 gave
 * 101B, NOSUCHX:DATA 056B with FileNumber not written, TERMINAL:SYMB access 2 gave 1, and the
 * same file opened twice with access 1 gave 101B then 102B (as 50B, nd-lang probe G5DA). So the
 * call goes through the 50B path: the same argument fetch (the CALLG list has the same four
 * parameters) and the same work in the file layer.
 *
 * Not measured, stopped by name: the call from an ND-100 program, and the users SYSTEM and RT
 * (the owner's rights, which 50B does not give).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include <string.h>

MonResult mon_220B_DirectOpen(MonContext* ctx) {
    if (ctx->caller_nd100) {
        mon_request_halt(ctx, "DirectOpen (220B) from an ND-100 program was not measured on SINTRAN III");
        return MON_ERROR;
    }
    const char* user = mon_config_get_current_user();
    if (user && (strcmp(user, "SYSTEM") == 0 || strcmp(user, "RT") == 0)) {
        mon_request_halt(ctx, "DirectOpen (220B) for user SYSTEM or RT (the owner's access rights) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    return mon_nd500_50B(ctx);
}
