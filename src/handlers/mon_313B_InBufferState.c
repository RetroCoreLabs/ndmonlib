/*
 * MON 313B (203 decimal): InBufferState (IBRISZ)
 *
 * Gets information about an input buffer. The current number of bytes in it, and the number of bytes until a break character, are returned.
 * 
 * - Use ExecutionInfo to get the logical device number for terminals. You can specify 1 for your own terminal.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): input
 *   [O] NoInBuffer (INTEGER): output
 *   [O] NoUntilBreak (INTEGER): output
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_log.h"
#include "mon_file_table.h"
#include "mon_errors.h"
#include <stdio.h>

/*
 * The counts are the bytes waiting on the console in use, typed and not read yet
 * (mon_console_count_input: the console's peek_waiting). Before this the handler
 * counted the library's queued console only, so under nd500x --monitor with
 * "ABCDEFGHIJ" waiting on standard input it gave 0 and 0 while 21B then read eight
 * of the bytes (nd-lang probe MCB6, ndmonlib BUGS.md M7). A console that cannot
 * show its waiting bytes makes the call refused by name.
 *
 * Only the own terminal (0 or 1) was measured; any other device is refused by name.
 */
/* ND-100 (LDT DEVNO; MON 313; JMP ERROR; STA COUNT; STX NOBRK). From a background program on terminal 1,
 * nothing typed ahead (nd-lang docs/measurements/in-buffer-state-nd100-2026-12-07.md, probe IBSTA, lane 2):
 * T 1 the skip return with A 0 and X 0; T 0 back at P+1 with 240B (the ND-500 form takes 0 as the own
 * terminal; the ND-100 one does not). The counts for T 1 are the waiting bytes of the console, as the
 * ND-500 form gives them (probe MC23): SINTRAN keeps one input buffer for the terminal whichever CPU asks.
 * Not measured, stopped by name: any other T, another terminal, an RT program. */
MonResult mon_work_313B_InBufferState(MonContext* ctx, MonArgs_313B* a) {
    const MonSession* s = mon_session();
    /* From the telnet terminal 39, nothing typed, the same answers as on terminal 1 (nd-lang
     * docs/measurements/user-control-other-terminal-2026-12-12.md, probe IBSTA, commands USC2, lane 2). */
    if (s->rt_program != NULL) {
        mon_request_halt(ctx, "InBufferState (313B) from an ND-100 RT program was not measured");
        return MON_ERROR;
    }
    if (a->DeviceNumber == 0u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE); /* 240B, measured */
        return MON_ERROR;
    }
    /* The own terminal by its logical device number answers as T 1: nd-lang probe M2OT (lane 2, SYSTEM on the
     * telnet terminal 39, 2026-12-22): T 47B there, nothing typed, the skip with A 0 and X 0, as T 1. */
    if (mon_file_terminal_device(a->DeviceNumber) != 1u)
    {
        mon_request_halt(ctx, "InBufferState (313B) from an ND-100 program of a device other than 0 and 1 was not measured");
        return MON_ERROR;
    }
    size_t in_buffer = 0, until_break = 0;
    if (!mon_console_count_input(&in_buffer, &until_break)) {
        mon_request_halt(ctx, "InBufferState (313B): the console in use cannot show the bytes "
                              "waiting without reading them (no peek_waiting)");
        return MON_ERROR;
    }
    a->NoInBuffer = (uint32_t)in_buffer;
    a->NoUntilBreak = (uint32_t)until_break;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_313B_InBufferState(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    uint32_t device_no = ctx->arg_count >= 1 ? mon_file_terminal_device(mon_read_param_word(ctx, 0)) : 1u;
    if (device_no > 1u && mon_is_no_device(device_no)) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);   /* 240B, nd-lang probe GTNA */
        return MON_ERROR;
    }
    /* Another terminal: the bytes typed there; 0 for one that nobody uses (nd-lang probe GTNA: ABC typed at
     * 47B gave 3 and 0 at the console). A TAD was not measured. */
    MonSession* other = NULL;
    const bool idle = mon_terminal_other_session(device_no, &other);
    if (device_no > 1 && (!mon_is_other_terminal(device_no) || mon_terminal_is_tad(device_no))) {
        static char why[96];
        snprintf(why, sizeof why,
                 "InBufferState (313B) on logical device %oB: only the own terminal is measured",
                 device_no);
        mon_request_halt(ctx, why);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }

    size_t in_buffer = 0, until_break = 0;
    MonSession* before = other ? mon_session_serve(other) : NULL;
    const bool counted = idle || mon_console_count_input(&in_buffer, &until_break);
    if (other) (void)mon_session_serve(before);
    if (!counted) {
        mon_request_halt(ctx, "InBufferState (313B): the console in use cannot show the bytes "
                              "waiting without reading them (no peek_waiting)");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    uint32_t remaining = (uint32_t)in_buffer;

    /* The 2-arg form is (DeviceNumber, NoUntilBreak) and NoInBuffer comes back in
     * W1: the manual's ASSEMBLY-500 example is "CALLG InBufferState, 2,
     * DeviceNumber, NoUntilBreak" then "W1 := NoOfBytes", and PLANC-500's #MON_P
     * hands over (device, the program's third parameter) and stores W1 into the
     * second. Measured under SINTRAN III VSX/500 L (nd100x with its ND-5000, nd-lang
     * probe MC23, docs/measurements/moncalls-lane2-2026-11-30.md): with "QW" typed
     * ahead, MONITOR_CALL(313B, 1, n1, n2) gave n1 = 2 and n2 = 1. NoUntilBreak per
     * the manual (ND-860228 lines 14054-14056): "Number of bytes before break (zero
     * if no break character in the buffer)"; it counts through the break character
     * (probe MC26). */
    if (ctx->arg_count == 2) {
        mon_write_param_word(ctx, 1, (uint32_t)until_break);
    }
    /* A 3-arg CALLG (DeviceNumber, NoInBuffer, NoUntilBreak) is not in the manual's
     * ND-500 example and was not measured; it keeps the order of the parameter list. */
    if (ctx->arg_count >= 3) {
        mon_write_param_word(ctx, 1, remaining);
        mon_write_param_word(ctx, 2, (uint32_t)until_break);
    }

    /* NoInBuffer in W1 (the manual's "W1 := NoOfBytes"). The ND LINKER reads it
     * from W1 after the IBRISZ CALLG (linker-b01.dom 0xB004DA8F -> W1 =: b.68). */
    ctx->set_error_code(ctx->cpu, (int32_t)remaining);

    mon_log(MON_LOG_DEBUG, MON_ID_313B ": OUT: NoInBuffer=%u NoUntilBreak=%u (args=%u)",
            remaining, (unsigned)until_break, ctx->arg_count);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
