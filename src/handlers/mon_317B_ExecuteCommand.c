/*
 * MON 317B [UECOM/ExecuteCommand]
 *
 * Executes a SINTRAN III command. Specify the command name and the parameters
 * as a text string.
 *
 * - An error message is output if an error occurs. The program does not terminate.
 * - Some commands may destroy your program.
 * - Some commands have output, e.g. @LIST-FILES. This is displayed on the terminal.
 *
 * Parameters:
 *   [I] Command (STRING): SINTRAN III command to execute
 *
 * What SINTRAN III VSX/500 L did with each kind of line (lane 2, nd-lang
 * docs/measurements/moncall-317b-2026-11-30.md) is in mon_command_execute_317
 * (mon_command.h). A name that shortens a SYSTEM :DOM starts that program and
 * the caller does not come back; the frontend starts it through the function
 * registered with mon_set_execute_command(). A form not measured stops by name
 * (BUGS.md M25); every call is logged and counted (mon_command_record_317).
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon_host_services.h"
#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "ndmon/mon_command.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The frontend's program starter (mon_set_execute_command): it starts the program at
 * dom_path, with args as its command buffer, once the caller has ended. NULL when the
 * frontend cannot start programs. */
static MonExecuteCommandFn g_exec_cmd = NULL;

void mon_set_execute_command(MonExecuteCommandFn fn) {
    g_exec_cmd = fn;
}

MonResult mon_317B_ExecuteCommand(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, MON_ID_317B ": Missing parameters (need 1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* TEMP probe: dump the raw command descriptor and the memory it points at,
     * to map NC's UECOM argument layout (the CAT-500 invocation). */
    if (getenv("ND500X_UECOM_DUMP")) {
        uint32_t da = ctx->arg_addresses[0];
        mon_log(MON_LOG_WARN, MON_ID_317B ": arg0 desc @0x%08X", da);
        for (int w = 0; w < 4; w++) {
            uint32_t v = ctx->read_word(ctx->cpu, da + (uint32_t)(w*4));
            mon_log(MON_LOG_WARN, "   desc[%d] @0x%08X = 0x%08X", w, da + (uint32_t)(w*4), v);
        }
        /* Dump 64 bytes at the descriptor address itself (in case it IS the text) */
        char raw[65];
        for (int i = 0; i < 64; i++) {
            uint8_t b = ctx->read_byte(ctx->cpu, da + (uint32_t)i);
            raw[i] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
        }
        raw[64] = 0;
        mon_log(MON_LOG_WARN, "   bytes@desc: \"%s\"", raw);
        /* Dump what each descriptor word points at (candidates for the command text) */
        for (int w = 0; w < 3; w++) {
            uint32_t p = ctx->read_word(ctx->cpu, da + (uint32_t)(w*4));
            if (!p) continue;
            for (int i = 0; i < 64; i++) {
                uint8_t b = ctx->read_byte(ctx->cpu, p + (uint32_t)i);
                raw[i] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
            }
            raw[64] = 0;
            mon_log(MON_LOG_WARN, "   *desc[%d]=0x%08X: \"%s\"", w, p, raw);
        }
    }

    /* Read command string. NC passes the command as a [Length:4][Pointer:4]
     * descriptor (arg0 = {maxlen, cmd_ptr, ...}; the command text lives at the
     * pointer and is 0x27-terminated), e.g. "NC-A", "CAT-CAT5-B". Try that
     * descriptor form first; fall back to a direct read for callers that pass
     * the string inline. */
    char command[256];
    if (mon_read_descriptor_string(ctx, 0, command, sizeof(command)) <= 0) {
        mon_read_sintran_string(ctx, 0, command, sizeof(command));
    }

    mon_log(MON_LOG_INFO, MON_ID_317B ": IN: Command='%s'", command);

    /* What SINTRAN III does with the line: mon_command_execute_317 (mon_command.h) and
     * nd-lang docs/measurements/moncall-317b-2026-11-30.md. Every call is recorded
     * (mon_command_record_317) and counted in the end-of-run summary. */
    static char reason[200]; /* halt_reason is kept as a pointer */
    char dom_path[1024], why[160];
    const char* args = "";
    why[0] = '\0';
    int r = mon_command_execute_317(command, dom_path, sizeof dom_path, &args, why, sizeof why);
    if (r == MON_COMMAND_DONE) {
        /* A command carried out (TERMINAL-MODE), or "" and AMBIGUOUS FILE NAME printed; the
         * normal return, the caller goes on. */
        const char* matched = NULL;
        int is_command = mon_command_find(0, command, strcspn(command, " ,"), &matched) == 0;
        mon_command_record_317(command, MON_COMMAND_ACT_DONE,
                               is_command ? matched : "AMBIGUOUS FILE NAME");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (r == MON_COMMAND_END_PROGRAM) {
        /* The program ends, nothing started: an empty :PROG of the own user (BUGS M42, nd-lang probe G31E, lane 2;
         * mon_command_execute_317 printed NO SUCH PAGE). That its files are closed as at MON 0B is an inference. */
        mon_command_record_317(command, MON_COMMAND_ACT_DONE, "NO SUCH PAGE, caller ended");
        mon_file_table_close_all_for_exit(ctx);
        mon_request_halt(ctx, "ExecuteCommand (317B) of an empty program file: NO SUCH PAGE, the caller ends, "
                              "as under SINTRAN III");
        ctx->program_ended = 1;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (r == MON_COMMAND_START_PROGRAM) {
        MonSessionHooks own_hooks;
        const MonSessionHooks* own = &own_hooks;
        mon_session_hooks_of(mon_session(), &own_hooks);
        const bool can = own->execute_command || g_exec_cmd;
        const int s = own->execute_command
            ? own->execute_command(own->host, ctx->cpu, ctx->machine, dom_path, args)
            : g_exec_cmd ? g_exec_cmd(ctx->cpu, ctx->machine, dom_path, args) : -1;
        if (s == 0) {
            /* SINTRAN III did not go back to the caller (probes Q31I, Q31K, Q31O): the
             * caller ends here, as at its own end (MON 0B: its files closed), and the
             * frontend starts the program. That the caller's files are closed as at MON 0B
             * is an inference: what SINTRAN III does with them was not measured. */
            mon_command_record_317(command, MON_COMMAND_ACT_DONE, "program started, caller ended");
            mon_file_table_close_all_for_exit(ctx);
            mon_request_halt(ctx, "ExecuteCommand (317B) started another program; the caller "
                                  "ends, as under SINTRAN III");
            ctx->program_ended = 1;
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        snprintf(why, sizeof why, "%s", can ? "the frontend could not start the program"
                                                   : "no program starter in this frontend");
    }
    mon_command_record_317(command, MON_COMMAND_ACT_STOPPED, why);
    snprintf(reason, sizeof reason, "ExecuteCommand (317B): '%.60s': %.100s", command, why);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

/* The ND-100 entry mon_nd100_317B (generated from the calling: block of 317B_ExecuteCommand.yaml):
 * A the text ending in an apostrophe, back at P+1 with A D T X as loaded. On lane 2 (nd-lang probes
 * MONUR and MONUT, 2026-12-09) every text gave what 70B gave for it from an ND-100 program:
 * WHO-IS-ON, a name that is no program, TERMINAL-MODE, CC, CREATE-FILE (twice), DELETE-FILE, a
 * program name (started, the caller did not come back), and T 500B as T 2. The L07 carve has the
 * reason: COMSB (70B) and UECOM (317B) are one body entered with a different mode code (NDInsight
 * mon-analysis/317B-ExecuteCommand). So the line goes to the ND-100 work part of 70B; a stop names 317B (the work part reads
 * ctx->mon_number). */
MonResult mon_work_317B_ExecuteCommand(MonContext* ctx, MonArgs_317B* a) {
    MonArgs_70B c;
    memset(&c, 0, sizeof c);
    /* 317B holds 80 bytes (its calling block); 70B from an ND-100 program now holds 103 (MSLY, MSLZ, MSL0). Whether
     * 317B also takes 103 bytes of a text with no apostrophe is NOT VALIDATED, so only its own 80 are copied. */
    _Static_assert(sizeof(((MonArgs_317B *)0)->Command) <= sizeof(((MonArgs_70B *)0)->Command),
                   "317B text must fit the 70B work part");
    memcpy(c.Command, a->Command, sizeof a->Command);
    c.Command_len = a->Command_len;
    return mon_work_70B_CallCommand(ctx, &c);
}
