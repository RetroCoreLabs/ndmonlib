/*
 * MON 17B (15 decimal): SetTerminalType (MSTTY)
 *
 * Sets the type of a terminal. The terminal type tells SINTRAN III how to handle a particular terminal. A wrong terminal type normally distorts the screen. The function keys cannot be used.
 * 
 * - Appendix H lists the terminal types.
 * - Public background users may only set the terminal type for their own terminal. A background program must be run from user SYSTEM or RT to set the terminal type for another terminal.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [I] TerminalType (INTEGER2): input
 */

#include "mon_file_table.h"
#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"

MonResult mon_17B_SetTerminalType(MonContext* ctx) {
    /* This is SINTRAN's @SET-TERMINAL-TYPE mechanism at the MON level: MSTTY
     * writes the per-terminal type, 16B MGTTY reads it back. It used to accept
     * and ignore, so set->get did not round-trip and a program could not
     * configure its own terminal - which matters because a program that reads
     * type 0 (not set) asks the user instead. */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_17B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    uint32_t device_no = mon_file_terminal_device(mon_read_param_word(ctx, 0));
    uint32_t type      = mon_read_param_word(ctx, 1);
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "TerminalType");

    if (device_no == 0) device_no = 1;  /* own terminal */
    mon_set_terminal_type(device_no, (int32_t)type);

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_17B: T the device, A the type; the skip
 * return). Measured on SINTRAN III VSX/500 L by nd-lang probe MONPZ (lane 2): T 1 with A 166006B
 * (the A NDP-COMPILER-E gives it) skipped, and 16B then gave 166006B: all 16 bits are kept; T 1
 * with A 6 skipped, 16B then gave 6. Devices other than 0 and 1 were not measured from an
 * ND-100 program and stop by name. */
MonResult mon_work_17B_SetTerminalType(MonContext* ctx, MonArgs_17B* a) {
    if (a->DeviceNumber != 0u && mon_file_terminal_device(a->DeviceNumber) != 1u) {
        mon_request_halt(ctx, "SetTerminalType (17B) from an ND-100 program on a device other "
                              "than 0 and 1 was not measured");
        return MON_ERROR;
    }
    mon_set_terminal_type(1u, (int32_t)(a->TerminalType & 0177777u));   /* 0 is the own terminal too */
    mon_set_success(ctx);
    return MON_SUCCESS;
}
