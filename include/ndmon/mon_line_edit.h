/*
 * mon_line_edit.h - SINTRAN III's terminal line editor, S3IMED EDIT 026060 and its second entry
 * MONED 026056 (SINTRAN III VSX/500 L).
 *
 * MIT License - see the LICENSE file in the repository root.
 *
 * One port for both places SINTRAN III runs it: the @ prompt (EDIT, T 0) and the line an ND-100
 * program reads on device 0 after its command line (MONED, T 1; mon_1B_InByte.c). MONED is EDIT
 * with SAT 1 (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/
 * S3CP-PARSER/EDIT.md section 1), and both edit the new line (144744) against the same old line
 * (145116): on lane 2 a CTRL-D as the first key at COS-CONN-TO-E02's C-T: prompt copied the @
 * line that started the program (nd-lang docs/measurements/moned-keys-lane2-2026-12-09.md). So
 * one MonLineEdit per terminal session (MonSession.line_edit) serves both.
 *
 * The editor writes nothing itself: the bytes SINTRAN prints for a key (the terminal driver's
 * echo of a printing character included) are left in echo / echo_len. A front end may put PC
 * keys on top (sintranx's @ prompt: cursor, history, completion); pos is its cursor, and a
 * printing character typed with pos inside the line is put in at pos and clears echoed (the
 * front end draws the line again). EDIT itself always edits at the end.
 *
 * Moved from sintranx src/shell/line_editor.c (the SINTRAN part), with the owner's permission.
 */
#ifndef NDMON_MON_LINE_EDIT_H
#define NDMON_MON_LINE_EDIT_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MON_EDIT_MAX      103 /* characters in a line; with its CR 104 (CREAD/CWRIT index 150, 027257) */
#define MON_EDIT_CUT      104 /* CWRIT's limit (027257-027262: SAT 150, the byte just stored at index >= 150
                               * is cut); used when cut_long is set (MONED), MON_EDIT_MAX otherwise */
#define MON_EDIT_ECHO_MAX 512 /* bytes one key can print (CTRL-R: LF, old line, CR LF, new line) */

typedef enum
{
    MON_EDIT_MORE = 0, /* the key was taken; the line goes on */
    MON_EDIT_DONE      /* the line is complete in text (CR not stored in text) */
} MonEditResult;

typedef struct MonLineEdit
{
    char   text[MON_EDIT_CUT + 1]; /* the new line (144744), NUL-terminated, no CR */
    size_t len;                    /* B-145 */
    size_t pos;                    /* a front end's cursor, 0..len; EDIT keeps it at len */

    char   old[MON_EDIT_CUT + 1];  /* the old line (145116); old_len is the index of its CR */
    size_t old_len;
    size_t old_pos;                /* B-144 */
    bool   insert;                 /* B-32: CTRL-E insert mode */
    int    pending;                /* 0, or the control key (CTRL-O, P, V, X, Z) waiting for its character */
    bool   display;                /* VDUTT 026655: terminal word -17 bits 13 and 14 both set */
    bool   keep_lower;             /* ETCI 027160: terminal word 3 bit 5 and word -22 bit 7 both set */
    bool   driver_echoes;          /* true: the caller's terminal driver echoes a typed character
                                    * itself (ndmonlib's terminal input after MON 3), so echo leaves
                                    * it out; false: echo holds it (sintranx's @ prompt) */
    /* CWRIT's cut at index 150 (027257-027311), as measured inside MONED on lane 2 (nd-lang
     * docs/measurements/moned-long-line-escape-lane2-2026-12-10.md): the typed character that
     * would stand at index 150 (the 105th) is not kept, the line starts again empty, and
     * "\r\nTOO LONG STRING\r\n" is printed when the line ends, before RETURN's CR LF; a RETURN
     * that is itself the 105th byte prints CR LF, the message, and gives an empty line. The @
     * prompt does the same (lane 2, nd-lang docs/measurements/at-prompt-edit-lane2-2026-12-10.md
     * section 1), and there CTRL-A, CTRL-Q after a cut print the message before their own output.
     * A front end that sets it must stop by name on not_measured. Off (false) the old refusal at
     * MON_EDIT_MAX stays (sintranx's @ prompt until it sets this, sintranx BUGS.md S65). */
    bool   cut_long;
    /* A front end's choice, not SINTRAN's: true makes BACKSPACE (010, CTRL-H) rub out the last
     * character with BS SP BS, as DEL does on a display terminal (CTRL-A 026164 with VDUBS);
     * SINTRAN's own 010 is CTRL-H (table 026016 word 026026 -> 026237), which copies the rest of
     * the old line (lane 2: nd-lang docs/measurements/tad-del-keys-2026-12-07.md section 6). With
     * nothing typed it prints nothing. sintranx sets it for every session (owner, 2026-12-13);
     * mon_edit_init clears it. */
    bool   backspace_deletes;
    bool   cut_pending;            /* a cut was made; the message waits for the line's end */
    bool   cut_done;               /* a cut was made in this line (a second one is not measured) */
    const char *not_measured;      /* set by a key whose case was not measured (cut_long only):
                                    * the caller stops by name with this text */

    char   echo[MON_EDIT_ECHO_MAX]; /* what the last key printed */
    size_t echo_len;
    bool   echoed;                  /* false: the front end must draw the line from text and pos */
} MonLineEdit;

/** VDUTT 026655 on a terminal type word (input datafield word -17, CTTYP, as SET-TERMINAL-TYPE
 *  stores it): true when bits 13 (BS handled) and 14 (VDU) are both set. Lane 2 (nd-lang
 *  docs/measurements/at-prompt-edit-lane2-2026-12-10.md section 3): after SET-TERMINAL-TYPE 166147B
 *  (TDV 2200/9S 25 NOTIS, GET-TERMINAL-TYPE -5017) CTRL-A, CTRL-W and CTRL-Q rubbed out with BS SP
 *  BS; after SET-TERMINAL-TYPE ,103 (the word 103, GET-TERMINAL-TYPE 103) and with type 0 they
 *  printed ^, \ and _ CR LF. */
bool mon_edit_display_type(int type);

/** Empty editor: empty old and new line, not a display terminal, lower case made upper. */
void mon_edit_init(MonLineEdit *ed);

/** EDIT 026103-026120: insert mode off; the last line (text) becomes the old line; both
 *  positions 0; the new line empty. NULL does nothing. */
void mon_edit_begin(MonLineEdit *ed);

/** One key byte (0..255; bit 7 dropped, ETCI 027157) through EDIT's loop 026124 and its control
 *  table 026016. echo / echo_len are set anew for each key. */
MonEditResult mon_edit_key(MonLineEdit *ed, int key);

#ifdef __cplusplus
}
#endif

#endif
