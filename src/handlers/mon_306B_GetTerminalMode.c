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
 * From the telnet terminal 39 (47B) and from terminal 1 (nd-lang
 * docs/measurements/get-terminal-mode-other-terminal-2026-12-12.md, probe GTMOB, lane 2, terminal 1 set to
 * TERMINAL-MODE,Y,Y,Y,Y = 17B first): T 1 gives the mode of the caller's OWN terminal (10B on terminal 39, 17B on
 * terminal 1); T 47B gives terminal 39's mode from either terminal (10B), with the skip return, also while nobody
 * was logged in on 39; T 50B and T 0 give 33B at P+1 from both.
 * Not measured, stopped by name: any other T, a terminal nobody uses (its start mode, 10B on lane 2, is not kept
 * here), an RT program, the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_306B_GetTerminalMode(MonContext* ctx, MonArgs_306B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "GetTerminalMode (306B) from an RT program was not measured");
        return MON_ERROR;
    }
    if (a->DeviceNumber != 1u && mon_is_other_terminal(a->DeviceNumber)) {
        int32_t mode = 0;
        const int got = mon_terminal_mode_other(a->DeviceNumber, &mode);
        if (got == 1) {
            a->TerminalMode = (uint32_t)mode & 0xFFFFu;   /* GTMOB: 47B from terminal 1 */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (got == 0) {
            mon_request_halt(ctx, "GetTerminalMode (306B) of a terminal nobody uses: its start mode (10B on SINTRAN III) is not kept");
            return MON_ERROR;
        }
    }
    /* T the caller's own terminal number: its own mode, as T 1 (GTMOB: 47B on terminal 39) */
    const uint32_t dev = a->DeviceNumber == s->terminal_no ? 1u : a->DeviceNumber;
    switch (dev) {
    case 1u:
        a->TerminalMode = (uint32_t)mon_get_terminal_mode(1u) & 0xFFFFu;
        mon_set_success(ctx);
        return MON_SUCCESS;
    case 0u:
    case 050u: /* measured on lane 2 (GTMOB) from terminals 1 and 39 */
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
