/*
 * MON 1B [INBT/InByte]
 *
 * Reads one byte from a character device, e.g. a terminal or an opened file.
 * If the device is a word-oriented device, one word is read.
 *
 * - Bit 7 is a parity bit if terminal or file input.
 * - The program waits if there is no bytes in the input buffer of the device.
 * - The pointer to the next byte is incremented when reading from mass-storage.
 * - Background programs may read from logical device number 0 (command buffer).
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): Logical device number (0=command buffer, 1-63=char dev, 64-127=file)
 *   [O] ReturnValue (INTEGER): Byte read (written to OUTPUT param; also in I1 for ND-100 compat)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_terminal_input.h"
#include "mon_terminal_state.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "mon_nd500_state.h"
#include "../support/mon_s3cp.h"
#include "ndmon/mon_error_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of 1B_InByte.yaml:
 * CALLG InByte, 2, DeviceNumber, ReturnValue; fewer than 2 arguments is 157B; on success the
 * byte goes to W1 and to the second argument, on an error neither is written, as measured in
 * nd-lang tests/moncall/golden/nd500/M1.out). The ND-100 entry is mon_nd100_1B: T the device,
 * the byte in A on the skip return (P+2), the error number in A at P+1. Both run the work part
 * below. A wait (no byte typed yet) is not committed: the generated entry writes nothing, and
 * the front end makes the call again when input has come. */
MonResult mon_1B_InByte(MonContext* ctx) {
    return mon_nd500_1B(ctx);
}

/* MONED (013-S3SCP 026056B: EDIT 026060B entered with T 1), as SINTRAN III VSX/500 L runs it for
 * 1B on device 0 from an ND-100 program whose command line has been read. MON trace of lane 2
 * (nd-lang docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 6): the program's
 * 1B with T 0, then on its own RT description 4B A 1 T 1 and 3B A 1 (026105B, 026106B), 1B T 1 for
 * each byte typed (ETCI 027152B), 2B of 215B and 012B at the RETURN (CRLF 026750B through TCO
 * 027010B); the program's 1B then gave the line, upper case, from its first byte, with an
 * even-parity bit. The carve: NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/
 * command-processor/S3CP-PARSER/EDIT.md (start, loop 026124B, control keys) and TCI-ETCI.md.
 *
 * The editing is EDIT's own port (mon_line_edit.h), the one a front end's @ prompt uses, on the
 * session's one old line (MonSession.line_edit). Built here: the start (026103B-026107B: SetBreak
 * 1, SetEcho 1 on the own terminal, then mon_edit_begin), each byte through mon_edit_key with every
 * control key of the table 026016 (EDIT.md section 3), and the line's end (CR, CTRL-D, CTRL-F,
 * CTRL-L) put into the command buffer with its CR. The terminal driver echoes the printing
 * characters (ndmonlib's terminal input after MON 3), so the editor leaves them out
 * (driver_echoes); what EDIT prints itself goes out through 2B on device 1, a CR as 215B (lane 2,
 * section 6: 2B of 215B and 012B). ESCAPE while MONED reads (the driver's break, not EDIT's) ends
 * the program (moned_escape); a line reaching index 150B is cut as CWRIT cuts it (cut_long in
 * mon_line_edit.h, EDIT.md section 4); the cases of both not measured stop by name.
 * Returns 1 when the line is in the command buffer, 0 when the call waits, -1 on an error or a stop,
 * 2 when ESCAPE ended the program, 3 when it went to the program's 300B handler. */
static void moned_off(MonSession* s) {
    s->moned_on = false;
    s->line_edit.cut_long = false;   /* the @ prompt shares the editor: its front end sets the cut itself */
}

/* ESCAPE typed while MONED reads, measured on lane 2 (nd-lang
 * docs/measurements/moned-long-line-escape-lane2-2026-12-10.md): AB then ESCAPE at
 * COS-CONN-TO-E02's C-T: gave "AB", then the CR LF and @ every program end gives, and nothing
 * else - no USER BREAK AT line (unlike an ESCAPE in 104B's wait or in a 1B on the terminal);
 * ESCAPE as the first key the same. So the program ends as at MON 0B (mon_end_program). With a
 * 300B escape handler on: not measured. The next @ line after it: lane 2 answered an empty
 * RETURN there with AMBIGUOUS COMMAND (why not read), not built (BUGS.md M112). */
static int moned_escape(MonContext* ctx, MonSession* s) {
    moned_off(s);
    /* After 60B 15B set the ESC restart address, SINTRAN restarts the program there (ND-500-MON-J on lane 2,
     * its read is this MONED read); not built, stops by name (BUGS.md M190). */
    if (mon_nd500_escape_break_stop(ctx))
        return -1;
    if (mon_escape_handler_take(ctx)) {
        /* With a 300B handler on (nd-lang probe MPAC on lane 2, docs/measurements/round22-lane2-2026-12-13.md
         * section 6): the program went on at its handler with A 4, T 4214B, X the handler, L 177777B as for
         * an ESCAPE into a 300B handler in the other states (EUSLA, EUSLB), and D 026125B. The ESCAPE broke
         * MONED's own MON 1 in ETCI, and ETCI keeps its return address into EDIT's loop in D (NDInsight L07
         * carve S3CP-PARSER TCI-ETCI.md: 027127B COPY SL DD, ETCI called from 026124B). 301B then took
         * the skip with A 0 (the handler's own 301B; mon_301B). Not built: on lane 2 the bytes typed into
         * MONED before the ESCAPE ("AB") came in front of the next @ command line; where SINTRAN keeps
         * them was not read in the carve (EDIT's start at 026107B-026117B copies the new line to the old
         * line, which does not explain it), so they are dropped here (BUGS.md M133). */
        ctx->escape_set_d = 1;
        ctx->escape_d = 026125u;
        return 3;
    }
    /* No 300B handler (BUGS.md M187): ESCAPE as the first key of GREP's first read on lane 2 gave CR LF,
     * "USER BREAK AT    2176B", CR LF, then the @. GREP makes no 300B call (sintranx level-5 log, WSL
     * laneB-keep/mlow-sx-GREP). The earlier "no USER BREAK" measurement (moned-long-line-escape-lane2) was
     * COS-CONN-TO-E02, which calls 300B (MON at 131107B, return 131110B) before its C-T: read, so that @ came from its own handler.
     * 2176B: S3CP prints word 0 of the escape block 144330B; ESCER 042314B leaves ESCOP's own 002176B there
     * when CMDFF 144326B is not 0, and CMDFF was 144450B at GREP's ESCAPE (lane 2, laneB-keep/qcob), set by
     * the S3FS / commoncode code that saves the registers when COBST 144324B is 2 (L07 carve, M187).
     * The print path was taken: input datafield word 42 was 000040B at S3CP 050122B (bit 13 clear).
     * Bytes typed before the ESCAPE (lane 2, GREP: AB then ESCAPE, WSL laneB-keep/qgab): AB stays echoed,
     * then the same CR LF, line, CR LF; the AB is not used. */
    char line[40];
    snprintf(line, sizeof line, "USER BREAK AT%8oB", (unsigned)MON_L07_ESCOP_SRB_P);
    mon_print_error_line(line);
    /* The @ follows the line's CR LF at once on lane 2 (GREP, FONTLOAD: "\r\nUSER BREAK AT    2176B\r\n@", silent
     * lane P2-1, nd-lang docs/measurements/silent-rows-2026-12-23.md): the end text is whole, the host adds no CR LF. */
    mon_last_error_end_tail_written();
    mon_end_program(ctx, "InByte (1B) device 0: ESCAPE while MONED read the line, USER BREAK AT    2176B");
    return 2;
}

static int moned_read_line(MonContext* ctx) {
    MonSession* s = mon_session();
    if (mon_file_table_get_console() == NULL) {
        /* no console: 003B, as the terminal read below gives without one */
        mon_set_error(ctx, MON_ERR_END_OF_FILE);
        return -1;
    }
    MonLineEdit* ed = &s->line_edit;
    if (!s->moned_on) {
        /* 026103B-026107B: insert mode off, A := 1, MON 4 (BRKM) and MON 3 (ECHOM) on T 1;
         * 026107B-026120B: the last line becomes the old line */
        (void)mon_set_break_strategy(1u, 1, NULL, 0u);
        (void)mon_set_echo_strategy(1u, 1, NULL);
        mon_edit_begin(ed);
        ed->driver_echoes = true;
        ed->cut_long = true;   /* CWRIT's cut at index 150, measured in MONED and at the @ prompt */
        /* VDUTT 026655, the routine EDIT and MONED share: the own terminal's type word decides
         * the display form of CTRL-A, -Q, -W (measured at the @ prompt, mon_edit_display_type) */
        ed->display = mon_edit_display_type((int)mon_get_terminal_type(1u));
        s->moned_on = true;
    }
    for (;;) {
        if (mon_tin_line_dead()) {
            moned_off(s);
            mon_request_halt(ctx, "InByte (1B) device 0: the line went while MONED read it (not measured)");
            return -1;
        }
        /* ESCAPE through the terminal driver's step, the same one 104B's wait runs
         * (mon_console_poll_user_break: the bytes before it are thrown away, the user break noted). */
        if (mon_console_poll_user_break()) return moned_escape(ctx, s);
        if (!mon_tin_available()) return 0;
        uint8_t tb = 0;
        bool tbrk = false;
        const int got = mon_tin_take(false, &tb, &tbrk);
        if (got == MON_TIN_NONE) return 0;
        if (got == MON_TIN_ESCAPE) {
            mon_last_error_user_break();   /* as mon_console_poll_user_break notes it */
            return moned_escape(ctx, s);
        }
        if (got != MON_TIN_BYTE) {
            moned_off(s);
            mon_request_halt(ctx, "InByte (1B) device 0: the console's input ended while MONED read the line");
            return -1;
        }
        const MonEditResult r = mon_edit_key(ed, tb);
        if (ed->not_measured != NULL) {
            char why[200];
            snprintf(why, sizeof why, "InByte (1B) device 0: %s", ed->not_measured);
            moned_off(s);
            mon_request_halt(ctx, why);
            return -1;
        }
        for (size_t i = 0; i < ed->echo_len; i++) {
            const uint8_t c = (uint8_t)ed->echo[i];
            mon_terminal_put_byte(1u, c == 015 ? 0215 : c);
        }
        if (r == MON_EDIT_DONE) {
            char line[MON_EDIT_CUT + 2];
            memcpy(line, ed->text, ed->len);
            line[ed->len] = '\r';
            line[ed->len + 1] = '\0';
            moned_off(s);
            mon_set_command_buffer(line);
            return 1;
        }
    }
}

/* The work part, the same for both CPUs. */
MonResult mon_work_1B_InByte(MonContext* ctx, MonArgs_1B* a) {
    /* The number of a second TERMINAL open (130B) is the own terminal: SINTRAN III read the
     * typed Q from it as 1B on file 1 reads (321B, as 1B on 1 gave 215B for the RETURN after
     * it; nd-lang probe G5TI on lane 2; mon_file_table.c terminal_open). */
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);

    mon_log(MON_LOG_DEBUG, MON_ID_1B ": IN: DeviceNumber=%o",
            device_no);

    int byte_read = -1;

    /* An RT program (MonSession.rt_program): INBT from device 1 took the error return at once with
     * A 5, "Device not reserved", with and without a 122B before it (nd-lang probes DEV1A and
     * DEV1B, lane 2 run 3, the console logged in; rt-loading-lane2-2026-12-05.md section 4).
     * Device 0 from an RT program was not measured. */
    if (mon_session()->rt_program != NULL) {
        /* V:1B.rt_dev0 */
        if (device_no == 0u) {
            mon_request_halt(ctx, "InByte (1B) of device 0 from an RT program: not measured");
            return MON_ERROR;
        }
        /* V:1B.rt_dev1 */
        if (device_no == 1u) {
            mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B */
            return MON_ERROR;
        }
    }

    /* Device 0 from an ND-100 program, as SINTRAN III VSX/500 L gave it (nd-lang probe MONPN,
     * two runs on lane 2, docs/measurements/nd100-compilers-shell-2026-11-30.md section 9):
     *   - started as "PMONPN HELLO:C": the rest of the command line from the space after the
     *     name, then CR: 240 110 305 314 314 317 072 303 215 (octal);
     *   - started as "PMONPN": CR (215) at once;
     *   - after that CR, the lines typed on the terminal: XY CR gave 330 131 215.
     * Every byte has an even-parity bit in bit 7, the line's bytes and the typed ones alike.
     * So after the command line, device 0 reads the program's own terminal, here device 1.
     * From an ND-500 program this was not measured; that path is below and unchanged. */
    int nd100_dev0 = 0;
    /* V:1B.nd100_dev0 */
    if (device_no == 0 && ctx->caller_nd100) {
        byte_read = mon_read_command_buffer_char();
        if (byte_read >= 0) {
            byte_read = mon_even_parity((uint8_t)byte_read);
            a->ReturnValue = (uint32_t)byte_read;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        /* The command line has been read: SINTRAN III reads the next line with MONED (above),
         * and device 0 gives that line. */
        const int r = moned_read_line(ctx);
        if (r < 0) return MON_ERROR;
        if (r == 3) return MON_SUCCESS;   /* ESCAPE went to the 300B handler: no answer, not committed */
        if (r == 2) {   /* ESCAPE ended the program (as 400B's end) */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (r == 0) {
            ctx->wait_requested = 1;
            ctx->wait_device = 1;
            return MON_SUCCESS;  /* not committed; CPU rewinds and retries */
        }
        byte_read = mon_read_command_buffer_char();
        a->ReturnValue = (uint32_t)mon_even_parity((uint8_t)byte_read);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    /* Special case: Device 0 = Command buffer (program arguments) */
    /* V:1B.nd500_dev0 */
    if (device_no == 0) {
        byte_read = mon_read_command_buffer_char();
        if (byte_read == -1) {
            /* Device 0 is the SINTRAN command buffer. The ND LINKER's resident
             * reader polls it and busy-spins on EOF (it does NOT fall through to
             * the terminal on EOF), so an empty command buffer must SUSPEND like
             * a terminal read: the MON call is not committed, the CPU rewinds to
             * the CALLG, and the run loop stops with STOP_WAIT_INPUT so the host
             * can feed the next line and resume. (The command line itself is also
             * read from the terminal via 503B DVINST; both channels are fed.) */
            /* RE-TESTED 2026-07-16 and CONFIRMED, after 143B RSIO moved command
             * input to the terminal: returning EOF here still makes the LINKER
             * busy-spin - 20,088 consecutive 1B INBT calls at PC=0xB004E759 in
             * 600k instructions, with no other MON activity. So the suspend
             * below is required by the linker itself, not by NC (NC now reads
             * device 1 and never touches device 0). An earlier note blaming NC's
             * reader for the EOF spin was wrong. Do not "restore EOF" here. */
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": Command buffer empty - suspend (wait for input)");
            ctx->wait_requested = 1;
            ctx->wait_device = 0;
            return MON_SUCCESS;  /* not committed; CPU rewinds and retries */
        } else {
            /* Every command-buffer byte has an even-parity bit in bit 7 from an ND-500 program as
             * well: "ND G0CB" gave CR as 215B, "ND G0CB AB" gave 240B 101B 102B (nd-lang probe
             * G0CB on lane 2, 2026-12-02), as MONPN measured for the ND-100 above. */
            byte_read = mon_even_parity((uint8_t)byte_read);
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": Read byte 0x%02X ('%c') from command buffer",
                    byte_read & 0xFF, (byte_read >= 32 && byte_read < 127) ? byte_read : '.');
        }
    }
    /* Another terminal: 5 Device not reserved (44B... from terminals 1 and 47B); a number below 100B with no
     * device: 124B (11B). Nd-lang probes MONTN (ND-100 programs) and GTNA (ND-500 programs) on lane 2. */
    /* V:1B.nd100_other_terminal */ /* V:1B.nd500_other_terminal */
    else if (mon_is_other_terminal(device_no)) {
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);  /* 005B */
        return MON_ERROR;
    }
    else if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_READ);  /* 124B */
        return MON_ERROR;
    }
    /* Route by device class */
    /* V:1B.nd100_terminal */ /* V:1B.nd500_terminal */
    else if (is_character_device(device_no) || is_terminal(device_no)) {
        /* Character device or terminal: use console I/O */
        ConsoleIO* console = mon_file_table_get_console();
        if (!console) {
            /* No console handler configured - return EOF immediately, never block */
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": No console handler, returning EOF");
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
            return MON_ERROR;
        }

        /* Check if input is available. On a real terminal SINTRAN SUSPENDS the
         * process when the input buffer is empty ("the program waits if there is
         * no bytes in the input buffer of the device"). We model that suspend by
         * requesting a blocking-read wait: the MON call is not committed, the CPU
         * rewinds to the CALLG, and the run loop stops with STOP_WAIT_INPUT. When
         * the host feeds input and resumes, this MON call re-executes and reads
         * the byte. This replaces the old busy-spin-on-EOF behaviour that hung
         * the linker's resident char reader when interactive input ran out. */
        /* The line is gone (a hang-up): 316B, before the No Wait test and the wait, and
         * before bytes already typed (TTGET tests FLAGB bit 5LSTA first, 13-MRES-SINI
         * 110606B..110614B). A terminal has no end of file (nd-lang BUGS.md P14). */
        /* V:1B.nd100_line_gone */ /* V:1B.nd500_line_gone */
        if (mon_tin_line_dead()) {
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        if (!mon_tin_available()) {
            /* No Wait on (36B/307B): error 3 in place of waiting, the value left alone.
             * Measured under SINTRAN III, nd-lang probe MC27. */
            /* V:1B.nd100_nowait_empty */ /* V:1B.nd500_nowait_empty */
            if (device_no <= 1u && mon_is_input_no_wait(1u)) {
                mon_session()->tmout_arm = 1u;   /* a 267B now ends at a typed byte (MONTO 5, M68) */
                mon_set_error(ctx, MON_ERR_END_OF_FILE);   /* 003B */
                return MON_ERROR;
            }
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": No input on device %o - suspend (wait for input)",
                    device_no);
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            mon_console_read_wait_mark(ctx->instruction_address);   /* M35, below */
            return MON_SUCCESS;  /* not committed; CPU rewinds and retries */
        }

        /* BUGS.md M35. SINTRAN III's terminal driver (017-S3SMPIT 055227B..055276B) restarts a
         * program waiting for input only when the character stored breaks (BRECHOFL bit 1),
         * when fewer than 20B places are free in the input buffer, or when DFLAG bit 8 is set.
         * Measured on lane 2 (nd-lang probes G001B, G001C, G503K): a 1B that starts with a
         * byte already typed returns it at once; a 1B that started with the buffer empty
         * returns only when a break character has been typed. So when this is the same call
         * coming back after an empty wait, the bytes waiting are looked at without taking
         * them, and the call waits on until one of them breaks. A console that cannot look
         * (no peek_waiting) reads at once, as before. The other two wake-ups are not built:
         * the size of SINTRAN's input buffer and who sets DFLAG bit 8 are not known. */
        if (mon_console_read_waited(ctx->instruction_address)) {
            if (mon_console_line_waiting(0u) == 0) {
                ctx->wait_requested = 1;
                ctx->wait_device = device_no;
                return MON_SUCCESS;  /* not committed; waits for a break character */
            }
        }
        mon_console_read_wait_clear();

        /* The byte is taken from the terminal input buffer (mon_terminal_input.h, BUGS.md
         * M36): TECHO, TBREAK and the driver step - echo, and the drop of a byte the echo
         * strategy refuses with BEL echoed in its place - were done when it came in, on the
         * own terminal's strategies, tables and words. */
        uint8_t tb = 0;
        bool tbrk = false;
        const int got = mon_tin_take(false, &tb, &tbrk);
        if (got == MON_TIN_LINE_GONE) {   /* the console's input ended at this read: hang-up */
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        if (got == MON_TIN_NONE) {
            /* every byte there was dropped: not committed, waits as with an empty buffer */
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            mon_console_read_wait_mark(ctx->instruction_address);
            return MON_SUCCESS;
        }
        byte_read = (got == MON_TIN_BYTE) ? (int)tb : EOF;

        /* ESCAPE (user-break) handling: if the char is this terminal's escape
         * character AND escape is ENABLED (DFLAG.5IESC clear), it is a user
         * break, not input data. If escape is DISABLED (e.g. the linker called
         * 71B DESCF), the character passes through as ordinary data. */
        /* V:1B.nd100_escape */ /* V:1B.nd500_escape */
        if (got == MON_TIN_ESCAPE) {
            /* With a handler set by 300B the program goes on there (BUGS.md M84; nd-lang
             * user-escape-nd100-2026-12-07.md, probe EUSLA): the 1B is not committed. */
            if (mon_nd500_escape_break_stop(ctx))
                return MON_ERROR; /* the 60B 15B restart address: BUGS.md M190 */
            if (mon_escape_handler_take(ctx)) return MON_SUCCESS;
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": ESCAPE (user break) on device %o", device_no);
            mon_last_error_user_break();
            if (console->user_break) {
                console->user_break(console->context, device_no);
            }
            /* SINTRAN user-break: the ESCAPE key aborts the running program and
             * returns control to the command processor (the '@' shell). Request
             * the standard halt so the run loop stops back at the prompt, exactly
             * as a real terminal's ESCAPE user-break does. (Programs that own the
             * key call 71B DESCF first, so mon_is_escape_break is false and we
             * never reach here - they are unaffected.) */
            mon_end_program_user_break(ctx);   /* the program's files closed (lane 2, probe MPEH) */
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* signal break/EOF to caller */
            return MON_ERROR;
        }

        /* No byte and no line gone: a console without a read (MON_TIN_END). The end of a
         * console's input is the hang-up and gave 316B above (nd-lang BUGS.md P14); this is
         * what is left, error 3 as before (ND-860228.2, InByte "Standard Error Code"). */
        if (byte_read == EOF || byte_read < 0) {
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": End of input on device %o", device_no);
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
            return MON_ERROR;
        }


        /* a byte read after the miss: what a 267B then does is not measured (2); after the 267B that
         * ended early at a typed byte, a byte read makes the next 267B wait its whole time (4,
         * nd-lang probe MONZB B and C on lane 2) */
        {
            /* The LOCAL character with a 276B handler on: the program goes on at the handler and the 1B
             * does not come back (nd-lang probe LOCFC on lane 2: A 4, T 4214B, X the handler, L 177777B,
             * D the program's own). */
            if (device_no <= 1u && mon_local_goes_to_handler((uint8_t)byte_read)) {
                (void)mon_local_handler_take(ctx);
                return MON_SUCCESS;
            }
        }
        if (mon_session()->tmout_arm == 1u) mon_session()->tmout_arm = 2u;
        else if (mon_session()->tmout_arm == 3u) mon_session()->tmout_arm = 4u;
        mon_log(MON_LOG_DEBUG, MON_ID_1B ": Read byte 0x%02X ('%c') from console",
                byte_read & 0xFF, (byte_read >= 32 && byte_read < 127) ? byte_read : '.');
    }
    /* V:1B.nd100_file */ /* V:1B.nd500_file */
    else if (is_mass_storage_file(device_no)) {
        /* Mass storage file: read from open file table */
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        MON_FILE_ACCESS_UNMEASURED(ctx, entry, "InByte (1B)");  /* BUGS.md M23 */
        /* 124B "Not open for sequential read", not 132B: SINTRAN III answered 1B to file
         * number 101B (no file open) and to the scratch file 100B (open for random access at
         * program start) with 124B, from a PLANC-500 program on the ND-5000, twice on two
         * boots (nd-lang tests/moncall M1 cases 02 and 03, BUGS.md M18) - the read twin of
         * 2B's 123B. Only access 2 (random read or write, the scratch file) was measured,
         * so only it is refused here; what the other random modes answer is not known
         * (BUGS.md M18). */
        /* V:1B.nd100_file_not_open */ /* V:1B.nd500_file_not_open */
        if (!entry || !entry->in_use) {
            mon_log(MON_LOG_WARN, MON_ID_1B ": File %o not open", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_READ);  /* 124B Not open for sequential read */
            return MON_ERROR;
        }
        /* Access 0 (sequential write) as well: lane 2, as SYSTEM, nd-lang probe MXCQ, 50B of a new
         * quoted name with access 0, then 1B on it: P+1, A 124B (the call (UTILITY)XCL001FD makes).
         * Access 3 (random read) too: probe MXCA, a 1-byte file made with access 0, closed, opened
         * again with access 3, then 1B: P+1, A 124B. Access 5 (sequential append) and 9 (random read,
         * write append) too, and access 4 (sequential read or write) reads the byte: probe MXCB on the
         * same kind of file. Access 8 on a contiguous file too (probe MXCC: CREATE-FILE NAME,1, opened
         * with 8, 1B: P+1, A 124B); access 1 and 4 on it read (003B on the empty file). Access 6 and 7
         * were refused at the open on both kinds of file (112B, 114B), so 1B on them was not reached. */
        if (entry->access_mode == ACCESS_RAND_RDWR || entry->access_mode == ACCESS_SEQ_WRITE ||
            entry->access_mode == ACCESS_RAND_READ || entry->access_mode == ACCESS_SEQ_APPEND ||
            entry->access_mode == ACCESS_RAND_EXTEND || entry->access_mode == ACCESS_RAND_RDWR_RT) {
            mon_log(MON_LOG_WARN, MON_ID_1B ": File %o not open for sequential read", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_READ);  /* 124B Not open for sequential read */
            return MON_ERROR;
        }

        if (entry->host_file) {
            uint8_t one;
            byte_read = mon_file_host_read(entry, &one, 1) == 1 ? one : EOF;
            if (byte_read == EOF) {
                /* A read past the end of a file is the error return with Standard
                 * Error Code 3, end of file (manual, as above) - not the byte 0. */
                mon_log(MON_LOG_DEBUG, MON_ID_1B ": EOF on file %o", device_no);
                mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
                return MON_ERROR;
            } else {
                entry->current_position++;
                mon_log(MON_LOG_DEBUG, MON_ID_1B ": Read byte 0x%02X from file %o, pos=%o",
                        byte_read, device_no, entry->current_position);
            }
        } else {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }
    }
    /* V:1B.nd100_file_number_range */ /* V:1B.nd500_file_number_range */
    else if (device_no > 0177777u) {
        /* -1 (37777777777B) gave 127B "File number out of range" under SINTRAN III from a
         * PLANC-500 program (nd-lang tests/moncall M1 case 04, BUGS.md M18). */
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B */
        return MON_ERROR;
    }
    /* V:1B.nd100_no_such_device */ /* V:1B.nd500_no_such_device */
    else {
        /* 777B (no such device) gave 124B under SINTRAN III from a PLANC-500 program, not
         * 030B (nd-lang tests/moncall M1 case 01, BUGS.md M18); other numbers outside the
         * device classes were not measured and get the same (inference from 777B). */
        mon_log(MON_LOG_WARN, MON_ID_1B ": Unsupported device %o",
                device_no);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_READ);  /* 124B */
        return MON_ERROR;
    }

    /* The byte read: the generated return puts it where each CPU takes it (ND-500 W1 and the
     * second argument, ND-100 A). */
    a->ReturnValue = (uint32_t)(byte_read & 0xFF);
    if (nd100_dev0) a->ReturnValue = (uint32_t)mon_even_parity((uint8_t)byte_read);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
