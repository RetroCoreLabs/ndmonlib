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
 */

#include "mon.h"
#include "mon_log.h"

/* Not implemented (registered MON_STATUS_NOT_IMPLEMENTED in mon_registry.c, so the
 * dispatcher stops the call by name and this body is not reached from it). This handler
 * wrote the current user name, upper-cased and blank-padded to 16 characters, with
 * RemoteFlag 0, for any (DirectoryIndex, UserIndex) - an answer nothing measured: no form
 * from a PLANC-500 program named a user under SINTRAN III (nd-lang probes MC22 to MC25) and
 * the ND Linker made no 214B call in the links traced under nd500x (nd-lang
 * docs/measurements/moncalls-m7-122b-214b-2026-11-30.md; BUGS.md M3). The body says the
 * same as the registry: an error, no success path. */
MonResult mon_214B_GetUserName(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 1, "DirectoryIndex");
    MON_LOG_IN_WORD(ctx, 2, "UserIndex");
    mon_log(MON_LOG_WARN, MON_ID_214B ": not implemented (no measured answer, BUGS.md M3)");
    mon_set_error(ctx, -1);
    return MON_ERROR;
}
