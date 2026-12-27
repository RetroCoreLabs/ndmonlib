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
 *  0-6: SINTRAN's own tables BRK0..BRK6 (break) and ECH0..ECH6 (echo), carved from
 *       044-S3IDPIT; with echo strategies 3 to 8 a character that is not echoed and does
 *       not break is dropped and BEL echoed (TECHO, see mon_echo_drops_unechoed)
 *    7: User-defined 128-bit table (uses BreakT1-T4)
 *    8: Last user-defined table
 *    9: and any value above 8 or below -1: the terminal keeps the table it had (NINST,
 *       026-S3IMPIT 141360B..141512B; nd-lang probes G503S and G503K on lane 2). The read
 *       sets the terminal's own tables, which later reads and 313B see.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_terminal_input.h"
#include <stdlib.h>
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include <stdbool.h>
#include "mon_terminal_state.h"
#include "mon_device_io.h"
#include <stdio.h>
#include <string.h>

#define DVINST_MAX_BYTES 2048

/* The break and echo tests are SINTRAN's TBREAK and TECHO, shared with every other read
 * (mon_break_test, mon_echo_test, mon_echo_drops_unechoed in mon_terminal_state.c). */

/* The strategies the shared DVINST read carries out: -1 to 8. 503B never gets anything else
 * there: it first sets the terminal's tables (mon_terminal_tables_from_read), and a value it
 * does not take keeps the table before. 511B DVIO, whose SINTRAN worker is not carved, stops
 * by name on any other value. */
static bool strategy_known(int32_t s) {
    return s >= -1 && s <= 8;
}

/* A host that waits outside the call (MonSession.reads_wait_outside): whether the bytes typed
 * so far neither end the line nor fill the buffer, so that the read below would wait for a key
 * inside the call. The break test is the terminal's (503B and 511B have set its tables). An
 * escape character with escape enabled ends the read. Only a typed console that can show its
 * bytes; every other one is read as without such a host. */
static bool line_not_there_yet(ConsoleIO* console, uint32_t max_bytes) {
    if (!mon_session()->reads_wait_outside || !console || !console->is_typed ||
        !console->is_typed(console->context) || !console->peek_waiting) return false;
    if (mon_console_line_waiting(max_bytes) != 0) return false;
    uint8_t seen[DVINST_MAX_BYTES];
    size_t n = console->peek_waiting(console->context, seen, sizeof seen);
    if (n > sizeof seen) n = sizeof seen;
    for (size_t i = 0; i < n; i++) {
        if (mon_is_escape_break(1u, seen[i])) return false;
    }
    return true;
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
    uint32_t device_no = mon_file_terminal_device(mon_read_param_word(ctx, 0));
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

    /* Another terminal: 5 and the count 0. A number with no device: 127B, the count as it was. */
    if (mon_is_other_terminal(device_no)) {
        mon_write_param_word(ctx, 2, 0u);
        mon_set_error(ctx, MON_ERR_DEVICE_NOT_RESERVED);   /* 005B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);     /* 127B, nd-lang probe GTNA */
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

    /* 503B (NINST) sets the terminal's own break and echo tables and then reads with them;
     * a value it does not take (9 and up, negative but -1) keeps the table the terminal had
     * (mon_terminal_tables_from_read). 511B DVIO does the same on a terminal: in SINTRAN's
     * ND-500 terminal read the tables come from the message (5BRST, 5ECHS) for both calls,
     * and only the byte limit differs (NPL source MP-P2-N500 141160B..141306B, the SMCNO test
     * at 141322B). The carved L bytes agree (026-S3IMPIT, load 32000B): 511B's entry 141027B,
     * after its output phase, jumps at 141226B through the word 141237B (= 141277B) into XNINS,
     * the body 503B's NINST (141272B) falls into; from there every path that reads reaches
     * 141360B, which sets BRKTA from message word 111B, and the echo table after it. Since the terminal input buffer
     * does the echo and break with the terminal's tables (BUGS.md M36, M41), a DVIO that did
     * not set them echoed its reply with the table the terminal had (nd500x test
     * "MON 511B DVIO prompt-then-read", echo strategy -1). */
    const bool ninst = ((ctx->mon_number == 0503u || ctx->mon_number == 0511u) &&
                        device_no < MAX_TERMINAL_DEVICES);
    if (ninst) {
        uint32_t bw[4], ew[4];
        const bool have_bw = ctx->arg_count > 9;
        const bool have_ew = ctx->arg_count > 13;
        for (int i = 0; i < 4; i++) {
            bw[i] = have_bw ? mon_read_param_word(ctx, 6 + i) : 0u;
            ew[i] = have_ew ? mon_read_param_word(ctx, 10 + i) : 0u;
        }
        /* Device 0 is the own terminal (after the command buffer, below), whose tables the
         * terminal input buffer uses (mon_terminal_input.c, device 1): the tables go there. */
        const uint32_t term_dev = (device_no == 0u) ? 1u : device_no;
        /* No BreakStrat or EchoStrat word given: the table is left as it is. */
        mon_terminal_tables_from_read(term_dev, (ctx->arg_count > 4) ? break_strat : 9,
                                      have_bw ? bw : NULL,
                                      (ctx->arg_count > 5) ? echo_strat : 9,
                                      have_ew ? ew : NULL);
        break_strat = mon_get_break_strategy(term_dev);
        echo_strat = mon_get_echo_strategy(term_dev);
        /* BRKMAX from the byte count, for TBREAK's count break (MP-P2-N500.NPL lines 1887-1891,
         * 141322B..141331B: 503B DVINST gives MAXBYT). 511B DVIO gives its own word 11MXBRK
         * there, which is not mapped to an argument here: 511B leaves BRKMAX as it is (BUGS.md
         * M92). */
        if (ctx->mon_number == 0503u) mon_terminal_set_brkmax(term_dev, (uint16_t)max_bytes);
    }

    /* Break table handling:
     * Strategy 7 or 8 with inline T1-T4: read and store to device state
     * Strategy 7 or 8 without inline: use device's current user table
     * Note: DVINST docs say "Use 8 for user-defined break table" */
    const BitTable128* break_table_ptr = NULL;
    if (!ninst && (break_strat == BREAK_STRAT_USER || break_strat == BREAK_STRAT_LAST_USER)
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
    if (!ninst && (echo_strat == ECHO_STRAT_USER || echo_strat == ECHO_STRAT_LAST_USER)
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
                 "values outside -1 to 8 are not carried out for 511B",
                 (int)break_strat, (int)echo_strat);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }

    if (mon_is_other_terminal(device_no)) {
        mon_request_halt(ctx, "DVIO (511B) from another terminal than the own one was not measured");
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
            if (mon_break_test(break_strat, break_table_ptr, eight_bit_io, (uint8_t)ch)) {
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
        /* Hang-up: 316B before any transfer and before the wait (CHERR, RP-P2-MONCALLS
         * 112314B..112316B; nd-lang BUGS.md P14). */
        if (console && mon_tin_line_dead()) {
            mon_session()->part_line_on = false;
            mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
            return MON_ERROR;
        }
        if (console && !mon_tin_available()) {
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": No input on device %u - suspend (wait for line)",
                    device_no);
            /* Marked as a read that waits, so that 511B does not write its prompt again
             * when the call is made again (lane 2 boot 316; BUGS.md M242). */
            mon_session()->part_line_on = true;
            mon_session()->part_line_at = ctx->instruction_address;
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            return MON_SUCCESS;  /* not committed; CPU rewinds and retries */
        }

        if (line_not_there_yet(console, max_bytes)) {
            mon_log(MON_LOG_DEBUG, MON_ID_503B ": part of a line on device %u - suspend", device_no);
            mon_session()->part_line_on = true;
            mon_session()->part_line_at = ctx->instruction_address;
            ctx->wait_requested = 1;
            ctx->wait_device = device_no;
            return MON_SUCCESS;  /* not committed; nothing taken, made again when a byte comes */
        }
        mon_session()->part_line_on = false;

        while (bytes_read < max_bytes) {
            /* Check if we have a console configured */
            if (!console || !console->read_char) {
                break;  /* No console configured - don't block */
            }

            /* From the terminal input buffer (mon_terminal_input.h, BUGS.md M36); when it is
             * empty the console read may wait for the next key, as it did before. */
            uint8_t tb = 0;
            bool stored_brk = false;
            const int got = mon_tin_take(true, &tb, &stored_brk);
            if (got == MON_TIN_LINE_GONE) {   /* hang-up while reading: 316B (P14) */
                mon_set_error(ctx, MON_ERR_TERMINAL_NOT_CONNECTED);   /* 316B, nd-lang BUGS.md P14 */
                return MON_ERROR;
            }
            if (got == MON_TIN_END || got == MON_TIN_NONE) {
                ch = EOF;
                break;
            }
            ch = tb;

            /* SINTRAN user-break: if ESCAPE is enabled on this terminal and this
             * is its escape char, it aborts the running program back to the '@'
             * command processor - it is NOT input data. Programs that own the key
             * call 71B DESCF first, so mon_is_escape_break is false for them and
             * ESCAPE is read as an ordinary line terminator/byte as before. */
            if (got == MON_TIN_ESCAPE) {
                if (mon_get_user_escape_enabled(1)) {
                    mon_request_halt(ctx, "InputString (503B): ESCAPE with a user escape handler (300B) on: "
                                          "not measured"); /* BUGS.md M84 */
                    return MON_ERROR;
                }
                mon_log(MON_LOG_DEBUG, MON_ID_503B ": ESCAPE (user break) on device %u", device_no);
                mon_last_error_user_break();
                mon_end_program_user_break(ctx);   /* the program's files closed (lane 2, probe MPEH) */
                break;
            }

            /* TECHO, TBREAK and the terminal driver, with the words the terminal keeps from
             * one character to the next (mon_terminal_char_step), were done when the byte came
             * in: echoed then; with echo strategies 3 to 8 a character not echoed was not
             * stored and BEL (7) was echoed in its place; with break strategy 1, ctrl-O,
             * ctrl-P, ctrl-V, ctrl-X and ctrl-Z made the next character break. For 503B the
             * terminal's tables are the ones this call set above (NINST), and the same for 511B
             * DVIO, which runs the same XNINS body (carved, see above; BUGS.md M36). The
             * call's own strategy is tested here only on a device that is not a terminal
             * (no ninst), which is not carved or measured. */
            (void)echo_table_ptr;
            const bool brk = ninst ? stored_brk
                                   : mon_break_test(break_strat, break_table_ptr, eight_bit_io, tb);

            buffer[bytes_read++] = tb;

            if (brk) {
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
                uint8_t one;
                if (mon_file_host_read(entry, &one, 1) != 1) {
                    break;
                }
                ch = one;

                buffer[bytes_read++] = (uint8_t)ch;
                entry->current_position++;

                /* Check for break character (for file I/O too) */
                if (mon_break_test(break_strat, break_table_ptr, eight_bit_io, (uint8_t)ch)) {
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
            if (bytes_read == 0 && mon_file_host_at_end(entry)) {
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
