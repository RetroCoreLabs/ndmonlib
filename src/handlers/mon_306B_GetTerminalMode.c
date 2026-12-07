/*
 * MON 306B (198 decimal): GetTerminalMode (GTMOD)
 *
 * Gets the terminal mode bits (bit 0 capital letters, 1 delay after return, 2 stop on full page,
 * 3 modes 8-15), as 52B TerminalMode / the TERMINAL-MODE command set them. MAC: LDT DEVNO, MON 306,
 * JMP ERROR, STA TMODE.
 *
 * From an ND-100 background program on terminal 1 (nd-lang docs/measurements/get-terminal-mode-2026-12-07.md,
 * probe GTMOA, lane 2): T 1 the skip return with the mode (10B there); T 0 and 777B back at P+1 with 33B;
 * T 200B (the line printer) with 240B; T kept each time.
 * Not measured, stopped by name: any other T, a terminal other than 1, an RT program, the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_306B_GetTerminalMode(MonContext* ctx, MonArgs_306B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL || s->terminal_no != 1u) {
        mon_request_halt(ctx, "GetTerminalMode (306B) from an RT program or on a terminal other than 1 was not measured");
        return MON_ERROR;
    }
    switch (a->DeviceNumber) {
    case 1u:
        a->TerminalMode = (uint32_t)mon_get_terminal_mode(1u) & 0xFFFFu;
        mon_set_success(ctx);
        return MON_SUCCESS;
    case 0u:
    case 0777u:
        mon_set_error(ctx, 033); /* measured: NO SUCH LOGICAL UNIT */
        return MON_ERROR;
    case 0200u:
        mon_set_error(ctx, 0240); /* measured: the line printer is not a terminal */
        return MON_ERROR;
    default:
        mon_request_halt(ctx, "GetTerminalMode (306B) of a device other than 0, 1, 200B and 777B was not measured");
        return MON_ERROR;
    }
}

/* ND-500: not measured. */
MonResult mon_306B_GetTerminalMode(MonContext* ctx) {
    mon_request_halt(ctx, "GetTerminalMode (306B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
