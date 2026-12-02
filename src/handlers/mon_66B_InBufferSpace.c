/*
 * MON 66B (54 decimal): InBufferSpace (ISIZE)
 *
 * Gets the current number of bytes in the input buffer. Terminals and other character devices place input in a buffer. All input monitor calls read from this buffer.
 *
 * - Use ExecutionInfo to get the logical device number for terminals. You can specify 1 for your own terminal.
 * - The buffer size depends on the device.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [O] NoOfBytes (INTEGER2): output, also in W1
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC27,
 * docs/measurements/moncalls-lane2-break-2026-11-30.md), PLANC-500 through #MON_P,
 * MONITOR_CALL(66B, 1, n): n 0 with nothing typed; 3 with "QWE" typed ahead (313B gave 3 too);
 * 0 again after the three bytes were read with 1B. No error return. The count is the
 * bytes waiting on the console in use (mon_console_count_input), the same count 313B
 * gives; a console that cannot show them makes the call refused by name (ndmonlib
 * BUGS.md M7: it used to count the queued console only, and gave 0 under nd500x with
 * bytes waiting on standard input). The answers for other device numbers: see the
 * handler (BUGS.md M18).
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated fetch (fewer than 1 argument is 157B),
 * the work below, the generated return (the count in W1 on success; PLANC-500's #MON_P stores
 * W1 into the argument after the device). The ND-100 entry mon_nd100_66B takes T and gives the
 * skip return with the count in A, or the code in A at P+1. Both come from the calling: block
 * of 66B_InBufferSpace.yaml. */
MonResult mon_66B_InBufferSpace(MonContext* ctx) {
    return mon_nd500_66B(ctx);
}

MonResult mon_work_66B_InBufferSpace(MonContext* ctx, MonArgs_66B* a) {
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);
    /* SINTRAN III, twice on two boots (nd-lang tests/moncall M66, BUGS.md M18): from a
     * PLANC-500 program on the ND-5000, device 1 gave the count (0, nothing typed ahead);
     * devices 0, 777B, the scratch file 100B and 101B (no file open) gave 240B Illegal
     * device type; -1 (37777777777B) gave 174B Illegal parameter. Another terminal number
     * was not measured; ndmonlib has only the own terminal and answers 240B for it
     * (inference from 0 and 777B). From an ND-100 program (device in T) T 1 skipped with 0
     * in A, and T 0, 777B, 100B, 101B and 177777B gave 240B in A at P+1 (nd-lang
     * tests/moncall M66, ND-100 golden made again 2026-11-30 with T loaded): the ND-100
     * fetch reads 16 bits, so -1 is 177777B there and takes the 240B path. */
    if (device_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);       /* 174B */
        return MON_ERROR;
    }
    /* Another terminal: the bytes waiting there (ABC typed at 47B: 3, at the console), 0 for one that nobody
     * uses; from both CPUs (nd-lang probes MONTN, GTNA). A TAD: a program that asked 1400B came back no more
     * within two minutes (GTNA, the first form of it). */
    MonSession* other = NULL;
    const bool idle = mon_terminal_other_session(device_no, &other);
    if (mon_is_other_terminal(device_no) && mon_terminal_is_tad(device_no)) {
        mon_request_halt(ctx, "InBufferSpace (66B) of a TAD was not measured: the program on lane 2 did not come back");
        return MON_ERROR;
    }
    if (device_no != 1 && !mon_is_other_terminal(device_no)) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);     /* 240B */
        return MON_ERROR;
    }
    size_t waiting = 0;
    MonSession* before = other ? mon_session_serve(other) : NULL;
    const bool counted = idle || mon_console_count_input(&waiting, NULL);
    if (other) (void)mon_session_serve(before);
    if (!counted) {
        mon_request_halt(ctx, "InBufferSpace (66B): the console in use cannot show the bytes "
                              "waiting without reading them (no peek_waiting)");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }
    /* The count goes back through the generated returns: W1 on the ND-500, A on the
     * ND-100. As before the move, an ND-500 caller that passes a second argument also gets
     * the count written there (the YAML handler_check records this as a difference from the
     * manual's one-argument call); an ND-100 call has no arguments in ctx (arg_count 0). */
    a->NoOfBytes = (uint32_t)waiting;
    if (ctx->arg_count >= 2) mon_write_param_word(ctx, 1, a->NoOfBytes);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
