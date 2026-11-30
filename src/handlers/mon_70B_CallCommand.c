/*
 * MON 70B (56 decimal): CallCommand (COMMND)
 *
 * Executes a SINTRAN III command from a program (ND-860228.2 EN, page 99).
 *
 * ndmonlib has no command processor of its own. It hands the command text to the runner
 * the frontend registered with mon_set_call_command(): nd500x and the nd-lang host runtime
 * both run it with mon_command_run() (include/ndmon/mon_command.h), which carries out the
 * commands measured under SINTRAN III. Without a runner, or for a command the runner does
 * not have, the call stops the program by name: no made-up answer.
 *
 * What SINTRAN III did, measured (lane 2: SINTRAN III VSX/500 L on nd100x with its
 * emulated ND-5000, a PLANC-500 program, MONITOR_CALL(70B, s) with s a BYTES ending in an
 * apostrophe; nd-lang docs/measurements/moncalls-m10-2026-11-30.md, probes MC41 to MC44,
 * and moncalls-m8-2026-11-30.md, MC30 and MC31):
 *   - CREATE-FILE made the file and printed nothing;
 *   - FILE ALREADY EXISTS, ILLEGAL CHARACTER IN PARAMETER and NOT DECIMAL NUMBER were
 *     printed for the commands that failed;
 *   - not one of them took the error return, and the program went on each time - the
 *     manual's "the program terminates if an error occurs" did not happen for these.
 *   - a name that is no command an ND-500 program may give, or that fits more than one of
 *     them, gave the error return 174B and printed nothing (nd-lang tests/moncall M70 cases
 *     05, 06, 09 to 12; the lists and the matching rule: include/ndmon/mon_command.h).
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_log.h"
#include "ndmon/mon_command.h"
#include <stdio.h>

static MonCallCommandFn g_call_cmd = NULL;

void mon_set_call_command(MonCallCommandFn fn) {
    g_call_cmd = fn;
}

MonResult mon_70B_CallCommand(MonContext* ctx) {
    static char reason[200]; /* halt_reason is kept as a pointer */
    char command[160];       /* the M-version buffer holds 150 characters */
    char why[120];
    const char* matched = NULL;
    int match;
    int r;

    if (ctx->arg_count != 1u) {
        snprintf(reason, sizeof reason, "CallCommand (70B): %u parameters; only one, the "
                 "command, was measured", ctx->arg_count);
        mon_command_record("", MON_COMMAND_NO_SUCH, NULL, MON_COMMAND_ACT_STOPPED, reason);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    /* The same two forms 317B reads: a [Length:4][Pointer:4] descriptor, else the text
     * at the address itself. */
    if (mon_read_descriptor_string(ctx, 0, command, sizeof command) <= 0) {
        mon_read_sintran_string(ctx, 0, command, sizeof command);
    }
    /* Every call is recorded (mon_command_record): the text, the command it names and what
     * was done, so the commands real programs ask for can be seen. */
    match = mon_command_match(command, &matched);

    if (!g_call_cmd) {
        snprintf(reason, sizeof reason, "CallCommand (70B): no command runner in this "
                 "frontend for '%.60s'", command);
        mon_command_record(command, match, matched, MON_COMMAND_ACT_STOPPED,
                           "no command runner in this frontend");
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    why[0] = '\0';
    r = g_call_cmd(ctx->cpu, ctx->machine, command, why, sizeof why);
    if (r == 0 && match != 0) {
        /* A runner that says it carried out a line whose name is no ND-500 command: that
         * answer was not measured, so the program stops by name, never a silent success. */
        snprintf(reason, sizeof reason, "CallCommand (70B): the runner answered done for "
                 "'%.60s', which names no command an ND-500 program may give", command);
        mon_command_record(command, match, matched, MON_COMMAND_ACT_STOPPED,
                           "the runner answered done for a name that is no command");
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (r == MON_COMMAND_NO_SUCH || r == MON_COMMAND_AMBIGUOUS) {
        mon_command_record(command, r, NULL, MON_COMMAND_ACT_REFUSED, why);
        /* An ND-500 program, a name that fits none, or more than one, of the commands an
         * ND-500 program may give: SINTRAN III gave the error return 174B and printed
         * nothing (nd-lang tests/moncall M70 cases 05, 06, 09 to 12, lane 2). This handler
         * is reached from the ND-500 only; there is no ND-100 calling form of 70B yet, and
         * the ND-100 answers otherwise (include/ndmon/mon_command.h). */
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }
    if (r != 0) {
        snprintf(reason, sizeof reason, "CallCommand (70B): '%.60s' is not carried out: %s",
                 command, why[0] ? why : "the runner does not have it");
        mon_command_record(command, match, matched, MON_COMMAND_ACT_STOPPED,
                           why[0] ? why : "the runner does not have it");
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    mon_command_record(command, match, matched, MON_COMMAND_ACT_DONE, NULL);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
