/*
 * MON 400B (256 decimal): ErrorReturn (MACROE)
 *
 * Terminates the program and sets an error code. The error code can be tested by the commands
 * IF-ERROR-MACRO-STOP and IF-ERROR-FULL-STOP commands in the ND-500 Monitor. See the manual ND
 * Linker User Guide and Reference Manual (ND-860289) for details about macros.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_file_table.h"

/* The ND-500 entry the registry calls: the generated fetch and return (no parameters). The
 * manual gives no ND-100 form (mac: not available), and the calling: block of
 * 400B_ErrorReturn.yaml has no ND-100 part, so an ND-100 program stops by name. */
MonResult mon_400B_ErrorReturn(MonContext* ctx) {
    return mon_nd500_400B(ctx);
}

/* What SINTRAN III VSX/500 L did for a PLANC-500 program on the ND-5000 (nd-lang probe G400 on
 * lane 2, docs/measurements/moncall-400b-427b-2026-12-01.md): the program printed BEFORE, called
 * 400B, and ended there - AFTER was not printed, SINTRAN printed nothing, and the @ prompt came
 * back. The program ends as at MON 0B (that its files are closed the same way is an inference;
 * it was not measured).
 *
 * The error code the manual names is for the ND-500 Monitor's macro commands IF-ERROR-MACRO-STOP
 * and IF-ERROR-FULL-STOP. Neither the code's value nor how those commands see it was measured,
 * and no shell here runs ND-500 Monitor macros: ndmonlib BUGS.md M31. */
MonResult mon_work_400B_ErrorReturn(MonContext* ctx, MonArgs_400B* a) {
    (void)a;
    mon_log(MON_LOG_INFO, "MON 400B: IN: (none)");
    mon_end_program(ctx, "Program ended by MON 400B ErrorReturn");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
