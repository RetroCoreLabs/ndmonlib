/*
 * MON 136B (94 decimal): EnableRTStart (RTON)
 *
 * RTON RT programs cannot be started after DisableRTStart has been executed. Use EnableRTStart to do this.
 *
 * Parameters:
 *   [I] RTProgram (INTEGER): input
 *
 * The command RTON is this call (L07 command table record 052273B: "the command IS MON 136B"). Measured as the
 * command on lane 2 (nd-lang docs/measurements/operator-available-schedule-2026-12-09.md): RTON COSPO printed an
 * empty line and took RTOFF out of LIST-RT-DESCRIPTION COSPO's state line; RTON of a program that was not RTOFF
 * printed the same. Here the RT description named by its address loses MonRtProgram.rt_off; the normal return.
 * From a program the call is not measured: its registers after the call are as the manual (ND-860228.2) gives
 * them, no output. Address 0 (the calling program) and an address that is no RT description stop by name.
 */

#include "mon.h"
#include "mon_rt.h"

MonResult mon_136B_EnableRTStart(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "RTProgram");
    const unsigned address = (unsigned)mon_read_param_word(ctx, 0);
    if (address == 0u) {
        mon_request_halt(ctx, "EnableRTStart (136B) with RTProgram 0 (the calling program): not measured");
        return MON_ERROR;
    }
    MonRtProgram* p = mon_rt_by_address(address);
    if (p == NULL) {
        mon_request_halt(ctx, "EnableRTStart (136B) of an address that is no RT description: not measured");
        return MON_ERROR;
    }
    p->rt_off = 0;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
