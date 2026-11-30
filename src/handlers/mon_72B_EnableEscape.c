/*
 * MON 72B (58 decimal): EnableEscape (EESCF)
 *
 * Enables the ESCAPE key on the terminal. The ESCAPE key normally terminates a program. This is called user break. You can disable this key with DisableEscape. To enable it again you should use EnableEscape.
 * 
 * - The escape function is enabled when you log out.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"

MonResult mon_72B_EnableEscape(MonContext* ctx) {
    uint32_t device_no = (ctx->arg_count >= 1) ? mon_read_param_word(ctx, 0) : 1;
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    /* SINTRAN III, a PLANC-500 program on the ND-5000: devices 1, 0, 777B and 100B gave the
     * normal return, -1 (37777777777B) gave 174B Illegal parameter; twice on two boots
     * (nd-lang tests/moncall M72 cases 01 to 05, BUGS.md M15). The manual: the number is
     * ignored for background programs, the own terminal is always selected. Only the
     * ND-500 can pass a number above 177777B; from an ND-100 program 177777B returned with
     * A as it was, like the other numbers. */
    if (device_no > 0177777u) {
        mon_log(MON_LOG_WARN, MON_ID_72B ": device %o above 177777B", device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }
    device_no = 1;  /* a background program: always the own terminal (the manual) */

    /* Enable the ESCAPE (user-break) key - inverse of 71B DESCF. Clears the
     * terminal datafield's 5IESC bit so ESCAPE resumes user-breaking. */
    mon_set_escape_enabled(device_no, true);

    mon_log(MON_LOG_DEBUG, MON_ID_72B ": ESCAPE enabled on device %o", device_no);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
