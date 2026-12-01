/*
 * MON 30B [GETRT/GetOwnRTAddress]
 *
 * Gets the address of the calling program's RT description. Background programs get the RT
 * description address of the RT program which controls the terminal (manual, ND-860228.2 EN).
 *
 *   [O] RTDescrAddress (INTEGER): A on the ND-100, W1 and the first argument on the ND-500.
 *
 * The programs of the shells are background programs on a terminal, so the answer is the
 * address of the terminal's background RT program, held in the session's record
 * (mon_session.h, mon_session_rt): BAK01 = 023337B for terminal 1. Measured on lane 2
 * (SINTRAN III VSX/500 L on nd100x), 2026-12-01:
 *   - ND-100 program on terminal 1 (nd-lang probe MONRB): A 023337B; D, T and X 0 after the
 *     call, whatever they held before (loaded 1111, 2222, 3333);
 *   - ND-500 program on terminal 1 (nd-lang probe G30R): normal return, ERRCODE 0, 023337B;
 *   - L07 SYMBOL-2-LIST: BAK01=023337.
 * No RT description is written into the program's memory: SINTRAN III keeps it in its own
 * ND-100 memory, and the program only gets the number.
 *
 * A session on a terminal whose BAKnn address is not known stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

#include <stdio.h>

/* The ND-500 entry the registry calls: the generated one (CALLG GetOwnRTAddress, 0). */
MonResult mon_30B_GetOwnRTAddress(MonContext* ctx) {
    return mon_nd500_30B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_30B_GetOwnRTAddress(MonContext* ctx, MonArgs_30B* a) {
    MonSession* s = mon_session();
    const MonRtDescription* rt = mon_session_rt(s);
    if (rt == NULL) {
        static char why[160];
        snprintf(why, sizeof why,
                 "30B GetOwnRTAddress: the address of the background RT program of terminal %u "
                 "is not known (only BAK01 of terminal 1 was measured)",
                 (unsigned)s->terminal_no);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->RTDescrAddress = rt->address;
    a->RegD = 0u;   /* MONRB: D, T and X were 0 after the call */
    a->RegT = 0u;
    a->RegX = 0u;
    mon_log(MON_LOG_DEBUG, "30B: OUT: RTDescrAddress=%06o (%s)", (unsigned)rt->address, rt->name);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
