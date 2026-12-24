/*
 * MON 122B [RESRV/ReserveResource]
 *
 * Reserves a device or file for your program only. You release it with
 * ReleaseResource. Some devices, e.g. terminals, have both an input and
 * output part. You can only reserve one part with each ReserveResource call.
 *
 * - A normal termination of an RT program releases all resources.
 * - Release the device with ReleaseResource or ForceRelease.
 * - A background program does not release a resource when you press ESCAPE.
 *
 * Parameters:
 *   [I] DeviceNo (WORD): Logical device number
 *   [I] IOFlag (WORD): 0=input part, 1=output part
 *   [I] WaitFlag (WORD): 0=wait if busy, 1=return immediately
 *   [O] Status (WORD): 0=success, negative=unavailable (if WaitFlag=1)
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include "mon_session.h"   /* rt_program, the session list */
#include "mon_wait.h"      /* mon_wait_time: the wait of 276B */
#include <stddef.h>


/* The device numbers SINTRAN III reserved, per part, on the lane-2 pack (SINTRAN III
 * VSX/500 L under nd100x with its ND-5000; nd-lang probes MC28 and MC32,
 * docs/measurements/moncalls-m7-122b-214b-2026-11-30.md section 2 and
 * docs/measurements/moncalls-m8-2026-11-30.md): with WaitFlag 1, every number from 0
 * upward, each reserved one released at once with 123B. Status 0 for the numbers below,
 * -1 for every other number up to the last one measured. Right after it SINTRAN III
 * stopped both times ("Sintran halt in ERRFATAL"), so nothing above it is known.
 * A -1 does not say whether there is no such device or another program holds it: the
 * line printer (5) gave -1 in both parts. */
static const uint16_t reserve_input[][2] = {
    {1, 3}, {7, 7}, {15, 15}, {36, 39}, {42, 63}, {128, 157}, {191, 241}, {251, 272},
    {288, 291}, {296, 312}, {320, 321}, {323, 327}, {333, 337}, {342, 344}, {346, 363},
    {369, 370}, {384, 386}, {448, 449}, {512, 518}, {544, 554}, {576, 578}, {586, 586},
    {588, 588}, {590, 596}, {606, 621}, {623, 630}, {633, 636}, {639, 646}, {648, 651},
    {658, 659}, {672, 679}, {681, 681}, {683, 683}, {685, 685}, {687, 687}, {689, 699},
    {704, 705}, {707, 710}, {731, 738}, {743, 746}, {764, 764}, {768, 777}, {864, 864},
    {880, 880}, {896, 959}, {978, 989}, {991, 994}, {1000, 1011}, {1104, 1104}, {1112, 1113},
    {1142, 1143}, {1152, 1153}, {1174, 1177}, {1199, 1215}, {1344, 1439}, {1664, 1664},
    {1728, 1737}, {1794, 1794},
};
#define RESERVE_INPUT_LAST  1794u   /* MC28: the last number before SINTRAN III stopped */

static const uint16_t reserve_output[][2] = {
    {1, 3}, {7, 7}, {15, 15}, {36, 39}, {42, 63}, {128, 157}, {190, 191}, {320, 320},
    {352, 355}, {449, 449}, {512, 518}, {544, 554}, {648, 648}, {650, 650}, {671, 679},
    {681, 681}, {683, 683}, {685, 685}, {687, 687}, {689, 689}, {768, 777}, {864, 864},
    {880, 880}, {985, 985}, {1000, 1011}, {1174, 1175}, {1664, 1664}, {1728, 1737},
};
#define RESERVE_OUTPUT_LAST 1789u   /* MC32: the last number printed before it stopped  */

/* 1: SINTRAN III reserved the number in that part; 0: it gave -1; -1: not measured. */
static int measured_device(uint32_t device_no, uint32_t io_flag) {
    const uint16_t (*t)[2] = io_flag == 0u ? reserve_input : reserve_output;
    size_t n = io_flag == 0u ? sizeof reserve_input / sizeof reserve_input[0]
                             : sizeof reserve_output / sizeof reserve_output[0];
    uint32_t last = io_flag == 0u ? RESERVE_INPUT_LAST : RESERVE_OUTPUT_LAST;
    size_t i;
    if (io_flag > 1u || device_no > last) return -1;
    for (i = 0; i < n; i++) {
        if (device_no >= t[i][0] && device_no <= t[i][1]) return 1;
    }
    return 0;
}

/* The numbers 0 to 3377B an ND-100 program reserved with 122B, input part, wait flag 0, on lane 2 (decimal;
 * probes M122W, M122X, M122Y, M122Z, 2026-12-23). Not the same as reserve_input: see the ND-100 work part. */
static const uint16_t nd100_wait0_input[][2] = {
    {1, 3}, {7, 7}, {15, 15}, {36, 39}, {42, 63}, {128, 157}, {191, 241}, {256, 272}, {288, 291}, {296, 312},
    {333, 334}, {336, 336}, {342, 342}, {344, 344}, {352, 355}, {448, 449}, {512, 518}, {544, 554}, {590, 590},
    {614, 614}, {623, 623}, {640, 640}, {646, 646}, {649, 649}, {651, 651}, {659, 659}, {698, 699}, {709, 710},
    {738, 738}, {764, 764}, {768, 777}, {864, 864}, {880, 880}, {984, 984}, {1104, 1104}, {1174, 1177}, {1664, 1664},
};

/* The numbers 0 to 377B an ND-100 program reserved with 122B, OUTPUT part, wait flag 0, on lane 2 (decimal; nd-lang
 * probes M122O and M122P, SYSTEM on terminal 1, 2026-12-24): every other number in 0 to 377B gave A 177777B at once. */
static const uint16_t nd100_wait0_output[][2] = {
    {1, 3}, {7, 7}, {15, 15}, {36, 39}, {42, 63}, {128, 157}, {190, 191},
};

static bool nd100_wait0_output_reserved(uint32_t device_no) {
    size_t i;
    for (i = 0; i < sizeof nd100_wait0_output / sizeof nd100_wait0_output[0]; i++) {
        if (device_no >= nd100_wait0_output[i][0] && device_no <= nd100_wait0_output[i][1]) return true;
    }
    return false;
}

static bool nd100_wait0_input_reserved(uint32_t device_no) {
    size_t i;
    for (i = 0; i < sizeof nd100_wait0_input / sizeof nd100_wait0_input[0]; i++) {
        if (device_no >= nd100_wait0_input[i][0] && device_no <= nd100_wait0_input[i][1]) return true;
    }
    return false;
}

/* 140B's sweep of 0 to 1535 (nd-lang probe GTNU, both parts) gave 177777B for the numbers 122B gave -1 for, and an
 * answer for these, held by a program: 190 (input), 670 and 671 (input) by some of the system's RT programs, 646 by the
 * console's background program while the probe ran. What they hold them for was not measured. 65535 (GTNU): none. */
int mon_reservable_device(uint32_t device_no, uint32_t io_flag)
{
    if ((device_no == 190u && io_flag == 0u) || device_no == 646u || device_no == 670u ||
        (device_no == 671u && io_flag == 0u))
    {
        return -1;
    }
    if (device_no == 0177777u && io_flag == 0u)
    {
        return 0;
    }
    if (device_no == 1u)
    {
        return 1;   /* parts 2, 3 and -1 too (GTNU) */
    }
    return device_no <= 1535u ? measured_device(device_no, io_flag) : -1;
}

MonResult mon_122B_ReserveResource(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 3) {
        mon_log(MON_LOG_WARN, MON_ID_122B ": Missing parameters (need 3, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read input parameters */
    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t io_flag = mon_read_param_word(ctx, 1);
    uint32_t wait_flag = mon_read_param_word(ctx, 2);

    MON_LOG_IN_WORD(ctx, 0, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");
    MON_LOG_IN_WORD(ctx, 2, "WaitFlag");

    mon_log(MON_LOG_DEBUG, MON_ID_122B ": IN: DeviceNo=%o, IOFlag=%o, WaitFlag=%o",
            device_no, io_flag, wait_flag);

    /* Only numbers SINTRAN III was measured on are answered (MC28, MC32). A number it
     * did not reserve gives status -1 with WaitFlag 1, as there; with WaitFlag 0 (wait
     * while busy) nothing was measured, so such a number stops by name rather than
     * waiting for ever or giving a made-up success. Until 2026-11-30 every number below
     * 2048 could be reserved (BUGS.md M2). */
    int known = measured_device(device_no, io_flag);
    if (known < 0) {
        mon_request_halt(ctx, "ReserveResource (122B): this device number and part were not "
                              "measured under SINTRAN III (it stopped above 1789 / 1794)");
        return MON_ERROR;
    }
    if (known == 0 && wait_flag == 0) {
        mon_request_halt(ctx, "ReserveResource (122B): waiting for a device SINTRAN III did "
                              "not reserve was not measured");
        return MON_ERROR;
    }

    /* Call reservation API */
    int result = known == 0 ? -1 : mon_reserve_device(device_no, (uint8_t)io_flag, wait_flag == 0);

    /* If wait_flag != 0 and we have a status output parameter, write result */
    if (wait_flag != 0 && ctx->arg_count > 3) {
        mon_write_param_word(ctx, 3, (uint32_t)result);
        mon_log(MON_LOG_DEBUG, MON_ID_122B ": Status=%d written to output parameter", result);
    }

    /* The status comes back in W1; PLANC-500's #MON_P hands over the first three
     * parameters and stores W1 into the fourth. Measured under SINTRAN III VSX/500 L
     * (nd100x with its ND-5000, nd-lang probe MC24,
     * docs/measurements/moncalls-lane2-2026-11-30.md), WaitFlag 1 every time:
     * own terminal (1) output and input part: status 0; the line printer (5) and a
     * device number with no device (511): status -1. None of the four set K (the
     * program's ON ROUTINEERROR was not taken). This handler left W1 alone, so the
     * status was whatever W1 held, and it set K for a device it could not reserve.
     * With WaitFlag 0 (wait while busy) nothing was measured: the error return
     * below is kept for that case. */
    /* -1 is "busy or no such device"; -52 (an IOFlag other than 0 and 1) was not
     * measured and stays the error return. */
    if (result >= 0 || (result == -1 && wait_flag != 0)) {
        if (ctx->set_i1) ctx->set_i1(ctx->cpu, result >= 0 ? 0u : (uint32_t)-1);
    }
    if (result == -1 && wait_flag != 0) {
        mon_log(MON_LOG_INFO, MON_ID_122B ": Device %o (%s) not available, status -1",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    if (result < 0) {
        mon_log(MON_LOG_INFO, MON_ID_122B ": Device %o (%s) reservation failed",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_error(ctx, MON_ERR_DEVICE_ALREADY_RESERVED);  /* 205B Device already reserved */
        return MON_ERROR;
    }

    mon_log(MON_LOG_INFO, MON_ID_122B ": OUT: Device %o (%s) reserved",
            device_no, io_flag == 0 ? "input" : "output");

    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_122B: A the address of the list of the
 * three parameters' addresses, back at P+1 with the status in A). Measured from an ND-100 program
 * at 47B with wait flag 1, output part (nd-lang probe MONOV, lane 2): 60B, connected with nobody
 * logged in, 0; 1, the console with a user, 177777B. The device numbers answered are the ones
 * measured from ND-500 programs (inference: the same SINTRAN worker); wait flag 0 was not
 * measured from an ND-100 program and stops by name. */
MonResult mon_work_122B_ReserveResource(MonContext* ctx, MonArgs_122B* a) {
    const uint32_t device_no = a->DeviceNo;
    const uint32_t io_flag = a->IOFlag;
    /* Measured from an ND-100 program (nd-lang probe MONMG, lane 2, SYSTEM on terminal 1, 2026-12-23;
     * nd-lang docs/measurements/moncall-122b-wait0-sweep-nd100-2026-12-23.md): device 377B input part
     * (BACKUP-SERV-I02, -I05, P-BACKUP-SERV-I), wait flag 0 and wait flag 1, came back at once at P+1 with
     * A 177777B (M122X gave the same with wait flag 0). The ND-500 sweep (MC28) had reserved 255 (input) with
     * wait flag 1; why the ND-100 program gets 177777B is not known (BUGS M2). 310B (PICDISP-07) gave A 0 and
     * takes the list's path below. The first probe of these, MONMC (2026-12-11), assembled with 2 MAC
     * diagnostics (its label IOF is a MAC mnemonic), so its 122B rows are void; MONMG is MONMC with it renamed.
     * 1363B input part, the device PICDISP-07/08/09 ask for after 140B gave 177777B: wait flag 1 and wait flag 0
     * both came back at once at P+1 with A 177777B (nd-lang probe MPEA, lane 2, SYSTEM on terminal 1, 2026-12-14;
     * docs/measurements/mon37-lane2-2026-12-14.md).
     * 1365B and 1371B input part, the devices PICDISP-08 and PICDISP-09 ask for: wait flag 1 and wait flag 0 the
     * same, P+1 at once with A 177777B (nd-lang probe MPEK, lane 2, SYSTEM on terminal 1, 2026-12-18; the same
     * page). */
    if (io_flag == 0u &&
        (device_no == 0377u || device_no == 01363u || device_no == 01365u ||
         device_no == 01371u) &&
        a->WaitFlag <= 1u &&
        mon_session()->rt_program == NULL) {
        a->Status = 0177777u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Wait flag 0, input part, from an ND-100 program, every number 0 to 3377B (nd-lang probes M122W, M122X, M122Y,
     * M122Z, M310A, MONMG; lane 2, SYSTEM on terminal 1, 2026-12-23; nd-lang
     * docs/measurements/moncall-122b-wait0-sweep-nd100-2026-12-23.md): the numbers in nd100_wait0_input were reserved
     * (A 0 at P+1, given back with 123B); every other number came back at once at P+1 with A 177777B, among them
     * numbers the ND-500 list (MC28, wait flag 1) has as reserved (373B-377B, 500B, 501B, 503B-507B, 517B, 521B, 527B,
     * 532B-537B, 544B-553B, 561B, 562B, 600B-602B); why the two lists differ is not known (BUGS M2). 276B (190, held
     * by a system RT program, GTNU) did not come back in two runs: SINTRAN III waits there (the branch above).
     * 3400B and up is not answered: SINTRAN's lookup LOGPH (010376, L07 carve) takes groups up to 37B (3777B), but
     * groups 34B-37B are generated empty, so 3400B-3777B read the words after the table and 3403B reserves an RT
     * description whose release stops the machine (nd-lang moncalls-122b-rootcause-2026-11-30.md); above 3777B
     * LOGPH gives no device and the worker goes to its error exit 037223, whose answer was not measured. */
    /* 276B (190) input, wait flag 0, from an ND-100 program that is no RT program: nd-lang probe M276A (lane 2,
     * SYSTEM on terminal 1, 2026-12-24; docs/measurements/moncall-122b-wait0-sweep-nd100-2026-12-23.md) did not
     * come back in 120 s, and ESCAPE ended it with USER BREAK AT the call's return address (M122W stopped there twice
     * too). The device is held by one of the system's RT programs (140B, probe GTNU) and nothing gives it back, so
     * the call waits for it with no limit; the run's stop (ESCAPE) ends the wait. Woken without the stop, it waits
     * again: no holder here ever gives 276B back. */
    if (a->WaitFlag == 0u && io_flag == 0u && device_no == 0276u && mon_session()->rt_program == NULL) {
        if (!ctx->waits_made) {
            mon_request_halt(ctx, "ReserveResource (122B) of 276B with wait flag 0 waits for the device; no run "
                                  "library makes the wait");
            return MON_ERROR;
        }
        const MonCallWait w = {mon_wait_time, (void*)ctx->run_stop, 0, "122B ReserveResource: 276B is held", -1};
        mon_request_wait(ctx, &w);
        return MON_SUCCESS;
    }
    if (a->WaitFlag == 0u && io_flag == 0u && device_no <= 03377u && device_no != 0276u &&
        mon_session()->rt_program == NULL) {
        if (!nd100_wait0_input_reserved(device_no)) {
            a->Status = 0177777u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (mon_reserve_device(device_no, 0u, false) != 0) {
            mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program, wait flag 0: waiting for a busy "
                                  "device was not measured");
            return MON_ERROR;
        }
        a->Status = 0u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Wait flag 0, OUTPUT part, from an ND-100 program, every number 0 to 377B (nd-lang probes M122O, M122P; lane 2,
     * SYSTEM on terminal 1, 2026-12-24): the numbers in nd100_wait0_output were reserved (A 0 at P+1, given back with
     * 123B), every other one came back at once at P+1 with A 177777B. 276B was reserved in the output part, where the
     * input part waits for its holder. M122O came back to @ after 371B with no E printed (its last line); M122P,
     * started at 372B, ran to the end; why M122O ended there is not known (BUGS M2). A reserved number that is busy
     * (another program holds it) was not measured and stops by name; 400B and up stays unmeasured. */
    if (a->WaitFlag == 0u && io_flag == 1u && device_no <= 0377u && mon_session()->rt_program == NULL) {
        if (!nd100_wait0_output_reserved(device_no)) {
            a->Status = 0177777u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (mon_reserve_device(device_no, 1u, false) != 0) {
            mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program, wait flag 0, output part: waiting for "
                                  "a busy device was not measured");
            return MON_ERROR;
        }
        a->Status = 0u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Wait flag 0 on a device that is free: measured from an ND-100 program (nd-lang probe MONIR, lane 2, SYSTEM
     * on terminal 1, 2026-12-14): device 1223B input part, the call NOTIS-IR-SW-G makes, came back at once at P+1
     * with A 0, as with wait flag 1. So it is reserved at once here too. A busy device with wait flag 0 (SINTRAN
     * would hold the program until it is free) was not measured and stops by name. Only 1223B is answered here: the
     * sweeps M122W to M122Y showed that the ND-100 program's answers with wait flag 0 are not the ND-500 list's
     * (0 to 777B are answered above), so the list is not used for other numbers (BUGS M2). */
    if (a->WaitFlag == 0u && io_flag == 0u && device_no == 01223u && measured_device(device_no, io_flag) == 1 &&
        mon_session()->rt_program == NULL) {
        if (mon_reserve_device(device_no, (uint8_t)io_flag, false) != 0) {
            mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program, wait flag 0: waiting for a busy "
                                  "device was not measured");
            return MON_ERROR;
        }
        a->Status = 0u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Part and wait flag 113004B, SERVER-ADM's call: its list holds the addresses (own terminal), 0, 0, so SINTRAN
     * reads the device from the word at the terminal number and the part and wait flag from word 0, 113004B in that
     * program (nd-lang probe MRSW and SERVER-ADM under the debugger, lane 2, SYSTEM on terminal 1, 2026-12-22;
     * docs/measurements/moncall-122b-own-terminal-lane2-2026-12-22.md). Device 0 (word 1 there) and 135004B (word 44B
     * under sintranx) came back at once at P+1 with A 177777B, and SERVER-ADM went on to "Server system   :". 44B and 1
     * with that part gave A 0, but which part they reserved was not seen, so they stop below. */
    if (io_flag == 0113004u && a->WaitFlag == 0113004u && (device_no == 0u || device_no == 0135004u) &&
        mon_session()->rt_program == NULL) {
        a->Status = 0177777u;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Input part and wait flag 113004B, SERVER-ADM's SECOND call: after the first gave 177777B it stores 1 in the list's
     * part address, so SINTRAN reads the part from word 1 (0 in that program) and the wait flag from word 0 (113004B).
     * nd-lang probe MRSX, lane 2, SYSTEM on terminal 1, 2026-12-23 (docs/measurements/moncall-122b-own-terminal-lane2-
     * 2026-12-22.md, section MRSX): device 135004B (word 44B under sintranx) and device 0 (word 1 on lane 2) came back at
     * once at P+1 with A 177777B; devices 44B and 1 with A 0, and 123B of the same device and input part after each gave
     * A 0, so it was the input part that was reserved. A busy device with this wait flag was not measured: it stops. */
    if (io_flag == 0u && a->WaitFlag == 0113004u && mon_session()->rt_program == NULL) {
        if (device_no == 0u || device_no == 0135004u) {
            a->Status = 0177777u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (device_no == 1u || device_no == 044u) {
            if (mon_reserve_device(device_no, 0u, false) != 0) {
                mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program, wait flag 113004B: a busy "
                                      "device was not measured");
                return MON_ERROR;
            }
            a->Status = 0u;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
    }
    if (a->WaitFlag != 1u || io_flag > 1u || measured_device(device_no, io_flag) < 0) {
        mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program: this device, part or wait "
                              "flag was not measured");
        return MON_ERROR;
    }
    /* An RT program (MonSession.rt_program) asking for device 1 got -1 in both parts with the console
     * logged in (nd-lang probe DEV1B, lane 2 run 3, rt-loading-lane2-2026-12-05.md section 4): the
     * console's user holds it, as mon_reserve_device answers. With nobody logged in on the console it
     * was not measured, nor device 2 (the error device) from an RT program. */
    if (mon_session()->rt_program != NULL && device_no == 2u) {
        mon_request_halt(ctx, "ReserveResource (122B) of device 2 from an RT program: not measured");
        return MON_ERROR;
    }
    if (mon_session()->rt_program != NULL && device_no == 1u && !mon_console_user_on()) {
        mon_request_halt(ctx, "ReserveResource (122B) of the console's device from an RT program with "
                              "nobody logged in on the console: not measured");
        return MON_ERROR;
    }
    const int status = measured_device(device_no, io_flag) == 0 ? -1
                     : mon_reserve_device(device_no, (uint8_t)io_flag, false);
    if (status < -1) {
        mon_request_halt(ctx, "ReserveResource (122B) from an ND-100 program: an answer other than 0 and -1 was not measured");
        return MON_ERROR;
    }
    a->Status = (uint16_t)status;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
