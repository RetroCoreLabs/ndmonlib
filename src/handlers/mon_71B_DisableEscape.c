/*
 * MON 71B (57 decimal): DisableEscape (DESCF)
 *
 * The ESCAPE key on the terminal normally terminates a program. This is called user break. This monitor call disables the escape function.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): input
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of the YAML:
 * CALLG DisableEscape, 1, DeviceNumber; fewer arguments give 157B, as every generated ND-500
 * entry does - before the split 0 arguments were taken as device 1, ndmonlib BUGS.md M12).
 * The ND-100 entry (T the device; back at P+1 with A D T X as loaded, nd-lang
 * tests/moncall/golden/nd100/M71.out, devices 1, 0, 777B, 100B and 177777B on SINTRAN III
 * VSX/500 L, lane 2) is mon_nd100_71B. Both run the work part below. */
MonResult mon_71B_DisableEscape(MonContext* ctx) {
    return mon_nd500_71B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_71B_DisableEscape(MonContext* ctx, MonArgs_71B* a) {
    uint32_t device_no = a->DeviceNumber;

    /* SINTRAN III, a PLANC-500 program on the ND-5000: devices 1, 0, 777B and 100B gave the
     * normal return, -1 (37777777777B) gave 174B Illegal parameter; twice on two boots
     * (nd-lang tests/moncall M71 cases 01 to 05, BUGS.md M15). The manual: the number is
     * ignored for background programs, the own terminal is always selected. Only the
     * ND-500 can pass a number above 177777B; from an ND-100 program 177777B returned with
     * A as it was, like the other numbers. */
    if (device_no > 0177777u) {
        mon_log(MON_LOG_WARN, MON_ID_71B ": device %o above 177777B", device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }
    device_no = 1;  /* a background program: always the own terminal (the manual) */

    /* Disable the ESCAPE (user-break) key on that terminal. Sets the terminal
     * datafield's 5IESC (inhibit-escape) bit - real per-device state, so a later
     * ESCAPE will not user-break until 72B EESCF re-enables it. */
    mon_set_escape_enabled(device_no, false);

    mon_log(MON_LOG_DEBUG, MON_ID_71B ": ESCAPE disabled on device %o", device_no);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
