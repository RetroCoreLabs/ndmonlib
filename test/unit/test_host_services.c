/*
 * test_host_services.c - the host-services table (include/ndmon/mon_host_services.h,
 * docs/plan-host-services.md step 1 and 2): every entry set and read back, NULL takes them away.
 */
#include <stdio.h>
#include <string.h>

#include "mon_host_services.h"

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

    printf("host_services: %d of %d checks passed\n", s_checks - s_failed, s_checks);
    return s_failed ? 1 : 0;
}
