/*
 * MON 137B (95 decimal): DisableRTStart (RTOFF)
 *
 * Disables start of RT programs. No RT program can be started before EnableRTStart is executed.
 *
 * - RT programs in the time queue will not start. Other active RT programs are not affected.
 *
 * Parameters:
 *   [I] RTProgram (INTEGER2): input
 *
 * The command RTOFF is this call (L07 command table record 052277B: "the command IS MON 137B"). Measured as the
 * command on lane 2 (nd-lang docs/measurements/operator-available-schedule-2026-12-09.md): RTOFF COSPO printed an
 * empty line and LIST-RT-DESCRIPTION COSPO then showed RTOFF in the state line; RTOFF twice, the same. Here the
 * RT description named by its address gets MonRtProgram.rt_off; the normal return. From a program the call is not
 * measured: its registers after the call are as the manual (ND-860228.2) gives them, no output. Address 0 (the
 * calling program) and an address that is no RT description stop by name.
 */

#include "mon.h"
#include "mon_rt.h"

MonResult mon_137B_DisableRTStart(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "RTProgram");
    const unsigned address = (unsigned)mon_read_param_word(ctx, 0);
    if (address == 0u) {
        mon_request_halt(ctx, "DisableRTStart (137B) with RTProgram 0 (the calling program): not measured");
        return MON_ERROR;
    }
    MonRtProgram* p = mon_rt_by_address(address);
    if (p == NULL) {
        mon_request_halt(ctx, "DisableRTStart (137B) of an address that is no RT description: not measured");
        return MON_ERROR;
    }
    p->rt_off = 1;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
