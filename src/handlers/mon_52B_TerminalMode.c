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
/* The worker MTERM, SINTRAN III VSX/500 L07 025-S3IRPIT 046535B-046713B (NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/52B-TerminalMode, bytes re-read
 * 2026-12-12), in its order:
 *   046536B-046542B  (device AND 177700B) = 100B: A 2;
 *   046543B-046551B  mode negative (JAN) or above 17B: A 201B;
 *   046577B-046643B  bit 1B -> DFLAG bit 13B, 2B -> TINFO bit 7, 4B -> SCREEN (output datafield);
 *   046645B          JMP 046660B over the FLAGB bit 5 write: bit 10B is never written;
 *   A 0, back at P+1 (no skip) on every path.
 * Lane 2 agrees for the command: TERMINAL-MODE changed only DFLAG bit 11 and TINFO bit 7 with FLAGB
 * 42B (bit 5 set) left as it was (nd-lang docs/measurements/change-datafield-terminal-lane2-2026-12-12.md),
 * and TERMINAL-MODE,N,N,N,N left 10B (terminal-mode-over-login-2026-12-12.md). */
MonResult mon_work_52B_TerminalMode(MonContext* ctx, MonArgs_52B* a) {
    const uint16_t mode = (uint16_t)a->Mode;
    if ((a->DeviceNumber & 0177700u) == 0100u) {
        a->Status = 2u;   /* MTERM 046540B-046542B */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if ((mode & 0100000u) != 0u || mode > 017u) {
        a->Status = 0201u;   /* MTERM 046545B JAN, 046546B-046551B */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (a->DeviceNumber != 1u) {
        mon_request_halt(ctx, "TerminalMode (52B) from an ND-100 program of another device than 1 was not measured");
        return MON_ERROR;
    }
    /* Bits 1B, 2B and 4B from the call; 10B as it was (MTERM 046645B) */
    mon_terminal_mode_of(1u, (mon_get_terminal_mode(1u) & 010) | (int32_t)(mode & 07u));
    a->Status = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
