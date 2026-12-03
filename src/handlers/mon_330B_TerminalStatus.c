/*
 * MON 330B (216 decimal): TerminalStatus (TERST)
 *
 * The answers SINTRAN III VSX/500 L gave an ND-100 program (nd-lang docs/measurements/sessions-2026-12-02.md section 4, probe MONUS, lane 2):
 * a terminal with nobody logged in: only word 9 (bytes 18 and 19) is written, 177777B; one at ENTER:
 * 062B, nothing written. One with a user stops by name: the name, 1, 1, the two times and the command
 * were measured; the text after them is not understood (BUGS.md M55). A number that is no
 * terminal of the system (mon_system_set_terminals) stops by name too.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_errors.h"
#include "mon_session.h"

MonResult mon_work_330B_TerminalStatus(MonContext* ctx, MonArgs_330B* a) {
    const MonSession* t = NULL;
    for (const MonSession* o = mon_system()->sessions; o; o = o->next) {
        if ((uint32_t)o->terminal_no == (uint32_t)a->DeviceNumber) t = o;
    }
    /* A terminal of the system with no session has nobody logged in. */
    if (!t && !is_terminal((uint32_t)a->DeviceNumber)) {
        mon_request_halt(ctx, "TerminalStatus (330B) of a number that is no terminal of this SINTRAN "
                              "was not measured");
        return MON_ERROR;
    }
    if (t && t->logging_in) {
        mon_set_error(ctx, 062);
        return MON_ERROR;
    }
    if (t && t->logged_in) {
        /* Measured (nd-lang probe MONUS, lane 2, 2026-12-03): after the name, words 8 to 11 were 1, 1, the
         * CPU minutes (1 after 60 s of ND-100 CPU) and the minutes logged on (5), then a text with an apostrophe:
         * the program running at the own terminal (PMONUS), the last command at another (TIME-USED); in an
         * earlier run the console idle at @ gave only the apostrophe. What the text is, and whether ND-500
         * minutes count, is not understood. */
        mon_request_halt(ctx, "TerminalStatus (330B) of a terminal with a user: the text after the minutes is not understood");
        return MON_ERROR;
    }
    a->Buffer[18] = 0xFFu;
    a->Buffer[19] = 0xFFu;
    a->Buffer_len = 44u;   /* the other words go back as they were read */
    a->ReturnStatus = 0u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* ND-500: not measured. */
MonResult mon_330B_TerminalStatus(MonContext* ctx) {
    mon_request_halt(ctx, "TerminalStatus (330B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
