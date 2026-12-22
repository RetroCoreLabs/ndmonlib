/*
 * MON 307B (199 decimal): TerminalNoWait (TNOWAI)
 *
 * Switches No Wait on and off. In No Wait, the program does not wait for input or output.
 * Monitor calls like InByte return the error code 3 instead.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [I] IOFlag (INTEGER2): input, 0 input, 1 output
 *   [I] NoWaitFlag (INTEGER2): input, 0 off, anything else on
 *
 * Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000 (nd-lang probe MC27,
 * docs/measurements/moncalls-lane2-break-2026-11-30.md), PLANC-500 through #MON_P:
 * MONITOR_CALL(307B, 1, 0, 1) took no error return; then MONITOR_CALL(1B, 1, v) with nothing
 * typed took the error return with ErrCode 3 and left v alone; MONITOR_CALL(307B, 1, 0, 0)
 * took no error return. 36B and 307B answered the same. Only the input part (IOFlag 0) of the
 * own terminal was measured there; the rest by nd-lang tests/moncall M307 (below).
 */

#include "mon_file_table.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated fetch (fewer than 3 arguments is 157B),
 * the work below, the generated return. The ND-100 entry mon_nd100_307B takes A, the address
 * of a list of three addresses, and gives A 0 on success and 177777B on an error, at P+1
 * always. Both come from the calling: block of 307B_TerminalNoWait.yaml. */
MonResult mon_307B_TerminalNoWait(MonContext* ctx) {
    return mon_nd500_307B(ctx);
}

MonResult mon_work_307B_TerminalNoWait(MonContext* ctx, MonArgs_307B* a) {
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);
    uint32_t io_flag = a->IOFlag;
    uint32_t flag = a->NoWaitFlag;
    /* SINTRAN III, a PLANC-500 program on the ND-5000, twice on two boots (nd-lang
     * tests/moncall M307, BUGS.md M17): device 1 returned normally for IOFlag 0, 1 and 2 and
     * flags 0, 1 and 2; devices 0, 777B and 100B gave 1003B Error in monitor call; -1
     * (37777777777B) gave 174B Illegal parameter. From an ND-100 program devices 0, 777B,
     * 100B and 177777B gave 177777B in A, device 1 0 (nd-lang tests/moncall M307, ND-100
     * golden): the ND-100 fetch reads 16-bit words, so -1 is 177777B there and takes the
     * 1003B path; the generated ND-100 return puts 177777B in A for any error.
     * Another terminal (44B): 1003B. 1 is the console's number here: at 47B 1003B, the own number 47B normal; 2, the
     * error device, as 1 (normal at the console, 1003B at 47B; what No Wait on it changes was not measured, nothing is
     * kept). Probes GTNX, GTNA; ND-100 the same with 177777B (MONTW). */
    if (mon_session()->terminal_no > 1u && (a->DeviceNumber == 1u || a->DeviceNumber == 2u)) {
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);    /* 1003B */
        return MON_ERROR;
    }
    if (device_no == 2u) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (device_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);       /* 174B */
        return MON_ERROR;
    }
    if (device_no != 1) {
        mon_set_error(ctx, MON_ERR_ND500_MON_CALL_ERROR);    /* 1003B */
        return MON_ERROR;
    }
    /* IOFlag 1 (output) and 2 returned normally, and keep nothing: on lane 2 (nd-lang probes M2NW, M2NV, M2NX,
     * 2026-12-22) 2000 bytes by 2B after No Wait on output all came out with no error return, and with IOFlag 2 a
     * 1B with nothing typed still waited, so neither puts input in No Wait. */
    if (io_flag != 0) {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    mon_set_input_no_wait(1u, flag != 0);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
