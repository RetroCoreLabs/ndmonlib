/*
 * mon_line_edit.c - SINTRAN III's terminal line editor, EDIT 026060 / MONED 026056 (see
 * mon_line_edit.h).
 *
 * MIT License - see the LICENSE file in the repository root.
 *
 * Moved from sintranx src/shell/line_editor.c (the SINTRAN part), with the owner's permission.
 *
 * The SINTRAN part is a port of S3IMED EDIT 026060 (SINTRAN III VSX/500 L). Every address
 * below is octal and names the word in the carved segment 041-S3IMED (NDInsight
 * tools/sintran-segment-carver versions/L-VSX-500/re/segments-ref/041-S3IMED/041-S3IMED.asm);
 * the helper names are the segment's own symbols. The routines EDIT calls, as ported here:
 *   CREAD 027222 / CWRIT 027245  read / store new[B-145++]       -> text[len]
 *   OREAD 027227                 read old[B-144++]               -> oread()
 *   GETOL 026677                 OREAD, but stay on the old CR   -> getol()
 *   BACK  027314                 B-145 -= 1 when not 0           -> back()
 *   SRCHO 026711                 look for B-200 in the old line from B-144, not moving it;
 *                                not found (CR first): BELL      -> srcho()
 *   VDUTT 026655                 1 for a display terminal        -> ed->display
 *   VDUBS 026667                 print BS SP BS                  -> vdubs()
 *   TCO 026777, CRLF 026750      print a byte, print CR LF       -> put(), crlf()
 *   BELL 026122                  print 007, back to the loop     -> bell()
 *   ETCI 027127                  read a key: 7 bits, a-} to A-], CR prints CR LF -> etci()
 */
#include "ndmon/mon_line_edit.h"

#include <stdint.h>
#include <string.h>


#define KEY_CR  015
#define KEY_LF  012
#define KEY_BS  010
#define KEY_TAB 011
#define KEY_DEL 0177

/* The tab stops of TAB and CTRL-U: the words at 026003-026013, read through the other page
 * table (BSET ZRO SSPTM 026261); the carve's values. A 0 ends the list (BELL). The search reads
 * at most 10 words (SAT 12, 026256). */
static const uint8_t TAB_STOPS[10] = {010, 016, 036, 050, 062, 074, 0106, 0120, 0, 0};

/* ---- output ---------------------------------------------------------------------------- */

static void put(MonLineEdit *ed, char c)
{
    if (ed->echo_len < MON_EDIT_ECHO_MAX)
    {
        ed->echo[ed->echo_len] = c;
        ed->echo_len++;
    }
}

static void crlf(MonLineEdit *ed) /* CRLF 026750 */
{
    put(ed, '\r');
    put(ed, '\n');
}

static void vdubs(MonLineEdit *ed) /* VDUBS 026667 */
{
    put(ed, '\b');
    put(ed, ' ');
    put(ed, '\b');
}

static MonEditResult bell(MonLineEdit *ed) /* BELL 026122: SAA 7, TCO */
{
    put(ed, 007);
    return MON_EDIT_MORE;
}

/* The terminal driver's echo of a key EDIT reads with MON 1 (ETCI 027152). Inferred from the
 * lane-2 vectors V2 and V4 (TEST-VECTORS.md): a printing character is echoed as typed (lower
 * case stays lower case), a control character is not (CTRL-A shows only EDIT's own ^). How the
 * driver's echo is set (MON 3 026106 with the A MON 4 left) is not read. */
static void driver_echo(MonLineEdit *ed, int c)
{
    if (!ed->driver_echoes && c >= 040 && c < 0177)
    {
        put(ed, (char)c);
    }
}

/* ---- the two buffers ------------------------------------------------------------------- */

static int oread(MonLineEdit *ed) /* OREAD 027227 */
{
    const int c = (ed->old_pos < ed->old_len) ? (unsigned char)ed->old[ed->old_pos] : KEY_CR;
    if (ed->old_pos <= ed->old_len)
    {
        ed->old_pos++;
    }
    return c;
}

static int getol(MonLineEdit *ed) /* GETOL 026677: OREAD; on the CR, B-144 back by one */
{
    const int c = oread(ed);
    if (c == KEY_CR)
    {
        ed->old_pos--;
    }
    return c;
}

/* CWRIT 027245 at the end of the line. With cut_long (MONED, and the @ prompt when its front end
 * sets it) the line holds MON_EDIT_CUT bytes and the cut at index 150 (027257) is made by
 * sintran_key and cut_return, the measured cases (MONED and the @ prompt alike on lane 2). Without
 * it a byte past MON_EDIT_MAX is refused (sintranx's @ prompt until it sets cut_long, sintranx
 * BUGS.md S65). */
static void cwrit(MonLineEdit *ed, int c)
{
    if (ed->cut_long)
    {
        /* Only a typed character (sintran_key) and RETURN reaching index 150 were measured;
         * a key that stores more than one byte (CTRL-C, CTRL-D, TAB, ...) reaching it was not. */
        if (ed->len >= MON_EDIT_CUT)
        {
            ed->not_measured = "EDIT: a control key stored a byte at index 150B (TOO LONG STRING), not measured";
            return;
        }
        ed->text[ed->len] = (char)c;
        ed->len++;
        ed->text[ed->len] = '\0';
        ed->pos = ed->len;
        return;
    }
    if (ed->len >= MON_EDIT_MAX)
    {
        return;
    }
    ed->text[ed->len] = (char)c;
    ed->len++;
    ed->text[ed->len] = '\0';
    ed->pos = ed->len;
}

static void back(MonLineEdit *ed) /* BACK 027314 */
{
    if (ed->len > 0)
    {
        ed->len--;
        ed->text[ed->len] = '\0';
    }
    ed->pos = ed->len;
}

/* SRCHO 026711: is x in the old line from B-144 on (B-144 not moved)? The CR ends the search,
 * after it is compared, so x = CR is found at the CR. */
static bool srcho(const MonLineEdit *ed, int x)
{
    for (size_t i = ed->old_pos; i <= ed->old_len; i++)
    {
        const int c = (i < ed->old_len) ? (unsigned char)ed->old[i] : KEY_CR;
        if (c == x)
        {
            return true;
        }
        if (c == KEY_CR)
        {
            return false;
        }
    }
    return false;
}

/* ETCI 027157-027204 on a key already read: 7 bits; a-} to A-] unless both lower-case bits are
 * set (027160-027176); the driver's echo when with_echo; CR prints CR LF (027200).
 * The character read after CTRL-O, -P, -V, -X or -Z gets no echo from the terminal driver: on lane 2
 * at the @ prompt (old line ABCDEFG) CTRL-O D printed only ABC, CTRL-P D %%%, CTRL-X D %%%%, CTRL-Z D
 * ABCD, CTRL-V a A and CTRL-V CTRL-B &B (nd-lang docs/measurements/at-prompt-edit-lane2-2026-12-10.md
 * section 2). How the driver's echo is switched off for it (027127-027156) is not read. */
static int etci(MonLineEdit *ed, int key, bool with_echo)
{
    int c = key & 0177;
    if (with_echo)
    {
        driver_echo(ed, c);
    }
    if (!ed->keep_lower && c >= 0141 && c <= 0175)
    {
        c -= 040;
    }
    if (c == KEY_CR)
    {
        crlf(ed);
    }
    return c;
}

/* The stop search of TAB (026255-026272) and CTRL-U (026456-026474): how many columns to the
 * first stop with stop - 1 - B-145 >= 0; -1 when the list ends first (BELL). The copy loops run
 * X from minus that count up with JNC (026301, 026505), so they run once even for 0. */
static int to_next_stop(const MonLineEdit *ed)
{
    for (size_t i = 0; i < sizeof TAB_STOPS; i++)
    {
        if (TAB_STOPS[i] == 0)
        {
            return -1;
        }
        const int n = (int)TAB_STOPS[i] - 1 - (int)ed->len;
        if (n >= 0)
        {
            return (n == 0) ? 1 : n;
        }
    }
    return -1;
}

/* CTRL-R from 026404 (CTRL-T joins here): the rest of the old line, CR LF, the new line. The
 * old position does not move. */
static void retype_from_old(MonLineEdit *ed)
{
    for (size_t i = ed->old_pos; i < ed->old_len && i <= 0177; i++)
    {
        put(ed, ed->old[i]);
    }
    crlf(ed);
    for (size_t i = 0; i < ed->len; i++)
    {
        put(ed, ed->text[i]);
    }
}

/* ---- the control keys: table 026016 ----------------------------------------------------- */

static MonEditResult key_ctrl_a(MonLineEdit *ed) /* 026164 (also DEL, 026126) */
{
    if (ed->len == 0)
    {
        return bell(ed);
    }
    back(ed);
    if (ed->display)
    {
        vdubs(ed);
    }
    else
    {
        put(ed, '^'); /* 136, 026173 */
    }
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_b(MonLineEdit *ed) /* 026434, also CTRL-S: skip one old character */
{
    if (getol(ed) == KEY_CR)
    {
        return bell(ed);
    }
    put(ed, '%'); /* 045, 026440 */
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_c(MonLineEdit *ed) /* 026176: copy one old character */
{
    const int c = getol(ed);
    if (c == KEY_CR)
    {
        return bell(ed);
    }
    cwrit(ed, c);
    put(ed, (char)c);
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_d(MonLineEdit *ed) /* 026205: copy the rest, end the line */
{
    for (;;)
    {
        const int c = oread(ed);
        if (c == KEY_CR)
        {
            crlf(ed); /* the CR is stored (026206) and ends the line (026215 -> 026150) */
            return MON_EDIT_DONE;
        }
        cwrit(ed, c);
        put(ed, (char)c);
    }
}

static MonEditResult key_ctrl_e(MonLineEdit *ed) /* 026216: insert mode on < / off > */
{
    ed->insert = !ed->insert;
    put(ed, ed->insert ? '<' : '>'); /* 074 / 076 */
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_f(MonLineEdit *ed) /* 026230: copy the rest, nothing printed, end */
{
    for (;;)
    {
        const int c = oread(ed);
        if (c == KEY_CR)
        {
            return MON_EDIT_DONE;
        }
        cwrit(ed, c);
    }
}

static MonEditResult key_ctrl_h(MonLineEdit *ed) /* 026237: copy the rest, not the CR; line goes on */
{
    const int first = (ed->old_pos < ed->old_len) ? (unsigned char)ed->old[ed->old_pos] : KEY_CR;
    if (first == KEY_CR)
    {
        return bell(ed);
    }
    for (int c = getol(ed); c != KEY_CR; c = getol(ed))
    {
        cwrit(ed, c);
        put(ed, (char)c);
    }
    return MON_EDIT_MORE;
}

static MonEditResult key_tab(MonLineEdit *ed) /* 026255: spaces to the next stop */
{
    const int n = to_next_stop(ed);
    if (n < 0)
    {
        return bell(ed);
    }
    for (int i = 0; i < n; i++)
    {
        (void)getol(ed);
        cwrit(ed, ' ');
        put(ed, ' ');
    }
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_l(MonLineEdit *ed) /* 026303: store 014, CR LF, store CR, end */
{
    cwrit(ed, 014);
    crlf(ed);
    return MON_EDIT_DONE;
}

static MonEditResult key_ctrl_q(MonLineEdit *ed) /* 026360, also CTRL-K: delete the whole line */
{
    ed->old_pos = 0;
    if (ed->len == 0)
    {
        return bell(ed);
    }
    if (ed->display)
    {
        while (ed->len > 0)
        {
            vdubs(ed);
            back(ed);
        }
        return MON_EDIT_MORE;
    }
    ed->len = 0;
    ed->pos = 0;
    ed->text[0] = 0;
    put(ed, '_'); /* 137, 026376 */
    crlf(ed);
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_r(MonLineEdit *ed) /* 026402: LF, then as from 026404 */
{
    put(ed, '\n');
    retype_from_old(ed);
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_t(MonLineEdit *ed) /* 026443: CR LF, B-145 spaces, then 026404 */
{
    crlf(ed);
    for (size_t i = 0; i < ed->len; i++)
    {
        put(ed, ' ');
    }
    retype_from_old(ed);
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_u(MonLineEdit *ed) /* 026456: copy the old line to the next stop */
{
    const int n = to_next_stop(ed);
    if (n < 0)
    {
        return bell(ed);
    }
    for (int i = 0; i < n; i++)
    {
        const int c = getol(ed);
        if (c == KEY_CR)
        {
            return bell(ed); /* 026502 */
        }
        cwrit(ed, c);
        put(ed, (char)c);
    }
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_w(MonLineEdit *ed) /* 026540: delete the word before */
{
    /* 026540-026554: spaces at the end go first; reaching the start rings the BELL. CREAD after
     * BACK reads the last character without moving B-145. */
    for (;;)
    {
        if (ed->len == 0)
        {
            return bell(ed);
        }
        if (ed->text[ed->len - 1] != ' ')
        {
            break;
        }
        back(ed);
        if (ed->display)
        {
            vdubs(ed);
        }
    }
    /* 026555-026570: then the word, back to the space before it, which stays. */
    while (ed->len > 0 && ed->text[ed->len - 1] != ' ')
    {
        back(ed);
        if (ed->display)
        {
            vdubs(ed);
        }
    }
    if (!ed->display)
    {
        put(ed, '\\'); /* 134, 026573 */
    }
    return MON_EDIT_MORE;
}

static MonEditResult key_ctrl_y(MonLineEdit *ed) /* 026612: finish into the old line, start again */
{
    for (int c = getol(ed); c != KEY_CR; c = getol(ed))
    {
        cwrit(ed, c);
    }
    crlf(ed);
    ed->insert = false;
    /* 026107-026120: the new line is copied into the old buffer up to its CR; both positions 0. */
    memcpy(ed->old, ed->text, ed->len);
    ed->old_len = ed->len;
    ed->old_pos = 0;
    ed->len = 0;
    ed->pos = 0;
    ed->text[0] = '\0';
    return MON_EDIT_MORE;
}

/* The keys that read one more character with ETCI: CTRL-O 026311, CTRL-P 026342, CTRL-V
 * 026522, CTRL-X 026576, CTRL-Z 026623. x is that character. */
static MonEditResult key_with_char(MonLineEdit *ed, int key, int x)
{
    if (key == 026) /* CTRL-V: store x as it is; x < 040 printed & and x + 100 */
    {
        if (x >= 040)
        {
            put(ed, (char)x);
        }
        else
        {
            put(ed, '&');
            put(ed, (char)(x + 0100));
        }
        cwrit(ed, x); /* 026537 -> 026143: as a typed character, GETOL in overwrite mode */
        if (!ed->insert)
        {
            (void)getol(ed);
        }
        return MON_EDIT_MORE;
    }
    if (!srcho(ed, x))
    {
        return bell(ed);
    }
    for (;;)
    {
        const int c = oread(ed);
        switch (key)
        {
        case 017: /* CTRL-O: copy up to, not including, x */
            if (c == x)
            {
                ed->old_pos--;
                return MON_EDIT_MORE;
            }
            cwrit(ed, c);
            put(ed, (char)c);
            break;
        case 020: /* CTRL-P: skip up to, not including, x; % for each */
            if (c == x)
            {
                ed->old_pos--;
                return MON_EDIT_MORE;
            }
            put(ed, '%');
            break;
        case 030: /* CTRL-X: skip up to and including x; % for each */
            put(ed, '%');
            if (c == x)
            {
                return MON_EDIT_MORE;
            }
            break;
        default: /* 032 CTRL-Z: copy up to and including x */
            cwrit(ed, c);
            put(ed, (char)c);
            if (c == x)
            {
                return MON_EDIT_MORE;
            }
            break;
        }
    }
}

/* size exemption: the control table 026016, one case per key */
static MonEditResult control_key(MonLineEdit *ed, int c)
{
    switch (c)
    {
    case 000: /* 026124: ignored */
    case 012: /* LF, 026124: ignored */
        return MON_EDIT_MORE;
    case 001:
        return key_ctrl_a(ed);
    case 002:
    case 023:
        return key_ctrl_b(ed);
    case 003:
        return key_ctrl_c(ed);
    case 004:
        return key_ctrl_d(ed);
    case 005:
        return key_ctrl_e(ed);
    case 006:
        return key_ctrl_f(ed);
    case 010:
        return key_ctrl_h(ed);
    case 011:
        return key_tab(ed);
    case 013:
    case 021:
        return key_ctrl_q(ed);
    case 014:
        return key_ctrl_l(ed);
    case 015: /* 026306: store CR, end the line; ETCI has printed CR LF */
        return MON_EDIT_DONE;
    case 017:
    case 020:
    case 026:
    case 030:
    case 032:
        ed->pending = c;
        return MON_EDIT_MORE;
    case 022:
        return key_ctrl_r(ed);
    case 024:
        return key_ctrl_t(ed);
    case 025:
        return key_ctrl_u(ed);
    case 027:
        return key_ctrl_w(ed);
    case 031:
        return key_ctrl_y(ed);
    default: /* 007, 016, 033-037: 026122 BELL */
        return bell(ed);
    }
}

/* ---- the PC part ----------------------------------------------------------------------- */

/* ---- a printing character typed with the cursor inside the line (a front end's, not EDIT's) */

static void insert_char(MonLineEdit *ed, char ch)
{
    if (ed->len >= MON_EDIT_MAX)
    {
        return;
    }
    memmove(&ed->text[ed->pos + 1], &ed->text[ed->pos], ed->len - ed->pos + 1);
    ed->text[ed->pos] = ch;
    ed->len++;
    ed->pos++;
}

/* RETURN in MONED with cut_long (026306: CWRIT of the CR; ETCI has put CR LF in echo). The message
 * text and where it stands, measured on lane 2 (nd-lang
 * docs/measurements/moned-long-line-escape-lane2-2026-12-10.md): after a cut, the message comes
 * before RETURN's CR LF ("...XYZ\r\nTOO LONG STRING\r\n\r\n"); a RETURN typed as the 105th byte
 * prints its CR LF, then the message, and the program gets the empty line (104 X then RETURN:
 * "\r\n\r\nTOO LONG STRING\r\n", then COS-CONN-TO-E02's next prompt, nothing answered). The
 * message's source (027263-027272, through B-35) is not read; its text is lane 2's. */
static const char TOO_LONG[] = "\r\nTOO LONG STRING\r\n";

static MonEditResult cut_return(MonLineEdit *ed)
{
    const size_t n = sizeof TOO_LONG - 1u;
    if (ed->cut_done && ed->len >= MON_EDIT_CUT)
    {
        ed->not_measured = "EDIT: RETURN at index 150B after an earlier cut in the same line, not measured";
        return MON_EDIT_MORE;
    }
    if (ed->cut_pending)
    {
        /* the message, then the CR LF ETCI put in echo */
        if (ed->echo_len + n <= MON_EDIT_ECHO_MAX)
        {
            memmove(&ed->echo[n], ed->echo, ed->echo_len);
            memcpy(ed->echo, TOO_LONG, n);
            ed->echo_len += n;
        }
        ed->cut_pending = false;
        return MON_EDIT_DONE;
    }
    if (ed->len >= MON_EDIT_CUT)
    {
        for (size_t i = 0; i < n; i++)
        {
            put(ed, TOO_LONG[i]);
        }
        ed->len = 0;
        ed->text[0] = '\0';
        ed->pos = 0;
    }
    return MON_EDIT_DONE;
}

/* A key for EDIT: the loop at 026124. */
static MonEditResult sintran_key(MonLineEdit *ed, int key)
{
    if (ed->pending != 0)
    {
        const int which = ed->pending;
        ed->pending = 0;
        return key_with_char(ed, which, etci(ed, key, false));
    }
    int c = etci(ed, key, true);
    if (c == KEY_DEL)
    {
        c = 001; /* 026126 */
    }
    if (c == 010 && ed->backspace_deletes)
    {
        /* The front end's BACKSPACE (mon_line_edit.h backspace_deletes), not SINTRAN's CTRL-H:
         * BACK 027314 and VDUBS 026667 as CTRL-A does on a display terminal. */
        ed->pos = ed->len;
        if (ed->len > 0)
        {
            back(ed);
            vdubs(ed);
        }
        return MON_EDIT_MORE;
    }
    if (c < 040)
    {
        ed->pos = ed->len; /* EDIT edits at the end of the line */
        if (ed->cut_long && c == KEY_CR)
        {
            return cut_return(ed);
        }
        if (ed->cut_long && ed->cut_pending)
        {
            /* Lane 2, @ prompt (nd-lang docs/measurements/at-prompt-edit-lane2-2026-12-10.md
             * section 1): after a cut, CTRL-A printed the waiting message first, then its own
             * output - 105 X then CTRL-A: "\r\nTOO LONG STRING\r\n" and BELL (nothing typed since
             * the cut); 105 X, Y, CTRL-A: the message and ^ (Y rubbed out); 105 X, Y, CTRL-Q: the
             * message and _ CR LF. RETURN then gave the empty line. CTRL-K is CTRL-Q's entry 026360
             * in the table 026016. Other control keys here were not measured. */
            if (c != 001 && c != 021 && c != 013)
            {
                ed->not_measured = "EDIT: a control key other than CTRL-A, CTRL-Q, CTRL-K after the line was cut at index 150B "
                                   "(TOO LONG STRING not yet printed), not measured";
                return MON_EDIT_MORE;
            }
            for (size_t i = 0; i < sizeof TOO_LONG - 1u; i++)
            {
                put(ed, TOO_LONG[i]);
            }
            ed->cut_pending = false;
        }
        return control_key(ed, c);
    }
    if (ed->cut_long)
    {
        /* 026143 CWRIT. The byte that would stand at index 150 is cut: the line starts again empty
         * (027276-027311: CR at index 0, B-145 := 0), the message waits for the line's end. Lane 2:
         * 105 X then Y, Z, RETURN typed one by one gave XYZ echoed, then "\r\nTOO LONG STRING\r\n",
         * CR LF, and the program got YZ (COS-CONN-TO-E02 answered Illegal command). */
        if (ed->len >= MON_EDIT_CUT)
        {
            if (ed->cut_done)
            {
                ed->not_measured = "EDIT: a second cut at index 150B in one line, not measured";
                return MON_EDIT_MORE;
            }
            ed->len = 0;
            ed->text[0] = '\0';
            ed->pos = 0;
            ed->cut_pending = true;
            ed->cut_done = true;
        }
        else
        {
            cwrit(ed, c);
        }
        if (!ed->insert)
        {
            (void)getol(ed); /* 026144 */
        }
        return MON_EDIT_MORE;
    }
    /* 026143 CWRIT; at the cursor when it stands inside the line (sintranx's own). */
    if (ed->len >= MON_EDIT_MAX)
    {
        ed->echo_len = 0; /* refused: nothing stored, nothing echoed (sintranx BUGS.md S65) */
        return MON_EDIT_MORE;
    }
    if (ed->pos < ed->len)
    {
        insert_char(ed, (char)c);
        ed->echoed = false; /* the shell draws the line again */
    }
    else
    {
        cwrit(ed, c);
    }
    if (!ed->insert)
    {
        (void)getol(ed); /* 026144: overwrite mode, the old-line position moves on */
    }
    return MON_EDIT_MORE;
}
bool mon_edit_display_type(int type)
{
    /* 026656-026663: LDA ,X -17; BSKP ONE 150 DA (bit 13); BSKP ONE 160 DA (bit 14) */
    return (type & 060000) == 060000;
}

void mon_edit_init(MonLineEdit *ed)
{
    if (ed == NULL)
    {
        return;
    }
    memset(ed, 0, sizeof *ed);
}

void mon_edit_begin(MonLineEdit *ed)
{
    if (ed == NULL)
    {
        return;
    }
    /* EDIT 026107-026120: the last line, still in the command buffer, becomes the old line. */
    memcpy(ed->old, ed->text, ed->len);
    ed->old_len = ed->len;
    ed->old_pos = 0;
    ed->insert = false; /* 026103 */
    ed->pending = 0;
    ed->cut_pending = false;
    ed->cut_done = false;
    ed->not_measured = NULL;
    ed->text[0] = '\0';
    ed->len = 0;
    ed->pos = 0;
    ed->echo_len = 0;
    ed->echoed = false;
}

MonEditResult mon_edit_key(MonLineEdit *ed, int key)
{
    if (ed == NULL || key < 0 || key > 0377)
    {
        return MON_EDIT_MORE;
    }
    ed->echo_len = 0;
    ed->echoed = true;
    return sintran_key(ed, key);
}
