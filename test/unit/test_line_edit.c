/*
 * test_line_edit.c - SINTRAN III's line editor EDIT 026060 / MONED 026056 (src/support/mon_line_edit.c).
 *
 * MIT License - see the LICENSE file in the repository root.
 *
 * Moved from sintranx src/tests/test_shell.c with the editor's SINTRAN part, with the owner's
 * permission. The keys are checked against their addresses in NDInsight S3CP-PARSER/EDIT.md
 * section 3 and the lane-2 measurements named at each test.
 */
#include "ndmon/mon_line_edit.h"
#include "unit/test_utils.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static MonLineEdit g_ed; /* kept off the stack */

static MonEditResult type_text(MonLineEdit *ed, const char *s)
{
    MonEditResult r = MON_EDIT_MORE;
    for (; *s != '\0'; s++)
    {
        r = mon_edit_key(ed, (unsigned char)*s);
    }
    return r;
}

static void test_line_edit_line_limit(void)
{
    mon_edit_init(&g_ed);
    mon_edit_begin(&g_ed);
    for (int i = 0; i < MON_EDIT_MAX + 10; i++)
    {
        (void)mon_edit_key(&g_ed, 'x');
    }
    check(MON_EDIT_MAX == 103, "line limit - 104 bytes with the CR: EDIT 027257 index 150 (1)"); /* 104 bytes with the CR: EDIT 027257 index 150 */
    check(g_ed.len == MON_EDIT_MAX && g_ed.text[MON_EDIT_MAX] == '\0', "line limit: a 104th typed character is not stored (2)");
    (void)mon_edit_key(&g_ed, 0x02); /* CTRL-B with no old line: BELL, nothing stored */
    check(g_ed.len == MON_EDIT_MAX, "CTRL-B with no old line: BELL, nothing stored (3)");
    check(g_ed.echo_len == 1 && g_ed.echo[0] == '\a', "CTRL-B with no old line: BELL, nothing stored (4)");
}

/* Type text then key into a fresh line whose old line is old; the echo of the LAST key. */
static const char *edit_after(const char *old, const char *text, int key, bool display)
{
    static char echo[MON_EDIT_ECHO_MAX + 1];
    mon_edit_init(&g_ed);
    g_ed.display = display;
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, old);
    (void)type_text(&g_ed, "\r");
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, text);
    (void)mon_edit_key(&g_ed, key);
    memcpy(echo, g_ed.echo, g_ed.echo_len);
    echo[g_ed.echo_len] = '\0';
    return echo;
}

/* The control keys of table 026016 not covered by a lane-2 vector, each against its address
 * (derived from the code, not measured). */
static void test_line_edit_sintran_copy_keys(void)
{
    /* CTRL-C 026176: one old character copied and printed. */
    check(strcmp(edit_after("WXYZ", "A", 003, false), "X") == 0 && strcmp(g_ed.text, "AX") == 0, "CTRL-C 026176: one old character copied and printed (5)");
    /* CTRL-B 026434 (and CTRL-S): one old character skipped, % printed. */
    check(strcmp(edit_after("WXYZ", "A", 002, false), "%") == 0 && g_ed.old_pos == 2, "CTRL-B 026434 (and CTRL-S): one old character skipped, % printed (6)");
    check(strcmp(edit_after("WXYZ", "A", 023, false), "%") == 0 && strcmp(g_ed.text, "A") == 0, "CTRL-B 026434 (and CTRL-S): one old character skipped, % printed (7)");
    /* CTRL-H 026237: the rest of the old line copied, not its CR; the line goes on. */
    check(strcmp(edit_after("WXYZ", "A", 010, false), "XYZ") == 0 && strcmp(g_ed.text, "AXYZ") == 0, "CTRL-H 026237: the rest of the old line copied, not its CR; the line goes on (8)");
    check(strcmp(edit_after("WX", "AB", 010, false), "\a") == 0, "CTRL-H 026237: the rest of the old line copied, not its CR; the line goes on - old position on the CR (9)"); /* old position on the CR */
    /* CTRL-F 026230: the rest copied, nothing printed, the line ends. */
    mon_edit_init(&g_ed);
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, "WXYZ\r");
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, "A");
    check(mon_edit_key(&g_ed, 006) == MON_EDIT_DONE && g_ed.echo_len == 0, "CTRL-F 026230: the rest copied, nothing printed, the line ends (10)");
    check(strcmp(g_ed.text, "AXYZ") == 0, "CTRL-F 026230: the rest copied, nothing printed, the line ends (11)");
    /* CTRL-L 026303: 014 stored, CR LF, the line ends. */
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, "A");
    check(mon_edit_key(&g_ed, 014) == MON_EDIT_DONE && strcmp(g_ed.text, "A\014") == 0, "CTRL-L 026303: 014 stored, CR LF, the line ends (12)");
    /* CTRL-U 026456: the old line copied to the next tab stop (stop 8: 7 characters). */
    check(strcmp(edit_after("ABCDEFGHIJ", "", 025, false), "ABCDEFG") == 0, "CTRL-U 026456: the old line copied to the next tab stop (stop 8: 7 characters) (13)");
    check(strcmp(edit_after("ABC", "", 025, false), "ABC\a") == 0, "CTRL-U 026456: the old line copied to the next tab stop (stop 8: 7 characters) - the old CR first: BELL (14)"); /* the old CR first: BELL */
}

static void test_line_edit_sintran_search_keys(void)
{
    /* CTRL-O 026311 then x: copy up to, not including, x. */
    (void)edit_after("WXYZ", "", 017, false);
    check(g_ed.pending == 017 && g_ed.echo_len == 0, "CTRL-O 026311 then x: copy up to, not including, x (15)");
    (void)mon_edit_key(&g_ed, 'y'); /* ETCI makes it Y; the driver does not echo it */
    check(strcmp(g_ed.text, "WX") == 0 && g_ed.old_pos == 2, "CTRL-O then y: WX copied, old position on Y (16)");
    /* Lane 2, @ prompt, old line ABCDEFG: CTRL-O D printed ABC and no D (nd-lang
     * docs/measurements/at-prompt-edit-lane2-2026-12-10.md section 2). */
    check(g_ed.echo_len == 2 && memcmp(g_ed.echo, "WX", 2) == 0, "CTRL-O then y: no echo of y, WX printed (17)");
    /* CTRL-Z 032: up to and including x. */
    (void)edit_after("WXYZ", "", 032, false);
    (void)mon_edit_key(&g_ed, 'Y');
    check(strcmp(g_ed.text, "WXY") == 0 && g_ed.old_pos == 3, "CTRL-Z 032: up to and including x (18)");
    /* CTRL-P 020: skip up to, not including, x; % each. CTRL-X 030: including x. */
    (void)edit_after("WXYZ", "", 020, false);
    (void)mon_edit_key(&g_ed, 'Y');
    check(g_ed.len == 0 && g_ed.old_pos == 2 && g_ed.echo_len == 2 && memcmp(g_ed.echo, "%%", 2) == 0, "CTRL-P 020: skip up to, not including, x; % each, no echo of x (lane 2: CTRL-P D gave %%%) (19)");
    (void)edit_after("WXYZ", "", 030, false);
    (void)mon_edit_key(&g_ed, 'Y');
    check(g_ed.len == 0 && g_ed.old_pos == 3 && g_ed.echo_len == 3 && memcmp(g_ed.echo, "%%%", 3) == 0, "CTRL-X 030: including x, no echo of x (lane 2: CTRL-X D gave %%%%) (20)");
    /* CTRL-Z: lane 2 CTRL-Z D on ABCDEFG printed ABCD, no D of the driver. */
    (void)edit_after("ABCDEFG", "", 032, false);
    (void)mon_edit_key(&g_ed, 'D');
    check(g_ed.echo_len == 4 && memcmp(g_ed.echo, "ABCD", 4) == 0, "CTRL-Z then D: ABCD printed, no echo of D (lane 2) (20a)");
    /* CTRL-V a: lane 2 printed A once (EDIT's TCO of the upper-case character), no a of the driver. */
    (void)edit_after("ABCDEFG", "", 026, false);
    (void)mon_edit_key(&g_ed, 'a');
    check(g_ed.echo_len == 1 && g_ed.echo[0] == 'A' && strcmp(g_ed.text, "A") == 0, "CTRL-V then a: A printed once, A stored (lane 2) (20b)");
    /* Not in the rest of the old line: BELL (SRCHO 026711). */
    (void)edit_after("WXYZ", "", 017, false);
    (void)mon_edit_key(&g_ed, 'Q');
    check(g_ed.len == 0 && g_ed.echo_len == 1 && g_ed.echo[0] == '\a', "Not in the rest of the old line: BELL (SRCHO 026711) (21)");
    /* CTRL-V 026522: x stored as it is; a control character printed & and x + 100. */
    (void)edit_after("", "A", 026, false);
    (void)mon_edit_key(&g_ed, 001);
    check(strcmp(g_ed.text, "A\001") == 0 && g_ed.echo_len == 2 && memcmp(g_ed.echo, "&A", 2) == 0, "CTRL-V 026522: x stored as it is; a control character printed & and x + 100 (22)");
}

static void test_line_edit_sintran_retype_keys(void)
{
    /* CTRL-R 026402: LF, the rest of the old line, CR LF, the new line. */
    check(strcmp(edit_after("WXYZ", "AB", 022, false), "\nYZ\r\nAB") == 0, "CTRL-R 026402: LF, the rest of the old line, CR LF, the new line (23)");
    /* CTRL-T 026443: CR LF, a space for each new character, then as CTRL-R from 026404. */
    check(strcmp(edit_after("WXYZ", "AB", 024, false), "\r\n  YZ\r\nAB") == 0, "CTRL-T 026443: CR LF, a space for each new character, then as CTRL-R from 026404 (24)");
}

static void test_line_edit_sintran_display_terminal(void)
{
    /* VDUTT 026655 set: CTRL-A, CTRL-Q and CTRL-W rub out with BS SP BS (VDUBS 026667). */
    check(strcmp(edit_after("", "XYZ", 001, true), "\b \b") == 0 && strcmp(g_ed.text, "XY") == 0, "VDUTT 026655 set: CTRL-A, CTRL-Q and CTRL-W rub out with BS SP BS (VDUBS 026667) (25)");
    check(strcmp(edit_after("", "XY", 021, true), "\b \b\b \b") == 0 && g_ed.len == 0, "VDUTT 026655 set: CTRL-A, CTRL-Q and CTRL-W rub out with BS SP BS (VDUBS 026667) (26)");
    check(strcmp(edit_after("", "A BC", 027, true), "\b \b\b \b") == 0 &&
          strcmp(g_ed.text, "A ") == 0, "VDUTT 026655 set: CTRL-A, CTRL-Q and CTRL-W rub out with BS SP BS (VDUBS 026667) (27)");
    /* Not a display terminal: CTRL-A on an empty line is BELL (026165). */
    check(strcmp(edit_after("", "", 001, false), "\a") == 0, "Not a display terminal: CTRL-A on an empty line is BELL (026165) (28)");
    check(strcmp(edit_after("", "X", 0177, false), "^") == 0 && g_ed.len == 0, "Not a display terminal: CTRL-A on an empty line is BELL (026165) - DEL 026126 (29)"); /* DEL 026126 */
    /* What makes a display terminal, lane 2 (at-prompt-edit-lane2-2026-12-10.md section 3): the
     * type word 166147B (GET-TERMINAL-TYPE -5017) gave BS SP BS; the word 103 and 0 did not. */
    check(mon_edit_display_type(-5017) && mon_edit_display_type(0166147), "VDUTT: type word 166147B is a display terminal (29a)");
    check(!mon_edit_display_type(103) && !mon_edit_display_type(0), "VDUTT: type words 103 and 0 are not display terminals (29b)");
}

/* The cut at index 150 at the @ prompt (cut_long set by the front end), as lane 2 printed it
 * (nd-lang docs/measurements/at-prompt-edit-lane2-2026-12-10.md section 1). The echo holds the
 * driver's echo of a typed character (driver_echoes false, as sintranx's @ prompt). */
static void cut_start(int xs)
{
    mon_edit_init(&g_ed);
    g_ed.cut_long = true;
    mon_edit_begin(&g_ed);
    for (int i = 0; i < xs; i++)
    {
        (void)mon_edit_key(&g_ed, 'X');
    }
}

static void test_line_edit_at_prompt_cut(void)
{
    /* A1: 104 X, X, GET-TERMINAL-TYPE , RETURN: the message before RETURN's CR LF, the command ran. */
    cut_start(105);
    check(g_ed.len == 0 && g_ed.cut_pending && g_ed.echo_len == 1 && g_ed.echo[0] == 'X', "@ cut: the 105th X echoed, the line starts again (30)");
    (void)type_text(&g_ed, "GET-TERMINAL-TYPE ,");
    check(mon_edit_key(&g_ed, '\r') == MON_EDIT_DONE && strcmp(g_ed.text, "GET-TERMINAL-TYPE ,") == 0, "@ cut A1: the line after the cut is the command (31)");
    check(g_ed.echo_len == 21 && memcmp(g_ed.echo, "\r\nTOO LONG STRING\r\n\r\n", 21) == 0, "@ cut A1: TOO LONG STRING, then RETURN's CR LF (32)");
    /* A3: 104 X then RETURN: CR LF, the message, the empty line. */
    cut_start(104);
    check(mon_edit_key(&g_ed, '\r') == MON_EDIT_DONE && g_ed.len == 0, "@ cut A3: RETURN as the 105th byte gives the empty line (33)");
    check(g_ed.echo_len == 21 && memcmp(g_ed.echo, "\r\n\r\nTOO LONG STRING\r\n", 21) == 0, "@ cut A3: CR LF, then TOO LONG STRING (34)");
    /* A6: 105 X then CTRL-A: the message, then BELL (nothing typed since the cut). */
    cut_start(105);
    (void)mon_edit_key(&g_ed, 001);
    check(g_ed.not_measured == NULL && g_ed.echo_len == 20 && memcmp(g_ed.echo, "\r\nTOO LONG STRING\r\n\a", 20) == 0, "@ cut A6: CTRL-A prints the message, then BELL (35)");
    check(mon_edit_key(&g_ed, '\r') == MON_EDIT_DONE && g_ed.len == 0 && g_ed.echo_len == 2, "@ cut A6: RETURN then gives the empty line, only CR LF (36)");
    /* C1-C4: 105 X, Y, CTRL-A: the message and ^. */
    cut_start(105);
    (void)mon_edit_key(&g_ed, 'Y');
    (void)mon_edit_key(&g_ed, 001);
    check(g_ed.len == 0 && g_ed.echo_len == 20 && memcmp(g_ed.echo, "\r\nTOO LONG STRING\r\n^", 20) == 0, "@ cut C3: Y, CTRL-A: the message and ^ (37)");
    /* C5-C8: 105 X, Y, CTRL-Q: the message and _ CR LF. */
    cut_start(105);
    (void)mon_edit_key(&g_ed, 'Y');
    (void)mon_edit_key(&g_ed, 021);
    check(g_ed.len == 0 && g_ed.echo_len == 22 && memcmp(g_ed.echo, "\r\nTOO LONG STRING\r\n_\r\n", 22) == 0, "@ cut C7: Y, CTRL-Q: the message and _ CR LF (38)");
    /* Not measured: another control key after a cut stops by name. */
    cut_start(105);
    (void)mon_edit_key(&g_ed, 003);
    check(g_ed.not_measured != NULL, "@ cut: CTRL-C after a cut is not measured, the caller stops by name (39)");
    /* Not measured: a second cut in one line, even after the message was printed. */
    cut_start(105);
    (void)mon_edit_key(&g_ed, 001);
    for (int i = 0; i < 105; i++)
    {
        (void)mon_edit_key(&g_ed, 'X');
    }
    check(g_ed.not_measured != NULL, "@ cut: a second cut in one line is not measured, the caller stops by name (40)");
}

/* backspace_deletes (a front end's choice; sintranx sets it, owner 2026-12-13): BACKSPACE (010)
 * rubs out the last character with BS SP BS instead of SINTRAN's CTRL-H (026237), which copies
 * the rest of the old line; with nothing typed it prints nothing. Off, 010 stays CTRL-H. */
static void test_line_edit_backspace_deletes(void)
{
    mon_edit_init(&g_ed);
    mon_edit_begin(&g_ed);
    (void)type_text(&g_ed, "WHO-IS-ON\r");
    mon_edit_begin(&g_ed);
    g_ed.backspace_deletes = true;
    (void)type_text(&g_ed, "WHX");
    (void)mon_edit_key(&g_ed, 010);
    check(strcmp(g_ed.text, "WH") == 0 && g_ed.len == 2, "backspace_deletes: 010 takes X off (1)");
    check(g_ed.echo_len == 3 && memcmp(g_ed.echo, "\b \b", 3) == 0, "backspace_deletes: BS SP BS echoed (2)");
    (void)type_text(&g_ed, "O\r");
    check(strcmp(g_ed.text, "WHO") == 0, "backspace_deletes: the line goes on after it (3)");
    mon_edit_begin(&g_ed);
    (void)mon_edit_key(&g_ed, 010);
    check(g_ed.len == 0 && g_ed.echo_len == 0, "backspace_deletes: nothing typed, nothing printed (4)");
    g_ed.backspace_deletes = false;
    (void)mon_edit_key(&g_ed, 010);
    check(strcmp(g_ed.text, "WHO") == 0, "backspace_deletes off: 010 is CTRL-H, the rest of the old line (5)");
}

int main(void)
{
    test_line_edit_at_prompt_cut();
    test_line_edit_line_limit();
    test_line_edit_sintran_copy_keys();
    test_line_edit_sintran_search_keys();
    test_line_edit_sintran_retype_keys();
    test_line_edit_sintran_display_terminal();
    test_line_edit_backspace_deletes();
    return test_finish("line_edit");
}
