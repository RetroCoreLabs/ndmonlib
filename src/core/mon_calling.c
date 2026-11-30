/*
 * mon_calling.c - the hand-written part of the per-CPU call entries (mon_calling.h).
 */
#include "mon_calling.h"
#include "mon.h"
#include <stdio.h>

/* A call number with no ND-100 calling form in its YAML: the call is stopped by name, never
 * guessed. The registers and the return are left as they were. */
MonResult mon_nd100_no_form(MonContext *ctx, MonNd100 *cpu)
{
    static char why[96];
    (void)cpu;
    snprintf(why, sizeof why, "MON %oB: no ND-100 calling form (no calling.nd100 block in its YAML)",
             (unsigned)ctx->mon_number);
    mon_log(MON_LOG_WARN, "%s", why);
    mon_request_halt(ctx, why);
    return MON_ERROR;
}
