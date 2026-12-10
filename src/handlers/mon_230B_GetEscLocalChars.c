/*
 * MON 230B (152 decimal): GetEscLocalChars (MGDAE)
 *
 * Gets the ESCAPE and LOCAL characters of the terminal: A gets the local character in the left byte
 * and the escape character in the right one (manual ND-860228.2 EN, MAC example "MON 230; STA CHAR",
 * no error return).
 *
 * From an ND-100 background program on terminal 1: back at P+1 with A 000033B (local 0, ESCAPE 33B)
 * for T 1, 0 and 200B alike, T as it was (nd-lang docs/measurements/escape-local-chars-2026-12-07.md,
 * probe ELOCA, lane 2). The escape character here is the device's (mon_get_escape_char). The local
 * character 0 is the measured one of terminal 1. On terminal 39 (a telnet terminal of the same machine)
 * the same answers (nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md, ELOCA there).
 * SINTRAN keeps both characters per terminal in the input datafield, word CESCP (-16B; left byte local,
 * right byte escape; NPL MP-P2-TAD.NPL, MP-P2-TERM-DRIV.NPL), set from the one value ZCESCP for every
 * terminal at start (PH-P2-OPPSTART.NPL). ndmonlib keeps them in the session record, device 1 being the
 * own terminal.
 * Not measured, stopped by name: a program with no terminal, an RT program, a changed escape character,
 * and the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"
#include "mon_file_table.h"

MonResult mon_work_230B_GetEscLocalChars(MonContext* ctx, MonArgs_230B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "GetEscLocalChars (230B) from an RT program was not measured");
        return MON_ERROR;
    }
    if (s->terminal_no == 0u) {
        mon_request_halt(ctx, "GetEscLocalChars (230B) from a program with no terminal was not measured");
        return MON_ERROR;
    }
    const uint8_t esc = mon_get_escape_char(1u);
    if (esc != TERM_DEFAULT_ESCAPE_CHAR) {
        mon_request_halt(ctx, "GetEscLocalChars (230B) with an escape character other than 33B was not measured");
        return MON_ERROR;
    }
    (void)a->DeviceNo; /* a background program always gets its own terminal (manual; measured T 1, 0, 200B) */
    /* the local character in the left byte: 0 as measured (ELOCA), or what 227B set (ELOCB) */
    uint8_t local = 0u;
    (void)mon_local_char_of_terminal(&local);
    a->Chars = ((uint32_t)local << 8) | (uint32_t)esc;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_230B_GetEscLocalChars(MonContext* ctx) {
    mon_request_halt(ctx, "GetEscLocalChars (230B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
