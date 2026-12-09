/*
 * MON 342B (226 decimal): UELAMUFunction (ADP)
 *
 * User-environment LAMU function, an internal call of the ND-100 (manual sections 2.14 and 2.17).
 * NPL: MNADP in RP-P2-MON-ADP.NPL (NDInsight SINTRAN/NPL-SOURCE/NPL): T the function (FUNKSJON=ZTREG),
 * X the pages (NOPAGES=ZXREG), A the routine (ROUTINE=ZAREG). Before it looks at the function it
 * tests IF "FREDS" = 0 OR SGADPSIZE = 0 GO ERRIMPL: with no extra data segments in the system it
 * calls 9ERRA as an illegal monitor call and ends the program.
 *
 * What SINTRAN III VSX/500 L did from an ND-100 background program of SYSTEM (lane 2, nd-lang probes
 * MONGB (T 3) and MONGI (T 1), and UE-ST-LAMU-C01 itself; nd-lang
 * docs/measurements/moncall-334b-237b-nd100-2026-12-10.md): neither return; "ERROR 00 AT n; ILLEGAL
 * MONITOR CALL" and "342", the program ended. That is the ERRIMPL path, so every function gets it on
 * this system. No ND-500 entry: the manual marks the call ND-100 only, and it is not registered.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_illegal_call.h"

MonResult mon_work_342B_UELAMUFunction(MonContext* ctx, MonArgs_342B* a) {
    mon_log(MON_LOG_INFO, "MON 342B: from an ND-100 program, function %oB: ILLEGAL MONITOR CALL (no extra data segments), as on lane 2",
            (unsigned)a->Function);
    (void)a->Pages;
    (void)a->Routine;
    mon_nd100_illegal_monitor_call(ctx, 0342u, "UELAMUFunction (342B) from an ND-100 program: ILLEGAL MONITOR CALL, the program ends");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
