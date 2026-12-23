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

#include "mon_host_services.h"
#include "mon.h"
#include "mon_errors.h"
#include "mon_log.h"
#include "mon_session.h"
#include "ndmon/mon_command.h"
#include "mon_calling_gen.h"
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

    MonSessionHooks own_hooks;
    const MonSessionHooks* own = &own_hooks;
    mon_session_hooks_of(mon_session(), &own_hooks);
    if (!g_call_cmd && !own->call_command) {
        snprintf(reason, sizeof reason, "CallCommand (70B): no command runner in this "
                 "frontend for '%.60s'", command);
        mon_command_record(command, match, matched, MON_COMMAND_ACT_STOPPED,
                           "no command runner in this frontend");
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    why[0] = '\0';
    r = own->call_command
        ? own->call_command(own->host, ctx->cpu, ctx->machine, command, why, sizeof why)
        : g_call_cmd(ctx->cpu, ctx->machine, command, why, sizeof why);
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
         * is reached from the ND-500 only; the ND-100 answers otherwise
         * (mon_work_70B_CallCommand below, mon_command_line_nd100). */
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

/* The ND-100 work part (the generated entry mon_nd100_70B: A the address of the text, back at
 * P+1). The text ends at the apostrophe, as in the manual example (ND-860228.2 EN p99); a text
 * with no apostrophe in its 103 bytes is those 103 bytes (lane 2, see below). The line is then
 * answered as SINTRAN III answered it from an ND-100 program (mon_command_line_nd100). */
MonResult mon_work_70B_CallCommand(MonContext* ctx, MonArgs_70B* a) {
    /* 317B's ND-100 work part comes here too (mon_317B_ExecuteCommand.c: COMSB and UECOM are one body in
     * SINTRAN III); a stop names the call the program made (lane B: UE-INSTALL-C's call at 76100B is 317B on
     * lane 2, where the stop had named 70B). */
    const char *const call =
        ctx->mon_number == 0317u ? "ExecuteCommand (317B)" : "CallCommand (70B)";
    char line[sizeof a->Command + 1u];
    uint32_t n = 0;
    while (n < a->Command_len && n < sizeof a->Command && (a->Command[n] & 0177u) != 047u) {
        line[n] = (char)(a->Command[n] & 0177u);   /* parity bit off, as SINTRAN reads text */
        n++;
    }
    /* No apostrophe in the bytes fetched: from an ND-100 program through 70B, the 103 bytes are the text. SINTRAN III
     * took up to 103 bytes (nd-lang probes MSLY, MSLZ and MSL0 on lane 2, 2026-12-23: COPY-FILE printed a source at
     * bytes 75-84 whole, one at 101-110 as its first three bytes and one from 111 on not at all). 317B the same (probe
     * UE8 on lane 2, 2026-12-23, new-planc tools/image/nd100-probes/UE8.MAC: 84 bytes and 0 bytes after them printed
     * the source and ILLEGAL CHARACTER IN PARAMETER, 110 bytes printed "KLM"). */
    if ((ctx->mon_number == 070u || ctx->mon_number == 0317u) && n == sizeof a->Command &&
        a->Command_len == sizeof a->Command)
    {
        /* the whole fetch is the line (the parity bits are off, as above) */
    }
    else if (n >= a->Command_len || n >= sizeof a->Command)
    {
        static char reason[160];
        snprintf(reason, sizeof reason,
                 "%s from an ND-100 program: no apostrophe in the text; "
                 "not measured",
                 call);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    line[n] = 0;
    /* A text that begins with a space: nothing carried out and nothing printed, back at P+1 with A D T X as
     * loaded. Measured on lane 2 with two texts that begin with two spaces (nd-lang probes MONSK, MONSL, MONSN,
     * docs/measurements/create-user-entry-and-escape-function-2026-12-09.md section 5): "  SABLE-ESCAPE-FUNCTION,",
     * the text the game SKATTEJAKT passes, and "  DISABLE-ESCAPE-FUNCTION,"; ESCAPE still broke the program after
     * either, where "DISABLE-ESCAPE-FUNCTION," turned it off. At the @ prompt the same text printed one empty
     * line; from a program nothing. */
    if (line[0] == ' ') {
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    return mon_command_line_nd100(ctx, line, 1, call);
}
