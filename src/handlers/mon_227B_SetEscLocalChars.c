/*
 * MON 227B (151 decimal): SetEscLocalChars (MSDAE)
 *
 * Sets the terminal's LOCAL (disconnect) and ESCAPE characters. ND-100 form, from the manual's MAC example:
 * T the logical device number, A the two characters (left byte the local character, right byte the escape
 * character). From an ND-100 background program on terminal 1: back at P+1 with A and T as loaded, for A
 * 000033B, 000433B and 000033B again; 230B after each gave what was set (nd-lang
 * docs/measurements/escape-local-chars-2026-12-07.md, probe ELOCB, lane 2). COS-CONN-TO-E02 calls it at its
 * end with T 1, A 000033B. A background program always sets its own terminal (manual). On terminal 39 the
 * same answers (nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md, ELOCB there).
 * A 066433B (local character 155B), run as LANE2: the same, 230B then gave 066433B (nd-lang probe M2EC, lane 2,
 * 2026-12-22); ERFAR-S, START-OSEBERG and UTBILDNING give that A once.
 * Not measured, stopped by name: an escape character other than 33B, a program with no terminal, an RT
 * program, the ND-500 form.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

MonResult mon_work_227B_SetEscLocalChars(MonContext* ctx, MonArgs_227B* a) {
    const MonSession* s = mon_session();
    if (s->rt_program != NULL || s->terminal_no == 0u) {
        mon_request_halt(ctx, "SetEscLocalChars (227B) from an RT program or a program with no terminal was not measured");
        return MON_ERROR;
    }
    const uint8_t local = (uint8_t)((a->Chars >> 8) & 0xFFu);
    const uint8_t esc = (uint8_t)(a->Chars & 0xFFu);
    if (esc != TERM_DEFAULT_ESCAPE_CHAR) {
        mon_request_halt(ctx, "SetEscLocalChars (227B) with an escape character other than 33B was not measured");
        return MON_ERROR;
    }
    (void)a->DeviceNo; /* a background program sets its own terminal (manual; measured T 1) */
    /* device 1 is the own terminal in the session record, on every terminal (ELOCB on terminals 1 and 39) */
    mon_set_local_char(1u, local);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_227B_SetEscLocalChars(MonContext* ctx) {
    mon_request_halt(ctx, "SetEscLocalChars (227B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
