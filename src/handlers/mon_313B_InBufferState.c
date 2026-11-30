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

#include "mon.h"
#include "mon_log.h"
#include "mon_file_table.h"

/*
 * Implemented against the carved contract (mon-analysis/313B-InBufferState):
 *   r->T (arg0) = logical device number; returns
 *     NoInBuffer   = characters currently held in the terminal input ring
 *     NoUntilBreak = characters before the next break (0 if no break)
 * Here the "terminal input ring" is our queued console input. The ND LINKER
 * calls IBRISZ(device=1, &NoInBuffer) (2-arg form) at startup to poll whether a
 * command is waiting. Report the remaining queued input length so the linker's
 * command reader proceeds instead of blocking. (device/break accounting is
 * modelled, not byte-exact - the worker link is uncarved; refine if needed.)
 */
MonResult mon_313B_InBufferState(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");

    uint32_t remaining = (uint32_t)mon_get_console_input_remaining();

    /* The 2-arg form is (DeviceNumber, NoUntilBreak) and NoInBuffer comes back in
     * W1: the manual's ASSEMBLY-500 example is "CALLG InBufferState, 2,
     * DeviceNumber, NoUntilBreak" then "W1 := NoOfBytes", and PLANC-500's #MON_P
     * hands over (device, the program's third parameter) and stores W1 into the
     * second. Measured under SINTRAN III VSX/500 L (nd100x with its ND-5000, nd-lang
     * probe MC23, docs/measurements/moncalls-lane2-2026-11-30.md): with "QW" typed
     * ahead, MONITOR_CALL(313B, 1, n1, n2) gave n1 = 2 and n2 = 1. This handler
     * wrote NoInBuffer into arg1, so the program's NoUntilBreak got NoInBuffer.
     * NoUntilBreak per the manual (ND-860228 lines 14054-14056): "Number of bytes
     * before break (zero if no break character in the buffer)". SINTRAN's 1 for
     * "QW" (no carriage return) does not fit our break rule (0 until a CR); that
     * difference is BUGS.md M1 of this repository. */
    if (ctx->arg_count == 2) {
        mon_write_param_word(ctx, 1, (uint32_t)mon_get_console_input_until_break());
    }
    /* A 3-arg CALLG (DeviceNumber, NoInBuffer, NoUntilBreak) is not in the manual's
     * ND-500 example and was not measured; it keeps the order of the parameter list. */
    if (ctx->arg_count >= 3) {
        mon_write_param_word(ctx, 1, remaining);
        mon_write_param_word(ctx, 2, (uint32_t)mon_get_console_input_until_break());
    }

    /* Also return the count in W1. The ND LINKER reads its input-buffer length
     * from W1 after the IBRISZ CALLG (linker-b01.dom 0xB004DA8F -> W1 =: b.68 ->
     * used as the command-line length). Without this, W1 keeps the leftover
     * CALLG target address (0xF80000CB) and the linker's command parser walks
     * off the end and traps. */
    ctx->set_error_code(ctx->cpu, (int32_t)remaining);

    mon_log(MON_LOG_DEBUG, MON_ID_313B ": OUT: NoInBuffer=%u (args=%u, W1=%u)",
            remaining, ctx->arg_count, remaining);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
