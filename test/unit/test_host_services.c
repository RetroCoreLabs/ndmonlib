/*
 * test_host_services.c - the host-services table (include/ndmon/mon_host_services.h,
 * docs/plan-host-services.md step 1 and 2): every entry set and read back, NULL takes them away.
 */
#include <stdio.h>
#include <string.h>

#include "mon_host_services.h"
#include "mon_session.h"

static int s_failed;
static int s_checks;

static void check(int ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

static void slicer(void* ctx, struct MonSession* s, MonSlicerNow* out)
{
    (void)ctx;
    (void)s;
    (void)out;
}

static int start_table(void* host, const char* name, const char* args)
{
    (void)host;
    (void)name;
    (void)args;
    return 7;
}

static int start_own(void* host, const char* name, const char* args)
{
    (void)host;
    (void)name;
    (void)args;
    return 9;
}

/* A session with no hooks of its own takes the table's; one with any of its own keeps all of its
 * own (the host pointer belongs with its functions); no table: the session's, maybe empty. */
static void session_default(void)
{
    static int table_host;
    static int own_host;
    static MonSession s; /* static: the struct is large */
    MonSessionHooks table = {0};
    MonSessionHooks got;
    MonHostServices h = {0};

    table.host = &table_host;
    table.start_program = start_table;
    h.session = &table;
    mon_host_services_set(&h);

    memset(&s, 0, sizeof s);
    mon_session_hooks_of(&s, &got);
    check(got.start_program == start_table && got.host == &table_host, "no own hooks: the table's");

    s.hooks.host = &own_host;
    s.hooks.start_program = start_own;
    mon_session_hooks_of(&s, &got);
    check(got.start_program == start_own && got.host == &own_host, "own hooks: kept");

    s.hooks.start_program = NULL;
    s.hooks.terminal_output = NULL;
    s.hooks.call_command = NULL;
    s.hooks.execute_command = NULL;
    s.hooks.host = NULL;
    mon_host_services_set(NULL);
    mon_session_hooks_of(&s, &got);
    check(got.start_program == NULL && got.host == NULL, "no table, no own: none");

    mon_session_hooks_of(NULL, &got);
    check(got.start_program == NULL, "NULL session: none");
}

int main(void)
{
    static const MonRtHost rt = {0};
    static int slicer_ctx;
    static int fake_fa;  /* the table only keeps the pointer; its type lives in mon_fa_client */
    static int fake_dirs;
    MonHostServices h;
    const MonHostServices* got = mon_host_services();

    check(got != NULL, "the table is there before any set");
    check(got->rt == NULL && got->slicer == NULL && got->fa_client == NULL && got->directories == NULL,
          "every entry NULL before the first set");

    memset(&h, 0, sizeof h);
    h.rt = &rt;
    h.slicer = slicer;
    h.slicer_ctx = &slicer_ctx;
    h.fa_client = (const struct MonFaClientHost*)(const void*)&fake_fa;
    h.directories = (const struct MonDirectoryHost*)(const void*)&fake_dirs;
    mon_host_services_set(&h);
    memset(&h, 0, sizeof h); /* copied: the caller's struct may go */
    got = mon_host_services();
    check(got->rt == &rt, "rt entry kept");
    check(got->slicer == slicer && got->slicer_ctx == &slicer_ctx, "slicer entry kept");
    check(got->fa_client == (const void*)&fake_fa, "fa_client entry kept");
    check(got->directories == (const void*)&fake_dirs, "directories entry kept");

    mon_host_services_set(NULL);
    got = mon_host_services();
    check(got->rt == NULL && got->slicer == NULL && got->fa_client == NULL && got->directories == NULL,
          "NULL takes every entry away");

    session_default();

    printf("host_services: %d of %d checks passed\n", s_checks - s_failed, s_checks);
    return s_failed ? 1 : 0;
}
