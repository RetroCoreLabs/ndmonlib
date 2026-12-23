/*
 * MON 332B (218 decimal): TerminalLineInfo (TREPP)
 *
 * Gets information about a terminal line, or lets programs continue in spite of errors on it:
 * function 0 off, 1 on, 2 the line information (manual ND-860228.2 EN; MAC example: LDT LDN, LDA FUNC,
 * MON 332, error return "STA STAT", normal return "STA LINFO").
 *
 * From an ND-100 background program on terminal 1 with T 1: functions 1, 2, 0 and 2 again the skip
 * return with A 0 (the line information is 0 with continue on and off); function 3 back at P+1 with
 * 201B; T as it was (nd-lang docs/measurements/terminal-line-info-2026-12-07.md, probe TLINA, lane 2).
 * The same four answers from a background program on a telnet terminal (terminal 39 of the nd100x terminal
 * server), T 1 (nd-lang docs/measurements/terminal-line-info-telnet-2026-12-11.md, probe TLINA, lane 2).
 * Functions 0 and 1 are kept (mon_set_continue_after_errors); what they change was not measured.
 * The own terminal by its logical device number answers as T 1 (probe M2TL, terminal 47B).
 * Not measured, stopped by name: a function code above 3 or negative, a device other than 1 and the own terminal, a program
 * with no terminal, an RT program, and the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_332B_TerminalLineInfo(MonContext* ctx, MonArgs_332B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "TerminalLineInfo (332B) from an RT program was not measured");
        return MON_ERROR;
    }
    if (s->terminal_no == 0u) {
        mon_request_halt(ctx, "TerminalLineInfo (332B) from a program with no terminal was not measured");
        return MON_ERROR;
    }
    /* The own terminal by its logical device number answers as T 1: nd-lang probe M2TL (lane 2, SYSTEM on the telnet
     * terminal 39, 2026-12-23): functions 1, 2, 0, 2 with T 47B the skip with A 0, T kept (SNA-3270-SW-C032 passes
     * its own number). Another terminal (44B) gave P+1 with 5B, one case only, so it stops by name. Device 0 was not
     * measured. */
    if (a->DeviceNo != 1u && a->DeviceNo != s->terminal_no)
    {
        mon_request_halt(ctx, "TerminalLineInfo (332B) of a device other than 1 and the own "
                              "terminal was not measured");
        return MON_ERROR;
    }
    switch (a->FunctionCode) {
    case 0u:
    case 1u:
        mon_set_continue_after_errors(1u, a->FunctionCode == 1u);
        a->ReturnInfo = 0u;
        break;
    case 2u:
        a->ReturnInfo = 0u; /* measured on terminal 1 with continue on and off */
        break;
    case 3u:
        mon_set_error(ctx, 0201); /* measured: P+1, 201B */
        return MON_ERROR;
    default:
        mon_request_halt(ctx, "TerminalLineInfo (332B) with a function code other than 0 to 3 was not measured");
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_332B_TerminalLineInfo(MonContext* ctx) {
    mon_request_halt(ctx, "TerminalLineInfo (332B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
