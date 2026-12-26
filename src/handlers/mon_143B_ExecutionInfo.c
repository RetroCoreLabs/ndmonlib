/*
 * MON 143B [RSIO/ExecutionInfo]
 *
 * Gets information about the execution of the calling program. You are told
 * whether the program executes interactively, as a batch or mode job, or as
 * an RT program. The monitor call returns some additional information for
 * non-RT programs, consisting of the command input file, the command output
 * file, and the directory index and user index of the program's owner.
 *
 * Parameters (all are 32-bit WORD on ND-500):
 *   [O] ExecutionMode (W INTEGER): Execution mode:
 *       0 = interactive program
 *       1 = batch job
 *       2 = mode job
 *       3 = RT program
 *   [O] InputDev (W INTEGER): Logical device number for command input.
 *       Terminal number for interactive, file number for batch/mode.
 *   [O] OutputDev (W INTEGER): Logical device number for command output.
 *       Terminal number for interactive, file number for batch/mode.
 *   [O] UserIndex (W INTEGER): Directory and user index of program's owner.
 *       Bits 8-15 = directory index, bits 0-7 = user index.
 *
 * Note: On ND-500, INTEGER = 32-bit Word (W type).
 *       On ND-100, INTEGER = 16-bit Halfword (H type).
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 *
 * D and T for an interactive program, measured on lane 2 (real SINTRAN III L07, base8, MON trace in
 * MON lane low's kept boots): the console, terminal 1, gave D = T = 1 (boot 100). Terminal 39 gave
 * D = T = 47B, which is 39 written in octal (boots 24 and 160, rows MLB24 and MLB160). Both times A was
 * 0, X was 0, and the call came back at P+1. So D = T = the terminal's own number.
 * In the L07 carve (RSIO 051430B in 003-S3CP, reached through MCTAB[143B] 005763B), D and T are one
 * word of SINTRAN's record for the caller's terminal. That word is set when the system is
 * generated, so the rule holds for this generation. Other terminals (36 among them) were not
 * measured.
 */

#include "mon_mode.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include "mon_calling_gen.h"

/* Default execution environment settings.
 *
 * INPUT DEV = 1 (the TERMINAL), changed 2026-07-16 - previously 0.
 *
 * Its own documented contract (above) says InputDev is the "Terminal number for
 * interactive, file number for batch/mode". We report ExecutionMode = 0
 * (interactive) and OutputDev = 1 (terminal), so InputDev = 0 (the SINTRAN
 * command buffer = the BATCH channel) was self-inconsistent: it told an
 * interactive program to take its commands from the batch channel.
 *
 * Byte-verified consequence of the old value: the ND LINKER believed its command
 * input was device 0, issued 1B INBT on it, found it empty and blocked forever.
 * Feeding device 0 instead forced it into its BATCH dialogue ("Batch abortion
 * (Yes,No)Yes") where it spun without ever consuming the fed commands.
 *
 * COUPLED CHANGE - do not ship this alone: with InputDev = 1 the linker takes
 * its interactive path and immediately calls MON 511B DVIO. Before 511B existed
 * that traded a hang for an unimplemented-MON stop, which is why this was probed
 * and REVERTED twice (2026-07-15). It lands only together with
 * handlers/mon_511B_DVIO.c.
 */
#define DEFAULT_EXEC_MODE       0       /* Interactive program (0=interactive, 3=RT) */
/* InputDev and OutputDev: the terminal's logical device number, 1 at the console and 47B at terminal 39
 * (nd-lang probe MONTN, ND-100 programs on lane 2; from an ND-500 program at another terminal than the
 * console inference). */

/* The owner's directory index and user index: SINTRAN III gives the ones in the user's
 * entry in the user file (measured on lane 2 - SINTRAN III VSX/500 L under nd100x with
 * its ND-5000 - with PLANC-500 through #MON_P: SYSTEM 0 1 1 0, probe MC25; LANE2, slot
 * [011], 0 1 1 9, probe MC29; M8C, slot [013], 0 1 1 11, probe MC31; nd-lang
 * docs/measurements/moncalls-m8-2026-11-30.md). The host tree has no user file, so the
 * indexes come from USERS.JSON in the SINTRAN root (mon_config_get_user_index).
 * This handler gave 401B (directory 1, user 1) for every user until 2026-11-30, a
 * number nothing measured (BUGS.md M8). A user the list does not name stops the call by
 * name: there is no index to give that SINTRAN would give. */
/* The ND-500 entry the registry calls: the generated fetch, the work below, the generated return
 * (each of the four written as a 32-bit word when its argument is there). The ND-100 entry
 * mon_nd100_143B gives A the mode, T the input, D the output, X the index, back at P+1. Both
 * come from the calling: block of 143B_ExecutionInfo.yaml. */
MonResult mon_143B_ExecutionInfo(MonContext* ctx) {
    return mon_nd500_143B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_143B_ExecutionInfo(MonContext* ctx, MonArgs_143B* a) {
    uint32_t exec_mode = DEFAULT_EXEC_MODE;
    uint32_t input_dev = mon_session()->terminal_no;
    uint32_t output_dev = mon_session()->terminal_no;
    uint32_t user_index;
    unsigned dir_idx = 0, usr_idx = 0;
    const char* user = mon_config_get_current_user();

    /* An RT program first: its answer is A 3 and D T X as loaded (MEXA, below), with no owner index in it, so a
     * current user USERS.JSON does not name does not stop it (UEXPS, the UE profile server, on sintranx m10). */
    if (mon_session()->rt_program != NULL) {
        a->ExecutionMode = 3;
        mon_log(MON_LOG_INFO, MON_ID_143B ": OUT: mode=3 (RT program), D T X as loaded");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (!mon_config_get_user_index(user, &dir_idx, &usr_idx)) {
        mon_log(MON_LOG_WARN, MON_ID_143B ": user %s has no index in %s/" MON_CONFIG_USER_FILE,
                user, mon_config_get_sintran_root());
        mon_request_halt(ctx, "ExecutionInfo (143B): the current user has no directory and "
                              "user index in " MON_CONFIG_USER_FILE " of the SINTRAN root, so the "
                              "index SINTRAN III would give is not known");
        return MON_ERROR;
    }
    user_index = ((uint32_t)dir_idx << 8) | (uint32_t)usr_idx;

    /* The kind of program (nd-lang probe MEXA, SYSTEM at terminal 1 on lane 2, D T X loaded 111111B 122222B
     * 133333B; docs/measurements/execution-info-kinds-lane2-2026-12-19.md):
     *   - an RT program: A 3, and D T X as loaded (the ND-100 fetch reads them into a, and they go back
     *     unchanged; an ND-500 program is never an RT program);
     *   - a MODE job at a terminal: A 2, T the mode file's number, D its output (the terminal's number, or the
     *     output file's), X the index;
     *   - a batch job: A 1, T the batch-input file (101B), D the output file (102B), X the index; a MODE inside
     *     it: A 1 still, T and D that MODE's files (103B, 104B). */
    int job_in = 0, job_out = 0;
    const int job = mon_mode_job_files(&job_in, &job_out);
    if (job != 0) {
        /* 1 while a batch job runs, also inside a MODE it starts (B-103 stays 1); 2 in a MODE job at a terminal.
         * T the file the commands come from, D the file the output goes to, the terminal's number for the
         * terminal (MEXA: MODE at the terminal 2 1 101B / 2 102B 101B, batch 1 102B 101B, MODE in batch
         * 1 104B 103B). */
        exec_mode = job == 2 ? 2u : 1u;   /* B-103: 2 a MODE job, 1 and -1 a batch job */
        input_dev = job_in == MON_MODE_JOB_TERMINAL ? input_dev : (uint32_t)job_in;
        output_dev = job_out == MON_MODE_JOB_TERMINAL ? output_dev : (uint32_t)job_out;
    }

    a->ExecutionMode = exec_mode;
    a->InputDev = input_dev;
    a->OutputDev = output_dev;
    a->UserIndex = user_index;

    mon_log(MON_LOG_INFO, MON_ID_143B ": IN: (none)");
    mon_log(MON_LOG_INFO, MON_ID_143B ": OUT: mode=%o, input=%o, output=%o, user_idx=%o (user %s)",
            exec_mode, input_dev, output_dev, user_index, user);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
