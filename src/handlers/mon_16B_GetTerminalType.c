/*
 * MON 16B (14 decimal): GetTerminalType (MGTTY)
 *
 * Gets the terminal type. The terminal type tells SINTRAN III how to handle a particular terminal. A wrong terminal type normally distorts the screen. The function-keys cannot be used.
 * 
 * - Appendix H lists the terminal types.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER2): input
 *   [O] TerminalType (INTEGER2): output
 */

#include "mon_mode.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_terminal_types.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"

/* Terminal type is SINTRAN STATE, not a constant.
 *
 * On a real system it lives in SINTRAN's per-terminal datafield and is set with
 * the @SET-TERMINAL-TYPE command; 16B MGTTY only REPORTS it. 17B MSTTY and
 * 336B function 101B write it.
 *
 * 0 means NOT SET, and a program that needs VTM then ASKS the user:
 *
 *     Terminal type 000 is unknown.
 *     Available terminal types are: ...
 *     What is your terminal type?
 *
 * That is CORRECT SINTRAN behaviour, not a defect - do not "fix" it by inventing
 * a type in this handler.
 *
 * With nothing set the answer is 0, as SINTRAN III gave (nd-lang tests/moncall M16 cases 01
 * and 02, BUGS M24). The environment variables NDMON_TERMINAL_TYPE / ND500X_TERMINAL_TYPE
 * (mon_terminal_type_default) still give a start type when set. A front end sets the type
 * of a terminal it opens with mon_set_terminal_type, and the shells with SET-TERMINAL-TYPE
 * (mon_shell_set_terminal_type).
 *
 * The type->meaning mapping is NOT from a manual: Appendix H is not in the scanned document
 * set. It is read from the DDBTABLES menu (the VTM file) only.
 */

/* The ND-500 entry the registry calls: the generated fetch (fewer than 2 arguments is 157B),
 * the work below, the generated return (the type written to the second argument only on
 * success). The ND-100 entry (T = device; skip with the type in A, the code in A on error) is
 * mon_nd100_16B. Both are generated from the calling: block of 16B_GetTerminalType.yaml. */
MonResult mon_16B_GetTerminalType(MonContext* ctx) {
    return mon_nd500_16B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_16B_GetTerminalType(MonContext* ctx, MonArgs_16B* a) {
    uint32_t device_no = mon_file_terminal_device(a->DeviceNumber);
    mon_log(MON_LOG_DEBUG, MON_ID_16B ": IN: DeviceNumber=%o", device_no);


    /* SINTRAN III, a PLANC-500 program on the ND-5000, twice on two boots (nd-lang
     * tests/moncall M16, BUGS.md M15): devices 1 and 0 gave the type of the own terminal;
     * 777B, 100B (the scratch file) and 101B gave 1003B Error in monitor call, -1
     * (37777777777B) 174B Illegal parameter, the type argument not written. From an
     * ND-100 program 777B and 177777B gave 33B No such logical unit, 100B and 101B gave 2
     * Bad file number. Only devices 0 and 1 are terminals here; another terminal number
     * (no such terminal on this host) is not measured and is taken as no terminal - an
     * inference from 777B, 100B and 101B.
     *
     * This work part gives the codes the ND-100 program got (33B, 2). The ND-500 program got
     * 1003B for the same devices: the generated ND-500 return maps 33B and 2 to 1003B, from
     * the error_map of the YAML calling block (BUGS.md M24). The work part does not know which
     * CPU called and does not need to.
     * Which numbers are file numbers: 100B to 177B (FILE_NUMBER_MIN..FILE_NUMBER_MAX, the
     * file table's range). Only 100B and 101B are measured; 102B to 177B giving 2 as well is
     * an inference from that range. */
    if (device_no > 0177777u) {
        mon_log(MON_LOG_WARN, MON_ID_16B ": device %o above 177777B", device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }
    if (device_no >= FILE_NUMBER_MIN && device_no <= FILE_NUMBER_MAX) {
        mon_log(MON_LOG_WARN, MON_ID_16B ": device %o is a file number, no terminal", device_no);
        mon_set_error(ctx, MON_ERR_BAD_FILE_NUMBER);  /* 2; the ND-500 return makes it 1003B */
        return MON_ERROR;
    }
    /* Another terminal of the system: its type, 0 for one that nobody uses (44B, 60B... from terminals
     * 1 and 47B, nd-lang probe MONTN on lane 2, an ND-100 program; GET-TERMINAL-TYPE gave 0 too). */
    if (mon_is_other_terminal(device_no)) {
        a->TerminalType = (uint32_t)mon_terminal_type_free(device_no);   /* the terminal's record (GTPA) */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* An RT program has no terminal of its own: device 0 gave 33B, device 1 the console's type, at
     * P+1 and skip (nd-lang probe MEXA as an RT program on lane 2,
     * docs/measurements/execution-info-kinds-lane2-2026-12-19.md). In a batch job devices 0 and 1 gave
     * 240B (MEXA as a batch job); in a MODE job they are the terminal's, as at the terminal. */
    if (device_no == 0 && mon_session()->rt_program != NULL) {
        mon_set_error(ctx, MON_ERR_NO_SUCH_LOGICAL_UNIT);  /* 33B */
        return MON_ERROR;
    }
    if ((device_no == 0 || device_no == 1) && mon_mode_job_files(NULL, NULL) == 1) {
        mon_set_error(ctx, MON_ERR_ILLEGAL_DEVICE_TYPE);  /* 240B */
        return MON_ERROR;
    }
    if (device_no != 0 && device_no != 1) {
        mon_log(MON_LOG_WARN, MON_ID_16B ": device %o is no terminal", device_no);
        mon_set_error(ctx, MON_ERR_NO_SUCH_LOGICAL_UNIT);  /* 33B; the ND-500 return makes it 1003B */
        return MON_ERROR;
    }
    device_no = 1;  /* device 0 is the own terminal too (ND-860228.2 EN p505 notes) */

    /* First read for a device adopts the startup default, standing in for the
     * @SET-TERMINAL-TYPE an operator would have run. Once anything has SET the
     * type (17B MSTTY, 336B 101B), that value wins and round-trips. */
    int32_t type = mon_get_terminal_type(device_no);
    if (type == 0) {
        type = mon_terminal_type_default();
        if (type != 0) mon_set_terminal_type(device_no, type);
    }

    /* [O] TerminalType: written by the generated return (ND-500: the second argument; ND-100: A) */
    a->TerminalType = (uint32_t)type;
    mon_log(MON_LOG_DEBUG, MON_ID_16B ": OUT: TerminalType=%d", (int)type);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
