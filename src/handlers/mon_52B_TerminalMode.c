/*
 * MON 52B (42 decimal): TerminalMode (TERMO)
 *
 * Selects various terminal functions (SINTRAN III Monitor Calls manual):
 *   Bit 0: Convert input to capital letters
 *   Bit 1: Delay after carriage return
 *   Bit 2: Stop output on full page
 *   Bit 3: Automatic logout if the line to the terminal is broken
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): logical device number, 1 = own terminal
 *   [I] Mode (INTEGER): terminal mode bits (0-15)
 *
 * The capital letters are in force from the next byte typed (mon_terminal_in_byte), at another
 * terminal too: after 52B mode 1 of terminal 47B by a program at the console, abc typed there came out
 * as ABC; and of 60B with nobody there, after the log-in (nd-lang probe GTOT, lane 2). The host console
 * has no page length, CR delay or modem line: bits 1 to 3 are kept and change nothing.
 */

#include "mon_file_table.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

MonResult mon_52B_TerminalMode(MonContext* ctx) {
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_52B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    uint32_t device_no = mon_file_terminal_device(mon_read_param_word(ctx, 0));
    uint32_t mode      = mon_read_param_word(ctx, 1);
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "Mode");

    if (device_no == 2u) {
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);   /* 1003B, nd-lang probe GTNX */
        return MON_ERROR;
    }
    if (device_no == 0) device_no = 1;  /* own terminal */
    if (mon_is_other_terminal(device_no) || device_no == 1u) {
        mon_terminal_mode_of(device_no, (int32_t)mode);   /* also another terminal's, whoever asks (GTOT) */
    } else {
        mon_set_terminal_mode(device_no, (int32_t)mode);
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_52B: A the address of the list of the
 * device's and the mode's addresses, back at P+1 with the status in A). Measured from an ND-100
 * program at 47B (nd-lang probe MONOV, lane 2): device 1, modes 1 and 0, A 0, the capital letters
 * in force for the next byte typed. Any other device from an ND-100 program was not measured. */
MonResult mon_work_52B_TerminalMode(MonContext* ctx, MonArgs_52B* a) {
    if (a->DeviceNumber != 1u) {
        mon_request_halt(ctx, "TerminalMode (52B) from an ND-100 program of another device than 1 was not measured");
        return MON_ERROR;
    }
    mon_terminal_mode_of(1u, (int32_t)a->Mode);
    a->Status = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
