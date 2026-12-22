/*
 * MON Call Dispatcher
 *
 * Handles MON call registration and dispatch.
 */

#include "mon_xmsg.h"
#include "mon_call_log.h"
#include "mon.h"
#include "mon_calling.h"
#include "mon_terminal_input.h"
#include "mon_session.h"
#include "mon_dump.h"
#include "mon_file_table.h"
#include "mon_config.h"
#include "mon_clock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * REGISTRY STORAGE
 *
 * Simple hash table for O(1) lookup by MON number.
 * MON numbers range from 0 to ~500 (octal 0 to ~764B).
 * ========================================================================= */

#define MON_REGISTRY_SIZE 512

static MonRegistryEntry* g_registry[MON_REGISTRY_SIZE];
static int g_registry_count = 0;

/* Behavior settings */
static MonUnimplBehavior g_unimpl_behavior = MON_UNIMPL_BREAK;  /* Default: break on unimpl */
static MonUnimplBehavior g_inprogress_behavior = MON_UNIMPL_CONTINUE;  /* Default: continue on in-progress */

/* =========================================================================
 * INITIALIZATION
 * ========================================================================= */

void mon_init(void) {
    /* Clear registry, also one an earlier mon_init filled */
    mon_shutdown();

    /* The emulated SINTRAN III starts here: 11B GetBasicTime counts from this moment. */
    mon_clock_system_start();

    /* Optional deterministic clock for reproducible runs / cross-emulator diff.
     * ND500X_PIN_CLOCK unset  -> real host clock (real-machine behaviour).
     * ND500X_PIN_CLOCK=1      -> pin to the agreed 1990-01-01 12:00:00 UTC.
     * ND500X_PIN_CLOCK=<secs> -> pin to that Unix epoch (UTC). */
    const char* pin = getenv("ND500X_PIN_CLOCK");
    if (pin && pin[0] != '\0') {
        char* end = NULL;
        long long secs = strtoll(pin, &end, 10);
        if (end && *end == '\0' && secs > 1) {
            mon_clock_set_deterministic((time_t)secs);
        } else {
            mon_clock_set_deterministic(MON_CLOCK_PINNED_EPOCH_DEFAULT);
        }
        mon_log(MON_LOG_INFO, "MON clock PINNED (deterministic) at epoch %ld UTC",
                (long)mon_clock_now());
    }

    /* Register all handlers from generated code */
    mon_register_all_handlers();

    /* Initialize file table */
    mon_file_table_init();

    /* Register cleanup handler for atexit */
    mon_file_table_register_cleanup();

    /* Open default scratch file if enabled, for the session served (the console) while it is on the list:
     * a session off the list has no terminal and holds no scratch file (mon_session_remove,
     * mon_file_table_close_terminal_scratch). The console is put on the list only the first time
     * mon_system() is used; a host without a console (sintranx) takes it off after mon_init. Started a
     * second time in one process, mon_init opened SCRATCH01 for the console off the list, nothing closed
     * it, and the first terminal's open of SCRATCH01 was refused as open by another (-2109; sintranx BUGS
     * S107; test_sessions second_start_without_console). */
    if (mon_config_get_auto_scratch_64() && mon_session()->listed) {
        int file_num = mon_open_terminal_scratch_file();  /* the terminal's, kept (100B) */
        if (file_num < 0) {
            mon_log(MON_LOG_WARN, "Failed to open default scratch file 64");
        }
    }

    mon_log(MON_LOG_INFO, "MON subsystem initialized with %d handlers", g_registry_count);
}

void mon_shutdown(void) {
    /* Free registry entries */
    for (int i = 0; i < MON_REGISTRY_SIZE; i++) {
        if (g_registry[i]) {
            free(g_registry[i]);
            g_registry[i] = NULL;
        }
    }
    g_registry_count = 0;
    /* The console session's files are given back, as the exit handler gives them back
     * (mon_file_table_cleanup, without its log-out): the terminal's scratch file mon_init opened
     * is closed and kept on the disk, other scratch files are deleted, the rest closed. A file
     * left open after a stop cannot be deleted on Windows (sintranx unit core, errno 13). */
    MonSession* before = mon_session_serve(&mon_system()->console);
    mon_close_all_scratch_files();
    mon_file_table_reset();
    (void)mon_session_serve(before);
    mon_nd100_clear_host_calls();
    mon_xmsg_system_stop();   /* a new SINTRAN III: XMSG not started until the host starts it */
    mon_nd500_forget();       /* a new SINTRAN III: its ND-500 CPUs not started (mon_nd500_state.h) */
}

/* =========================================================================
 * HANDLER REGISTRATION
 * ========================================================================= */

void mon_register(
    uint32_t mon_number,
    const char* octal_str,
    const char* name,
    const char* long_name,
    const char* description,
    MonHandler handler,
    MonImplStatus status,
    uint8_t param_count)
{
    mon_register_ex(mon_number, octal_str, name, long_name, description, NULL,
                    handler, status, param_count);
}

void mon_register_ex(
    uint32_t mon_number,
    const char* octal_str,
    const char* name,
    const char* long_name,
    const char* description,
    const char* params_desc,
    MonHandler handler,
    MonImplStatus status,
    uint8_t param_count)
{
    if (mon_number >= MON_REGISTRY_SIZE) {
        mon_log(MON_LOG_ERROR, "MON %u (%s) exceeds registry size", mon_number, octal_str);
        return;
    }

    /* Allocate entry */
    MonRegistryEntry* entry = (MonRegistryEntry*)malloc(sizeof(MonRegistryEntry));
    if (!entry) {
        mon_log(MON_LOG_ERROR, "Failed to allocate registry entry for MON %u", mon_number);
        return;
    }

    entry->mon_number = mon_number;
    entry->octal_str = octal_str;
    entry->name = name;
    entry->long_name = long_name;
    entry->description = description;
    entry->params_desc = params_desc;
    entry->handler = handler;
    entry->status = status;
    entry->param_count = param_count;
    entry->nd100_compat = 1;  /* Default to compatible */
    entry->nd500_compat = 1;

    /* Replacing an existing entry does not add to the count */
    if (g_registry[mon_number]) {
        free(g_registry[mon_number]);
    } else {
        g_registry_count++;
    }

    g_registry[mon_number] = entry;
}

/* =========================================================================
 * MON CALL DISPATCH
 * ========================================================================= */

static MonResult dispatch_call(MonContext* ctx) {
    if (mon_session_call_refused(ctx)) return MON_ERROR;

    /* Lookup handler */
    MonRegistryEntry* entry = NULL;
    if (ctx->mon_number < MON_REGISTRY_SIZE) {
        entry = g_registry[ctx->mon_number];
    }

    /* Convert MON number to octal for logging */
    char octal[16];
    snprintf(octal, sizeof(octal), "%oB", ctx->mon_number);

    /* =====================================================================
     * HANDLE UNIMPLEMENTED MON CALLS
     * ===================================================================== */

    if (!entry || entry->status == MON_STATUS_NOT_IMPLEMENTED) {
        mon_log(MON_LOG_ERROR,
                "=== UNIMPLEMENTED MON CALL ===");
        mon_log(MON_LOG_ERROR,
                "  MON %s (%s) called",
                octal,
                entry ? entry->name : "UNKNOWN");
        mon_log(MON_LOG_ERROR,
                "  Return PC: 0x%08X",
                ctx->return_address);
        mon_log(MON_LOG_ERROR,
                "  Arguments: %u",
                ctx->arg_count);

        /* Log argument addresses at DEBUG level */
        if (mon_log_get_level() >= MON_LOG_DEBUG) {
            for (uint32_t i = 0; i < ctx->arg_count && i < 8; i++) {
                mon_log(MON_LOG_DEBUG,
                        "    Arg[%u] @ 0x%08X",
                        i, ctx->arg_addresses[i]);
            }
        }

        mon_log(MON_LOG_ERROR,
                "  Please implement this MON call!");

        /* Apply unimplemented behavior */
        switch (g_unimpl_behavior) {
            case MON_UNIMPL_BREAK:
                ctx->break_requested = 1;
                ctx->halt_reason = "Unimplemented MON call";
                break;
            case MON_UNIMPL_HALT:
                ctx->halt_requested = 1;
                ctx->halt_reason = "Unimplemented MON call";
                break;
            case MON_UNIMPL_CONTINUE:
            default:
                /* Just continue with error */
                break;
        }

        /* Set K flag to indicate error */
        if (ctx->set_k_flag) {
            ctx->set_k_flag(ctx->cpu, 1);
        }

        return MON_ERROR;
    }

    /* =====================================================================
     * HANDLE IN-PROGRESS MON CALLS
     * ===================================================================== */

    if (entry->status == MON_STATUS_IN_PROGRESS) {
        mon_log(MON_LOG_WARN,
                "=== IN-PROGRESS MON CALL ===");
        mon_log(MON_LOG_WARN,
                "  MON %s %s - implementation incomplete",
                octal, entry->name);

        /* Apply in-progress behavior */
        if (g_inprogress_behavior == MON_UNIMPL_BREAK) {
            ctx->break_requested = 1;
        } else if (g_inprogress_behavior == MON_UNIMPL_HALT) {
            ctx->halt_requested = 1;
            ctx->halt_reason = "In-progress MON call";
        }
        /* Continue to execute the handler anyway */
    }

    /* =====================================================================
     * LOG ENTRY
     * ===================================================================== */

    mon_log_entry(ctx, entry->name);

    /* =====================================================================
     * CALL THE HANDLER
     * ===================================================================== */

    MonResult result = MON_ERROR;

    if (entry->handler) {
        result = entry->handler(ctx);
    } else {
        mon_log(MON_LOG_ERROR, "MON %s has no handler function", octal);
        ctx->break_requested = 1;
    }

    /* =====================================================================
     * LOG EXIT
     * ===================================================================== */

    mon_log_exit(ctx, entry->name, result);

    return result;
}

/* The session ctx->session is served for the length of the call (mon_session.h). */
MonResult mon_dispatch(MonContext* ctx) {
    if (!ctx) {
        return MON_ERROR;
    }
    MonSession* before = mon_session_serve(ctx->session);
    /* The bytes typed since the last call come in through the terminal driver now
     * (mon_terminal_input.h, BUGS.md M36). */
    mon_tin_arrive();
    MonCallLogRecord log;
    mon_call_log_begin(&log, ctx, NULL);
    const uint32_t kept = mon_call_ring_begin(ctx, NULL);
    MonResult r = dispatch_call(ctx);
    mon_call_ring_end(kept, ctx, (int)r, NULL);
    mon_call_log_end(&log, r);
    /* Question 30: a call that asked for a wait leaves the session marked as inside a monitor call
     * that waits, until its next call is taken (MonSession.mon_call_waits). */
    {
        MonSession *served = mon_session();
        if (served != NULL)
        {
            served->mon_call_waits = (r == MON_SUCCESS && ctx->wait_requested != 0);
            served->mon_call_waits_number = served->mon_call_waits ? ctx->mon_number : 0u;
        }
    }
    (void)mon_session_serve(before);
    return r;
}

/* =========================================================================
 * BEHAVIOR CONFIGURATION
 * ========================================================================= */

void mon_set_unimpl_behavior(MonUnimplBehavior behavior) {
    g_unimpl_behavior = behavior;
}

MonUnimplBehavior mon_get_unimpl_behavior(void) {
    return g_unimpl_behavior;
}

void mon_set_inprogress_behavior(MonUnimplBehavior behavior) {
    g_inprogress_behavior = behavior;
}

MonUnimplBehavior mon_get_inprogress_behavior(void) {
    return g_inprogress_behavior;
}

/* =========================================================================
 * INFORMATION QUERIES
 * ========================================================================= */

const char* mon_get_name(uint32_t mon_number) {
    if (mon_number < MON_REGISTRY_SIZE && g_registry[mon_number]) {
        return g_registry[mon_number]->name;
    }
    return NULL;
}

const char* mon_get_long_name(uint32_t mon_number) {
    if (mon_number < MON_REGISTRY_SIZE && g_registry[mon_number]) {
        return g_registry[mon_number]->long_name;
    }
    return NULL;
}

const char* mon_get_octal(uint32_t mon_number) {
    if (mon_number < MON_REGISTRY_SIZE && g_registry[mon_number]) {
        return g_registry[mon_number]->octal_str;
    }
    return NULL;
}

MonImplStatus mon_get_status(uint32_t mon_number) {
    if (mon_number < MON_REGISTRY_SIZE && g_registry[mon_number]) {
        return g_registry[mon_number]->status;
    }
    return MON_STATUS_NOT_IMPLEMENTED;
}

int mon_is_implemented(uint32_t mon_number) {
    MonImplStatus status = mon_get_status(mon_number);
    return status >= MON_STATUS_IN_PROGRESS;
}

int mon_is_validated(uint32_t mon_number) {
    return mon_get_status(mon_number) == MON_STATUS_VALIDATED;
}

const MonRegistryEntry* mon_get_entry(uint32_t mon_number) {
    if (mon_number < MON_REGISTRY_SIZE) {
        return g_registry[mon_number];
    }
    return NULL;
}

const MonRegistryEntry* mon_get_entry_by_name(const char* name) {
    if (!name) return NULL;
    for (int i = 0; i < MON_REGISTRY_SIZE; i++) {
        if (g_registry[i]) {
            /* Check short name (case-insensitive) */
            if (g_registry[i]->name && strcasecmp(g_registry[i]->name, name) == 0) {
                return g_registry[i];
            }
            /* Check long name (case-insensitive) */
            if (g_registry[i]->long_name && strcasecmp(g_registry[i]->long_name, name) == 0) {
                return g_registry[i];
            }
        }
    }
    return NULL;
}

/* =========================================================================
 * STATUS ENUMERATION
 * ========================================================================= */

int mon_count_by_status(MonImplStatus status) {
    int count = 0;
    for (int i = 0; i < MON_REGISTRY_SIZE; i++) {
        if (g_registry[i] && g_registry[i]->status == status) {
            count++;
        }
    }
    return count;
}

int mon_get_total_count(void) {
    return g_registry_count;
}

void mon_enumerate_by_status(MonImplStatus status, MonEnumCallback callback, void* user_data) {
    if (!callback) return;

    for (int i = 0; i < MON_REGISTRY_SIZE; i++) {
        if (g_registry[i] && g_registry[i]->status == status) {
            callback(g_registry[i], user_data);
        }
    }
}

void mon_list_by_status(MonImplStatus status) {
    const char* status_name;
    switch (status) {
        case MON_STATUS_NOT_IMPLEMENTED: status_name = "NOT_IMPLEMENTED"; break;
        case MON_STATUS_IN_PROGRESS:     status_name = "IN_PROGRESS"; break;
        case MON_STATUS_VALIDATED:       status_name = "VALIDATED"; break;
        default:                         status_name = "UNKNOWN"; break;
    }

    int count = mon_count_by_status(status);
    mon_log(MON_LOG_INFO, "%s MON calls (%d):", status_name, count);

    for (int i = 0; i < MON_REGISTRY_SIZE; i++) {
        if (g_registry[i] && g_registry[i]->status == status) {
            mon_log(MON_LOG_INFO, "  %s %-12s %s",
                    g_registry[i]->octal_str,
                    g_registry[i]->name,
                    g_registry[i]->long_name ? g_registry[i]->long_name : "");
        }
    }
}
