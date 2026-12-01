/*
 * MON 503B [DVINST/InputString]
 *
 * Reads a string from a device, e.g. a terminal or an opened file.
 * This monitor call provides fast input to ND-500 programs.
 *
 * - Maximum string length is 2048 bytes.
 * - Break strategies control when input terminates.
 * - Echo strategies control how input is echoed back.
 *
 * Parameters:
 *   [I] DevNo (INTEGER): Logical device number
 *   [I] MaxNo (INTEGER): Maximum bytes to read (max 2048)
 *   [O] NoOfBytesRet (INTEGER): Number of bytes actually read
 *   [O] Buff (STRING): Buffer to store input string
 *   [I] BreakStrat (INTEGER): Break strategy for this call
 *   [I] EchoStrat (INTEGER): Echo strategy for this call
 *   [I] BreakT1-T4 (INTEGER): 128-bit break table (strategy 7 or 8)
 *   [I] EchoT1-T4 (INTEGER): 128-bit echo table (strategy 7 or 8)
 *
 * Break Strategy Values (per-call override):
 *   <0: No break - input continues until max chars or EOF
 *    0: All characters break - every character terminates input
 *    1: Control characters (0-31) break
 *    2: MAC (machine code) - CR, LF, ESC, EOF, 0x27
 *  3-6: System-defined tables
 *    7: User-defined 128-bit table (uses BreakT1-T4)
 *    8: Last user-defined table
 *    9: the manual (SetBreak) says it changes only the maximum count; SINTRAN III kept the
 *       break strategy of the read before (nd-lang probe G503S). Not carried out: stops.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include <stdlib.h>
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdbool.h>
#include "mon_terminal_state.h"
#include "mon_device_io.h"
#include <stdio.h>
#include <string.h>

#define DVINST_MAX_BYTES 2048

/* Check if character is a break character based on strategy and tables */
static bool is_break_char_ex(uint8_t ch, int32_t strategy, const BitTable128* user_table,
                              bool eight_bit_io) {
    /* 8-bit I/O mode special handling for chars >= 128 */
    if (eight_bit_io && ch >= 128) {
        if (user_table && bit_table_test_bit(user_table, 7)) {
            return true;  /* All high-bit chars break */
        }
        return false;
    }

    switch (strategy) {
        case BREAK_STRAT_NONE:
            return false;
        case BREAK_STRAT_ALL:
            return true;
        case BREAK_STRAT_CONTROL:
            return ch < 32;
        case BREAK_STRAT_MAC:
            return (ch == BREAK_CHAR_CR || ch == BREAK_CHAR_LF ||
                    ch == BREAK_CHAR_ESC || ch == BREAK_CHAR_EOF ||
                    ch == BREAK_CHAR_END);
        case BREAK_STRAT_USER:
        case BREAK_STRAT_LAST_USER:
            /* Strategy 7 and 8 both use same user table */
            if (user_table) {
                return bit_table_test_bit(user_table, ch);
            }
            return false;
        case BREAK_STRAT_MAX_ONLY:
            /* Strategy 9 never gets here: SINTRAN III kept the strategy of the read before
             * for it (G503S), and the read stops the program by name first (strategy_known). */
            return false;
        default:
            /* The system tables 3-6 and any other value never get here: the read
             * stops the program by name first (strategy_known). */
            return false;
    }
}

/* Check if character should be echoed based on strategy and tables.
 * IMPORTANT: Echo table has INVERTED semantics from break table!
 * bit=0 means echo, bit=1 means don't echo. */
static bool should_echo_char_ex(uint8_t ch, int32_t strategy, const BitTable128* user_table,
                                 bool eight_bit_io) {
    /* 8-bit I/O mode special handling for chars >= 128 */
    if (eight_bit_io && ch >= 128) {
        if (user_table && bit_table_test_bit(user_table, 7)) {
            return true;  /* All high-bit chars echoed */
        }
        return false;
    }

    switch (strategy) {
        case ECHO_STRAT_NONE:
            return false;
        case ECHO_STRAT_ALL:
            return true;
        case ECHO_STRAT_NO_CONTROL:
            return ch >= 32 && ch < 127;
        case ECHO_STRAT_MAC:
            return (ch >= 32 && ch < 127) ||
                   ch == BREAK_CHAR_CR || ch == BREAK_CHAR_LF;
        case ECHO_STRAT_USER:
        case ECHO_STRAT_LAST_USER:
            if (user_table) {
                /* INVERTED: bit=0 means echo, bit=1 means don't echo */
                return !bit_table_test_bit(user_table, ch);
            }
            return true;
        default:
            /* The system tables 3-6 and any other value never get here: the read
             * stops the program by name first (strategy_known). */
            return false;
    }
}

/* The break and echo strategies this handler carries out: -1 (none), 0, 1, 2, 7, 8.
 * A read that asks for any other value stops the program by name:
 *   3 to 6 are SINTRAN's own tables. Measured on SINTRAN III VSX/500 L (nd-lang probes
 *     G503Y and G503S on lane 2, docs/measurements/moncall-503b-432b-327b-2026-12-01.md
 *     section 2): as echo strategies they also leave out of the buffer the characters they
 *     do not echo (6 dropped the comma and the small letters), and break strategy 3 broke on
 *     letters and signs but not on digits. A few lines are not enough for the tables.
 *   9 kept the break strategy of the read before: after a read with 1 it read the whole line,
 *     after a read with 0 one byte (G503S). This handler used to read 9 as "break only on the
 *     count", which is wrong. Carrying it out means 503B keeps its strategy as the terminal's,
 *     and whether 1B and 313B then see that strategy was not measured.
 *   9 as an echo strategy is not in the manual (SetEcho has -1 to 8). */
static bool strategy_known(int32_t s) {
    return s == -1 || (s >= 0 && s <= 2) || s == 7 || s == 8;
}

MonResult mon_503B_InputString(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 4) {
        mon_log(MON_LOG_WARN, MON_ID_503B ": Missing parameters (need at least 4, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    /* TEMP Phase-2 arg-layout probe (remove after mapping the linker's DVINST) */
    if (getenv("ND500X_DVINST_DUMP")) {
        for (uint32_t _i = 0; _i < ctx->arg_count && _i < 16; _i++) {
            mon_log(MON_LOG_WARN, "  DVINST arg[%u] @0x%08X = 0x%08X",
                    _i, ctx->arg_addresses[_i], mon_read_param_word(ctx, (int)_i));
        }
    }
    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t max_bytes = mon_read_param_word(ctx, 1);
    uint32_t buffer_addr = ctx->arg_addresses[3];     /* Output: string buffer */

    MON_LOG_IN_WORD(ctx, 0, "DevNo");
    MON_LOG_IN_WORD(ctx, 1, "MaxNo");

    /* A disk file opened for sequential write (access 0): SINTRAN III VSX/500 L gave 127B
     * (file number out of range) for break strategies 1 to 6, the first call, nothing
     * written (nd-lang probe G503 on lane 2, 2026-12-01: a :DATA file opened with access 0).
     * A file opened for reading (the ND Linker reads LINKER:INIT, access 1, this way) was not
     * measured and goes on to the read below. Only 503B: 511B DVIO was not measured. */
    OpenFileEntry* wfile = is_mass_storage_file(device_no)
                         ? mon_file_table_get((int)device_no) : NULL;
    if (wfile && wfile->in_use && wfile->access_mode == ACCESS_SEQ_WRITE) {
        mon_log(MON_LOG_DEBUG, MON_ID_503B ": file %o open for write: 127B, as SINTRAN III", device_no);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* DVINST returns the byte count in argument 2. */
    MonResult r = mon_dvinst_read(ctx, device_no, max_bytes, 2, buffer_addr);
    if (r != MON_SUCCESS) {
        return r;
    }
    if (ctx->wait_requested) {
        /* Uncommitted: the CPU rewinds to the CALLG and retries this MON. */
        return MON_SUCCESS;
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* =========================================================================
 * DVINST core - shared with MON 511B DVIO (see mon_device_io.h).
 *
 * Reads the break/echo strategies and user tables from ctx at the FIXED
 * argument indices 4..13, which DVINST and DVIO share. Only DevNo, MaxNo,
 * the returned-count index and the buffer differ between the two.
 * ========================================================================= */

MonResult mon_dvinst_read(MonContext* ctx, uint32_t device_no,
                          uint32_t max_bytes, int ret_count_param_idx,
                          uint32_t buffer_addr) {
    /* Per-call break/echo strategy parameters */
    int32_t break_strat = (ctx->arg_count > 4)
                          ? (int32_t)mon_read_param_word(ctx, 4)
                          : mon_get_break_strategy(device_no);  /* Use device default */
    int32_t echo_strat = (ctx->arg_count > 5)
                          ? (int32_t)mon_read_param_word(ctx, 5)
                          : mon_get_echo_strategy(device_no);   /* Use device default */

    /* Get 8-bit I/O mode from device state */
    bool eight_bit_io = mon_get_eight_bit_io(device_no);

    /* Break table handling:
     * Strategy 7 or 8 with inline T1-T4: read and store to device state
     * Strategy 7 or 8 without inline: use device's current user table
     * Note: DVINST docs say "Use 8 for user-defined break table" */
    const BitTable128* break_table_ptr = NULL;
    if ((break_strat == BREAK_STRAT_USER || break_strat == BREAK_STRAT_LAST_USER)
        && ctx->arg_count > 9) {
        /* Strategy 7 or 8 with inline tables - read and store to device state */
        uint32_t words[4];
        words[0] = mon_read_param_word(ctx, 6);
        words[1] = mon_read_param_word(ctx, 7);
        words[2] = mon_read_param_word(ctx, 8);
        words[3] = mon_read_param_word(ctx, 9);
        mon_update_user_break_table(device_no, words);  /* Store to device */
        break_table_ptr = mon_get_user_break_table(device_no);
    }
    else if (break_strat == BREAK_STRAT_USER || break_strat == BREAK_STRAT_LAST_USER) {
        /* Strategy 7 or 8 without inline: use current device table */
        break_table_ptr = mon_get_user_break_table(device_no);
    }

    /* Echo table handling:
     * Strategy 7 or 8 with inline T1-T4: read and store to device state
     * Strategy 7 or 8 without inline: use device's current user table
     * Note: DVINST docs say "Use 8 for user-defined echo table" */
    const BitTable128* echo_table_ptr = NULL;
    if ((echo_strat == ECHO_STRAT_USER || echo_strat == ECHO_STRAT_LAST_USER)
        && ctx->arg_count > 13) {
        /* Strategy 7 or 8 with inline tables - read and store to device state */
        uint32_t words[4];
        words[0] = mon_read_param_word(ctx, 10);
        words[1] = mon_read_param_word(ctx, 11);
        words[2] = mon_read_param_word(ctx, 12);
        words[3] = mon_read_param_word(ctx, 13);
        mon_update_user_echo_table(device_no, words);  /* Store to device */
        echo_table_ptr = mon_get_user_echo_table(device_no);
    }
    else if (echo_strat == ECHO_STRAT_USER || echo_strat == ECHO_STRAT_LAST_USER) {
        /* Strategy 7 or 8 without inline: use current device table */
        echo_table_ptr = mon_get_user_echo_table(device_no);
    }

    if (!strategy_known(break_strat) || !strategy_known(echo_strat)) {
        char why[160];
        snprintf(why, sizeof why, "InputString (503B): break strategy %d, echo strategy %d: "
                 "the system tables 3 to 6, strategy 9 and other values are not carried out",
                 (int)break_strat, (int)echo_strat);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    /* Identify device type */
    const char* dev_type = "unknown";
    if (is_character_device(device_no)) dev_type = "character";
    else if (is_terminal(device_no)) dev_type = "terminal";
    else if (is_mass_storage_file(device_no)) dev_type = "file";

    mon_log(MON_LOG_DEBUG, MON_ID_503B ": IN: DevNo=%u (%o), MaxNo=%u, BuffAddr=0x%08X",
            device_no, device_no, max_bytes, buffer_addr);
    mon_log(MON_LOG_DEBUG, MON_ID_503B ":     DeviceType=%s, BreakStrat=%d, EchoStrat=%d",
            dev_type, break_strat, echo_strat);

    /* Validate byte count. PHASE-2 EXPERIMENT (session 557c0950): the ND LINKER
     * passes a huge MaxNo (0xF80000CB); clamp instead of erroring to test whether
     * its command read then proceeds (BuffAddr correct?) - revert if not. */
    if (max_bytes > DVINST_MAX_BYTES) {
        mon_log(MON_LOG_WARN, MON_ID_503B ": MaxNo %u exceeds max %u - clamping", max_bytes, DVINST_MAX_BYTES);
        max_bytes = DVINST_MAX_BYTES;
    }

    if (max_bytes == 0) {
        /* Nothing to read - caller owns the final status */
        mon_write_param_word(ctx, ret_count_param_idx, 0);  /* NoOfBytesRet = 0 */
        return MON_SUCCESS;
    }

    uint8_t buffer[DVINST_MAX_BYTES];
    uint32_t bytes_read = 0;
    int ch;

    /* LOGICAL DEVICE 0 IS THE SINTRAN COMMAND BUFFER - the invocation command line,
     * always ending in CR - for EVERY input call, not only MON 1B INBT. Manual, 1B
     * INBT: "Background programs may read from logical device number 0. This is the
     * SINTRAN III command buffer. You may read parameters following the program
     * name this way." A program started with no arguments therefore reads a lone CR
     * from it at once, and NC reads exactly that CR on device 0 and then switches
     * to the terminal (device 1) and prints "NC:".
     *
     * Before this, DVINST had no device 0 case: it fell into the terminal branch
     * below, found the console empty and suspended, so a bare "NC" printed its
     * banner and then waited for a CR that the shell had already moved into the
     * command buffer where nothing read it. Both calls now take device 0 from the
     * same function, mon_read_command_buffer_char(), so they cannot disagree.
     *
     * No echo: the line was echoed when it was typed. Once the buffer and its CR
     * are consumed this reads nothing, and the call continues below exactly as it
     * did before - what a device-0 read returns past the CR is still unproven. */
    bool from_command_buffer = false;
    if (device_no == 0) {
        while (bytes_read < max_bytes) {
            ch = mon_read_command_buffer_char();
            if (ch == -1) {
                break;
            }
            buffer[bytes_read++] = (uint8_t)ch;
            if (is_break_char_ex((uint8_t)ch, break_strat, break_table_ptr, eight_bit_io)) {
                break;
            }
        }
        from_command_buffer = (bytes_read > 0);
        if (from_command_buffer) {
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": Read %u bytes from the command buffer (device 0)",
                    bytes_read);
        }
    }

    /* Route by device class */
    if (from_command_buffer) {
        /* already served from the command buffer above */
    }
    else if (is_character_device(device_no) || is_terminal(device_no)) {
        /* Character device or terminal: use console I/O */
        ConsoleIO* console = mon_file_table_get_console();

        /* Blocking line-input: a terminal DVINST with NO input available must
         * SUSPEND the process (SINTRAN "the program waits ...") rather than
         * return an empty line, which would make the caller act on a blank
         * answer and busy-loop. Mirror the MON 1B blocking-read model: since
         * nothing has been consumed yet, the MON call is not committed - the
         * CPU rewinds to the CALLG and the run loop stops with STOP_WAIT_INPUT,
         * so the host can feed a line and resume, re-reading the whole line.
         * Only applies before the first byte; a line already in the buffer is
         * read to its break character as usual. */
        /* A console that EXISTS but is empty must SUSPEND, so the host can feed a
         * line and the CPU retries the whole call.
         *
         * NO console configured is deliberately NOT a suspend: it means this run
         * has no terminal at all (headless/batch), so nobody will ever type and
         * suspending would deadlock. Batch programs rely on this - NC reads the
         * terminal and proceeds on the empty result; making no-console suspend
         * makes the whole NC compile stop with "waiting for input" (measured:
         * dom_nc_compiler fails exactly that way).
         *
         * CONSEQUENCE FOR HARNESSES, worth knowing: with no console installed, a
         * terminal read returns 0 bytes + SUCCESS forever, and an interactive
         * program will spin rather than suspend - the ND linker did exactly this,
         * 123,308 zero-byte reads in one run. A driver that intends to feed input
         * MUST install a console BEFORE the run (mon_queue_console_input), not
         * lazily on the first STOP_WAIT_INPUT that then never comes. */
        if (console && console->char_available && !console->char_available(console->context)) {
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": No input on device %u - suspend (wait for line)",
                    device_no);
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            return MON_SUCCESS;  /* not committed; CPU rewinds and retries */
        }

        while (bytes_read < max_bytes) {
            /* Check if we have a console configured */
            if (!console || !console->read_char) {
                break;  /* No console configured - don't block */
            }

            /* Read character - this may block for interactive consoles */
            ch = console->read_char(console->context);

            if (ch == EOF) {
                break;
            }

            /* SINTRAN user-break: if ESCAPE is enabled on this terminal and this
             * is its escape char, it aborts the running program back to the '@'
             * command processor - it is NOT input data. Programs that own the key
             * call 71B DESCF first, so mon_is_escape_break is false for them and
             * ESCAPE is read as an ordinary line terminator/byte as before. */
            if (mon_is_escape_break(device_no, (uint8_t)ch)) {
                mon_log(MON_LOG_DEBUG, MON_ID_503B ": ESCAPE (user break) on device %u", device_no);
                mon_request_halt(ctx, "User break (ESCAPE)");
                break;
            }

            buffer[bytes_read++] = (uint8_t)ch;

            /* Echo based on strategy */
            if (should_echo_char_ex((uint8_t)ch, echo_strat, echo_table_ptr, eight_bit_io)) {
                if (console && console->write_char) {
                    console->write_char(console->context, ch);
                } else {
                    putchar(ch);
                }
            }

            /* Check for break character based on strategy */
            if (is_break_char_ex((uint8_t)ch, break_strat, break_table_ptr, eight_bit_io)) {
                break;
            }
        }

        /* Genuine EOF from an INSTALLED console (read_char returned EOF with
         * nothing buffered) = batch stdin exhausted. Do NOT return "0 bytes +
         * success": the caller then re-reads forever (measured: NC 515k+ /
         * linker 123k zero-byte reads - a silent spin). Instead SUSPEND, exactly
         * like the empty-console case: the shell run loop calls
         * mon_console_wait_for_input(), which returns false at EOF and BREAKS the
         * run, so the program (and any nested UECOM sub-program) terminates
         * cleanly. An interactive terminal never hits this - its read_char blocks
         * and only yields EOF when the terminal is actually closed (session end),
         * where suspend-then-EOF-break is likewise correct. */
        if (bytes_read == 0 && ch == EOF && console && console->read_char) {
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": console EOF on device %u - suspend (batch end)",
                    device_no);
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            return MON_SUCCESS;  /* not committed; shell detects EOF and stops the run */
        }

        if (!console || !console->write_char) {
            fflush(stdout);
        }

        mon_log(MON_LOG_DEBUG, MON_ID_503B ": Read %u bytes from console (device %u)",
                bytes_read, device_no);
    }
    else if (is_mass_storage_file(device_no)) {
        /* Mass storage file: read from open file table */
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        MON_FILE_ACCESS_UNMEASURED(ctx, entry, "InputString (503B)");  /* BUGS.md M23 */
        if (!entry || !entry->in_use) {
            mon_log(MON_LOG_WARN, MON_ID_503B ": File %u not open", device_no);
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }

        /* Check access mode allows reading */
        if (entry->access_mode == ACCESS_SEQ_WRITE || entry->access_mode == ACCESS_SEQ_APPEND) {
            mon_log(MON_LOG_WARN, MON_ID_503B ": File %u not open for reading", device_no);
            mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
            return MON_ERROR;
        }

        if (entry->host_file) {
            while (bytes_read < max_bytes) {
                ch = fgetc(entry->host_file);
                if (ch == EOF) {
                    break;
                }

                buffer[bytes_read++] = (uint8_t)ch;
                entry->current_position++;

                /* Check for break character (for file I/O too) */
                if (is_break_char_ex((uint8_t)ch, break_strat, break_table_ptr, eight_bit_io)) {
                    break;
                }
            }
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": Read %u bytes from file %u, pos=%u",
                    bytes_read, device_no, entry->current_position);

            /* End of file must be SIGNALLED, not reported as a successful read of
             * zero bytes. SINTRAN's file-system EOF is error 3 (003B) - the same
             * contract 117B RFILE follows (see commit 01c286e; the authority is
             * 73B SMAX's own manual text).
             *
             * This matters: the ND linker reads its LINKER:INIT command file
             * through DVINST, one line per call. Returning "success, 0 bytes" at
             * the end of that file left it with no way to know the file was
             * finished, so it re-read forever instead of moving on to the
             * terminal - a silent infinite loop with no error anywhere.
             *
             * Only when NOTHING was read: a short final line with no trailing
             * break character is a successful read, and its EOF is reported on
             * the NEXT call. */
            if (bytes_read == 0 && feof(entry->host_file)) {
                mon_log(MON_LOG_DEBUG, MON_ID_503B ": File %u at end of file", device_no);
                mon_write_param_word(ctx, ret_count_param_idx, 0);
                mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
                return MON_ERROR;
            }
        } else {
            mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
            return MON_ERROR;
        }
    }
    else {
        /* Unsupported device type */
        mon_log(MON_LOG_WARN, MON_ID_503B ": Unsupported device %u", device_no);
        mon_set_error(ctx, MON_ERR_NO_SUCH_DEVICE_NAME);  /* 030B No such device name */
        return MON_ERROR;
    }

    /* Write buffer to emulator memory */
    for (uint32_t i = 0; i < bytes_read; i++) {
        ctx->write_byte(ctx->cpu, buffer_addr + i, buffer[i]);
    }

    /* Return number of bytes read (DVINST: arg 2; DVIO: arg 15) */
    mon_write_param_word(ctx, ret_count_param_idx, bytes_read);

    /* Log the string content (sanitized for display) */
    char display_buf[128];
    uint32_t display_len = (bytes_read < 64) ? bytes_read : 64;
    for (uint32_t i = 0; i < display_len; i++) {
        uint8_t c = buffer[i];
        display_buf[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '.';
    }
    display_buf[display_len] = '\0';

    mon_log(MON_LOG_DEBUG, MON_ID_503B ": OUT: Read %u bytes, wrote to 0x%08X",
            bytes_read, buffer_addr);
    mon_log(MON_LOG_DEBUG, MON_ID_503B ":     Content: \"%s\"%s",
            display_buf, (bytes_read > 64) ? "..." : "");

    /* Log hex dump of first 32 bytes */
    if (bytes_read > 0) {
        char hex_buf[128];
        int hex_len = 0;
        uint32_t hex_count = (bytes_read < 32) ? bytes_read : 32;
        for (uint32_t i = 0; i < hex_count; i++) {
            hex_len += snprintf(hex_buf + hex_len, sizeof(hex_buf) - hex_len, "%02X ", buffer[i]);
        }
        mon_log(MON_LOG_DEBUG, MON_ID_503B ":     Hex: %s", hex_buf);
    }

    /* Caller owns the final status. */
    return MON_SUCCESS;
}
