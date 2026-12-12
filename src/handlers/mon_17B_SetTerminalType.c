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

#include <string.h>

#include "mon_file_table.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"

/* 17B of another device than the own terminal. ND-100 (nd-lang probe MONTW, lane 2): 25B for every other user than
 * SYSTEM; by SYSTEM a terminal is set (16B gave the type back, GET-TERMINAL-TYPE too), a number that is no terminal is
 * 33B, a file number 2. ND-500 (GTNS, GTNX): the same with 1003B for every error. By name, not measured: user RT, and a terminal nobody
 * uses by SYSTEM is kept (below). */
static MonResult set_other(MonContext* ctx, uint32_t device_no, uint32_t type) {
    const char* user = mon_session()->user;
    if (strcmp(user, "RT") == 0) {
        mon_request_halt(ctx, "SetTerminalType (17B) by user RT on another device than the own terminal was not measured");
        return MON_ERROR;
    }
    if (strcmp(user, "SYSTEM") != 0) {
        mon_set_error(ctx, ctx->caller_nd100 ? MON_ERR_NOT_AUTHORIZED : MON_ERR_ND500_MON_CALL_ERROR);
        return MON_ERROR;
    }
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->terminal_no == device_no) {
            (void)mon_terminal_type_of_set(device_no, (int32_t)type);
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    /* A terminal nobody uses: SINTRAN III VSX/500 L took it and 16B of it gave the type back (nd-lang probe
     * GTPA). The type stays when a session comes there and logs in (commands TTF2, probe GTPD: the command
     * form, terminal 39); GTPB's 0 after a log-in on terminal 48 is not explained (ndmonlib BUGS M125). */
    if (is_terminal(device_no) && mon_terminal_type_free_set(device_no, (int32_t)type)) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (!ctx->caller_nd100) {
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);
        return MON_ERROR;
    }
    mon_set_error(ctx, device_no >= FILE_NUMBER_MIN && device_no <= FILE_NUMBER_MAX ? MON_ERR_BAD_FILE_NUMBER
                                                                                  : MON_ERR_NO_SUCH_LOGICAL_UNIT);
    return MON_ERROR;
}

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

    /* nd-lang probe GTNS (user LANE2, at the console and at 47B): a device or a type of more than 16 bits (-1,
     * 200000B): 174B; another terminal, a number with no device, a file number: 1003B, nothing set; 0, 1 and the own
     * number are the own terminal; type 177777B is kept and 16B gives it back. Until 2026-12-02 every number was
     * taken, and the type kept under it. */
    if (device_no > 0177777u || type > 0177777u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);       /* 174B */
        return MON_ERROR;
    }
    if (device_no > 1u) return set_other(ctx, device_no, type);
    mon_set_terminal_type(1u, (int32_t)type);

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_17B: T the device, A the type; the skip
 * return). Measured on SINTRAN III VSX/500 L by nd-lang probe MONPZ (lane 2): T 1 with A 166006B
 * (the A NDP-COMPILER-E gives it) skipped, and 16B then gave 166006B: all 16 bits are kept; T 1
 * with A 6 skipped, 16B then gave 6. */
MonResult mon_work_17B_SetTerminalType(MonContext* ctx, MonArgs_17B* a) {
    if (a->DeviceNumber != 0u && mon_file_terminal_device(a->DeviceNumber) != 1u) {
        return set_other(ctx, a->DeviceNumber, a->TerminalType & 0177777u);
    }
    mon_set_terminal_type(1u, (int32_t)(a->TerminalType & 0177777u));   /* 0 is the own terminal too */
    mon_set_success(ctx);
    return MON_SUCCESS;
}
