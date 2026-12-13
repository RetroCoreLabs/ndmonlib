/*
 * mon_call_line.c - one line read from the own terminal inside a monitor call (mon_call_line.h).
 *
 * MIT License - see the LICENSE file in the repository root.
 *
 * The steps are those of MONED's reading in mon_1B_InByte.c (moned_read_line), which runs the
 * same EDIT 026060B: EDIT's start (026103B-026107B: MON 4 break strategy 1 and MON 3 echo 1 on
 * the own terminal, the last line made the old line), then each typed byte through the editor,
 * what the editor prints itself through 2B on device 1 (a CR as 215B), the printing characters
 * echoed by the terminal driver (driver_echoes), the line at RETURN. What an ESCAPE does is the
 * caller's: it differs by state on lane 2 (MONED ends the program with no text; the question of a
 * 70B command printed USER BREAK AT, nd-lang docs/measurements/round23-lane2-2026-12-13.md).
 */
#include "mon_call_line.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_input.h"
#include "mon_terminal_state.h"
#include "mon_file_table.h"
#include "mon_line_edit.h"
#include <stdio.h>
#include <string.h>

static void line_off(MonSession* s) {
    s->call_line_on = false;
    s->line_edit.cut_long = false;   /* the @ prompt shares the editor: its front end sets the cut itself */
}

bool mon_call_line_on(void) {
    return mon_session()->call_line_on;
}

void mon_call_line_cancel(void) {
    line_off(mon_session());
}

int mon_call_line_read(MonContext* ctx, const char* call, char* out, size_t out_max) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    MonSession* s = mon_session();
    MonLineEdit* ed = &s->line_edit;
    if (mon_file_table_get_console() == NULL) {
        snprintf(reason, sizeof reason, "%s: a line to read from the terminal, and no console", call);
        mon_request_halt(ctx, reason);
        return MON_CALL_LINE_STOP;
    }
    if (!s->call_line_on) {
        (void)mon_set_break_strategy(1u, 1, NULL, 0u);
        (void)mon_set_echo_strategy(1u, 1, NULL);
        mon_edit_begin(ed);
        ed->driver_echoes = true;
        ed->cut_long = true;   /* CWRIT's cut at index 150, the same EDIT as MONED's and the @ prompt's */
        ed->display = mon_edit_display_type((int)mon_get_terminal_type(1u));
        s->call_line_on = true;
    }
    for (;;) {
        if (mon_tin_line_dead()) {
            line_off(s);
            snprintf(reason, sizeof reason, "%s: the line went while the terminal was read (not measured)", call);
            mon_request_halt(ctx, reason);
            return MON_CALL_LINE_STOP;
        }
        /* ESCAPE through the terminal driver's step, as MONED and 104B's wait look for it */
        if (mon_console_poll_user_break()) {
            line_off(s);
            return MON_CALL_LINE_ESCAPE;
        }
        if (!mon_tin_available()) return MON_CALL_LINE_WAIT;
        uint8_t tb = 0;
        bool tbrk = false;
        const int got = mon_tin_take(false, &tb, &tbrk);
        if (got == MON_TIN_NONE) return MON_CALL_LINE_WAIT;
        if (got == MON_TIN_ESCAPE) {
            mon_last_error_user_break();   /* as mon_console_poll_user_break notes it */
            line_off(s);
            return MON_CALL_LINE_ESCAPE;
        }
        if (got != MON_TIN_BYTE) {
            line_off(s);
            snprintf(reason, sizeof reason, "%s: the console's input ended while the terminal was read", call);
            mon_request_halt(ctx, reason);
            return MON_CALL_LINE_STOP;
        }
        const MonEditResult r = mon_edit_key(ed, tb);
        if (ed->not_measured != NULL) {
            snprintf(reason, sizeof reason, "%s: %s", call, ed->not_measured);
            line_off(s);
            mon_request_halt(ctx, reason);
            return MON_CALL_LINE_STOP;
        }
        for (size_t i = 0; i < ed->echo_len; i++) {
            const uint8_t c = (uint8_t)ed->echo[i];
            mon_terminal_put_byte(1u, c == 015 ? 0215 : c);
        }
        if (r == MON_EDIT_DONE) {
            line_off(s);
            if (ed->len + 1u > out_max) {
                snprintf(reason, sizeof reason, "%s: a line longer than the answer's buffer", call);
                mon_request_halt(ctx, reason);
                return MON_CALL_LINE_STOP;
            }
            memcpy(out, ed->text, ed->len);
            out[ed->len] = '\0';
            return MON_CALL_LINE_DONE;
        }
    }
}
