/*
 * Dispatcher tests - src/core/mon_dispatch.c.
 *
 * Covers what mon_dispatch() does with each registered status, the
 * unimplemented / in-progress behaviour settings, and the registry lookups.
 * Expected values are taken from mon_dispatch.c and from the registrations in
 * src/core/mon_registry.c.
 *
 * The fake handlers are registered at MON 600B (384 decimal). mon_registry.c
 * deliberately leaves 600B unregistered - nd500x serves it itself - so the
 * test does not replace a real handler.
 */

#include "unit/test_utils.h"
#include "mon_config.h"
#include "mon_file_table.h"
#include <stdio.h>
#include <string.h>

#define TEST_MON    0600   /* 384: not registered by mon_registry.c */
#define UNUSED_MON  0601   /* 385: not registered either */

static int handler_calls = 0;

static MonResult fake_handler(MonContext* ctx) {
    handler_calls++;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

static int k_flag_seen = -1;
static void spy_set_k_flag(void* cpu, int value) { (void)cpu; k_flag_seen = value; }

static void fresh(MonContext* ctx, uint32_t mon_number) {
    mock_init_ctx(ctx);
    ctx->set_k_flag = spy_set_k_flag;
    ctx->mon_number = mon_number;
    handler_calls = 0;
    k_flag_seen = -1;
}

static void reg(MonHandler handler, MonImplStatus status) {
    mon_register(TEST_MON, "600B", "TEST", "TestCall", "dispatcher test", handler, status, 0);
}

/* ---- registry lookups (real registrations from mon_registry.c) ---------- */

static void test_registry_lookups(void) {
    const char* name = mon_get_name(0);
    const char* octal = mon_get_octal(0);
    check(name && strcmp(name, "LEAVE") == 0, "MON 0B is registered with short name LEAVE");
    check(octal && strcmp(octal, "0B") == 0, "MON 0B octal string is \"0B\"");
    check(mon_get_status(0) == MON_STATUS_VALIDATED, "MON 0B is registered VALIDATED");
    check(mon_is_implemented(0) && mon_is_validated(0), "MON 0B counts as implemented and validated");

    check(mon_get_status(0101) == MON_STATUS_NOT_IMPLEMENTED, "MON 101B is registered NOT_IMPLEMENTED");
    check(!mon_is_implemented(0101), "MON 101B does not count as implemented");

    check(mon_get_entry(TEST_MON) == NULL, "MON 600B is not registered");
    check(mon_get_name(TEST_MON) == NULL, "name of an unregistered call is NULL");
    check(mon_get_status(TEST_MON) == MON_STATUS_NOT_IMPLEMENTED,
          "status of an unregistered call is NOT_IMPLEMENTED");
    check(mon_get_entry(512) == NULL && mon_get_name(512) == NULL,
          "numbers past the 512-entry registry return NULL");
}

/* ---- registry count ------------------------------------------------------ */

static void test_total_count(void) {
    int entries = 0;
    for (uint32_t n = 0; n < 512; n++) {
        if (mon_get_entry(n)) entries++;
    }
    check(mon_get_total_count() == entries,
          "total count equals the number of registered entries");

    reg(fake_handler, MON_STATUS_VALIDATED);
    check(mon_get_total_count() == entries + 1, "registering a new number adds 1 to the count");
    reg(fake_handler, MON_STATUS_IN_PROGRESS);
    check(mon_get_total_count() == entries + 1, "registering the same number again does not add to the count");
}

/* ---- default behaviour settings ----------------------------------------- */

static void test_defaults(void) {
    check(mon_get_unimpl_behavior() == MON_UNIMPL_BREAK, "default for unimplemented calls is BREAK");
    check(mon_get_inprogress_behavior() == MON_UNIMPL_CONTINUE, "default for in-progress calls is CONTINUE");
}

/* ---- dispatch by status -------------------------------------------------- */

static void test_not_implemented(void) {
    MonContext ctx;
    reg(fake_handler, MON_STATUS_NOT_IMPLEMENTED);

    mon_set_unimpl_behavior(MON_UNIMPL_CONTINUE);
    fresh(&ctx, TEST_MON);
    check(mon_dispatch(&ctx) == MON_ERROR, "NOT_IMPLEMENTED: dispatch returns MON_ERROR");
    check(handler_calls == 0, "NOT_IMPLEMENTED: the handler is NOT called");
    check(k_flag_seen == 1, "NOT_IMPLEMENTED: K flag is set");
    check(!ctx.break_requested && !ctx.halt_requested, "NOT_IMPLEMENTED + CONTINUE: no break, no halt");

    mon_set_unimpl_behavior(MON_UNIMPL_BREAK);
    fresh(&ctx, TEST_MON);
    mon_dispatch(&ctx);
    check(ctx.break_requested && !ctx.halt_requested, "NOT_IMPLEMENTED + BREAK: break requested");

    mon_set_unimpl_behavior(MON_UNIMPL_HALT);
    fresh(&ctx, TEST_MON);
    mon_dispatch(&ctx);
    check(ctx.halt_requested && !ctx.break_requested, "NOT_IMPLEMENTED + HALT: halt requested");

    mon_set_unimpl_behavior(MON_UNIMPL_CONTINUE);
}

static void test_in_progress(void) {
    MonContext ctx;
    reg(fake_handler, MON_STATUS_IN_PROGRESS);

    mon_set_inprogress_behavior(MON_UNIMPL_CONTINUE);
    fresh(&ctx, TEST_MON);
    check(mon_dispatch(&ctx) == MON_SUCCESS, "IN_PROGRESS: the handler's result is returned");
    check(handler_calls == 1, "IN_PROGRESS: the handler is called once");
    check(!ctx.break_requested && !ctx.halt_requested, "IN_PROGRESS + CONTINUE: no break, no halt");

    mon_set_inprogress_behavior(MON_UNIMPL_BREAK);
    fresh(&ctx, TEST_MON);
    mon_dispatch(&ctx);
    check(handler_calls == 1 && ctx.break_requested, "IN_PROGRESS + BREAK: handler still runs, break requested");

    mon_set_inprogress_behavior(MON_UNIMPL_HALT);
    fresh(&ctx, TEST_MON);
    mon_dispatch(&ctx);
    check(handler_calls == 1 && ctx.halt_requested, "IN_PROGRESS + HALT: handler still runs, halt requested");

    mon_set_inprogress_behavior(MON_UNIMPL_CONTINUE);
}

static void test_validated(void) {
    MonContext ctx;
    reg(fake_handler, MON_STATUS_VALIDATED);

    mon_set_inprogress_behavior(MON_UNIMPL_HALT);   /* must not apply to VALIDATED */
    fresh(&ctx, TEST_MON);
    check(mon_dispatch(&ctx) == MON_SUCCESS, "VALIDATED: the handler's result is returned");
    check(handler_calls == 1, "VALIDATED: the handler is called once");
    check(k_flag_seen == 0, "VALIDATED: the handler's mon_set_success clears K");
    check(!ctx.break_requested && !ctx.halt_requested, "VALIDATED: no break, no halt");
    mon_set_inprogress_behavior(MON_UNIMPL_CONTINUE);
}

/* A host program that carries out 175B UserDef5 itself, from an ND-500 program: mon_register over
 * the library's own "not implemented" registration, after mon_init. */
static MonResult waiting_handler(MonContext* ctx) {
    handler_calls++;
    ctx->wait_requested = 1;
    ctx->wait_device = 1;
    return MON_SUCCESS;
}
static int waits_for_byte, waits_for_new;
static int wait_any(void* c) { (void)c; waits_for_byte++; return 1; }
static int wait_new(void* c) { (void)c; waits_for_new++; return 1; }

static void test_host_registers_175B(void) {
    MonContext ctx;
    MonInputWait w;
    ConsoleIO con;
    const int count = mon_get_total_count();
    memset(&con, 0, sizeof con);
    con.wait_for_input = wait_any;
    con.wait_for_new_input = wait_new;

    check(mon_get_status(0175) == MON_STATUS_NOT_IMPLEMENTED, "175B starts as not implemented");
    mon_register(0175, "175B", "US5", "UserDef5", "the host's own", fake_handler,
                 MON_STATUS_VALIDATED, 0);
    check(mon_get_total_count() == count, "registering over 175B does not add to the count");
    fresh(&ctx, 0175);
    check(mon_dispatch(&ctx) == MON_SUCCESS && handler_calls == 1 && k_flag_seen == 0 &&
              !ctx.halt_requested && !ctx.break_requested,
          "175B: the host's handler runs");

    mon_register(0175, "175B", "US5", "UserDef5", "the host's own", waiting_handler,
                 MON_STATUS_VALIDATED, 0);
    fresh(&ctx, 0175);
    check(mon_dispatch(&ctx) == MON_SUCCESS && ctx.wait_requested && k_flag_seen == -1,
          "175B that waits: wait_requested reaches the front end, K not touched");

    /* What the run libraries then wait with: the session's console, nothing else. */
    mon_file_table_set_console(&con);
    mon_console_wait_begin(&w);
    check(mon_console_wait_block(&w) == 1 && waits_for_byte == 1 && waits_for_new == 0,
          "the wait is the console's wait_for_input");
    mon_file_table_set_console(NULL);
}

static void test_missing_handler_and_bad_numbers(void) {
    MonContext ctx;
    reg(NULL, MON_STATUS_VALIDATED);
    fresh(&ctx, TEST_MON);
    check(mon_dispatch(&ctx) == MON_ERROR && ctx.break_requested,
          "registered with no handler function: MON_ERROR and break requested");

    mon_set_unimpl_behavior(MON_UNIMPL_CONTINUE);
    fresh(&ctx, UNUSED_MON);
    check(mon_dispatch(&ctx) == MON_ERROR && k_flag_seen == 1,
          "unregistered number: MON_ERROR and K flag set");

    fresh(&ctx, 512);
    check(mon_dispatch(&ctx) == MON_ERROR, "number past the registry: MON_ERROR");

    check(mon_dispatch(NULL) == MON_ERROR, "NULL context: MON_ERROR");
}

int main(void) {
    printf("Dispatcher tests\n\n");

    /* mon_init() opens a default scratch file on disk unless this is off. */
    mon_config_set_auto_scratch_64(0);
    test_defaults();          /* before mon_init: the defaults are static initialisers */
    mon_init();

    test_registry_lookups();
    test_total_count();
    test_not_implemented();
    test_in_progress();
    test_validated();
    test_host_registers_175B();
    test_missing_handler_and_bad_numbers();

    mon_shutdown();
    return test_finish("dispatcher");
}
