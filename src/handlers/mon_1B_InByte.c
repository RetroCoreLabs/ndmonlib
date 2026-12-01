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

#include "mon.h"
#include "mon_terminal_state.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <stdlib.h>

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

/* The work part, the same for both CPUs. */
MonResult mon_work_1B_InByte(MonContext* ctx, MonArgs_1B* a) {
    /* The number of a second TERMINAL open (130B) is the own terminal: SINTRAN III read the
     * typed Q from it as 1B on file 1 reads (321B, as 1B on 1 gave 215B for the RETURN after
     * it; nd-lang probe G5TI on lane 2; mon_file_table.c terminal_open). */
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);

    mon_log(MON_LOG_DEBUG, MON_ID_1B ": IN: DeviceNumber=%o",
            device_no);

    int byte_read = -1;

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
    if (device_no == 0 && ctx->caller_nd100) {
        byte_read = mon_read_command_buffer_char();
        if (byte_read >= 0) {
            byte_read = mon_even_parity((uint8_t)byte_read);
            a->ReturnValue = (uint32_t)byte_read;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        device_no = 1;      /* the command line has been read: the terminal */
        nd100_dev0 = 1;
    }

    /* Special case: Device 0 = Command buffer (program arguments) */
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
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": Read byte 0x%02X ('%c') from command buffer",
                    byte_read & 0xFF, (byte_read >= 32 && byte_read < 127) ? byte_read : '.');
        }
    }
    /* Route by device class */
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
        if (console->char_available && !console->char_available(console->context)) {
            /* No Wait on (36B/307B): error 3 in place of waiting, the value left alone.
             * Measured under SINTRAN III, nd-lang probe MC27. */
            if (device_no <= 1u && mon_is_input_no_wait(1u)) {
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

    read_next:
        if (console->read_char) {
            byte_read = console->read_char(console->context);
        } else {
            /* Fallback to stdin - note: this may still block if char_available is NULL */
            byte_read = getchar();
        }

        /* ESCAPE (user-break) handling: if the char is this terminal's escape
         * character AND escape is ENABLED (DFLAG.5IESC clear), it is a user
         * break, not input data. If escape is DISABLED (e.g. the linker called
         * 71B DESCF), the character passes through as ordinary data. */
        if (byte_read >= 0 && mon_is_escape_break(device_no, (uint8_t)byte_read)) {
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": ESCAPE (user break) on device %o", device_no);
            if (console->user_break) {
                console->user_break(console->context, device_no);
            }
            /* SINTRAN user-break: the ESCAPE key aborts the running program and
             * returns control to the command processor (the '@' shell). Request
             * the standard halt so the run loop stops back at the prompt, exactly
             * as a real terminal's ESCAPE user-break does. (Programs that own the
             * key call 71B DESCF first, so mon_is_escape_break is false and we
             * never reach here - they are unaffected.) */
            mon_request_halt(ctx, "User break (ESCAPE)");
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* signal break/EOF to caller */
            return MON_ERROR;
        }

        /* The input has ended for good (stdin was a pipe or a file and the host
         * read its end). The manual has no "byte 0" for this: a read past the end
         * of input is the error return with Standard Error Code 3, end of file
         * (ND-860228.2, InByte "Standard Error Code"; appendix A; the MAC example
         * of section 1.7 reads a file with MON 1 and stops on that error return). */
        if (byte_read == EOF || byte_read < 0) {
            mon_log(MON_LOG_DEBUG, MON_ID_1B ": End of input on device %o", device_no);
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
            return MON_ERROR;
        }

        /* TECHO, TBREAK and the terminal driver on the terminal's own strategies, tables and
         * words, as 21B, 310B and 503B do (mon_terminal_take_own_char): the character is echoed
         * when the echo table says so; a character the driver drops (echo strategies 3 to 8,
         * not echoed and not breaking) is not stored and BEL (7) is echoed in its place, and
         * the read goes on with the next one, or waits when there is none. */
        const MonTermChar tc = mon_terminal_take_own_char(device_no, (uint8_t)byte_read);
        if (tc.drop) {
            mon_terminal_put_byte(device_no, 7);
            if (!console->char_available || console->char_available(console->context)) {
                goto read_next;         /* the next byte typed */
            }
            ctx->wait_requested = 1;    /* none: not committed, waits as with an empty buffer */
            ctx->wait_device = device_no;
            mon_console_read_wait_mark(ctx->instruction_address);
            return MON_SUCCESS;
        }
        /* The echo goes out as SINTRAN's output path sends a byte (mon_terminal_put_byte): bit 7,
         * the parity bit of a typed byte (nd100x's terminal card sets it), is not shown. */
        if (tc.echo) mon_terminal_put_byte(device_no, (uint8_t)byte_read);

        mon_log(MON_LOG_DEBUG, MON_ID_1B ": Read byte 0x%02X ('%c') from console",
                byte_read & 0xFF, (byte_read >= 32 && byte_read < 127) ? byte_read : '.');
    }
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
        if (!entry || !entry->in_use) {
            mon_log(MON_LOG_WARN, MON_ID_1B ": File %o not open", device_no);
            mon_set_error(ctx, MON_ERR_NOT_OPEN_SEQ_READ);  /* 124B Not open for sequential read */
            return MON_ERROR;
        }
        if (entry->access_mode == ACCESS_RAND_RDWR) {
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
    else if (device_no > 0177777u) {
        /* -1 (37777777777B) gave 127B "File number out of range" under SINTRAN III from a
         * PLANC-500 program (nd-lang tests/moncall M1 case 04, BUGS.md M18). */
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B */
        return MON_ERROR;
    }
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
