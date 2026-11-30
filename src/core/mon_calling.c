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

void mon_area_put(const MonArea *area, const uint8_t *src, uint32_t n)
{
    if (area->c) {
        for (uint32_t k = 0; k < n; k += 2u) {
            const uint16_t lo = (k + 1u < n) ? src[k + 1u] : 0u;
            area->c->write_word(area->c->cpu, (uint16_t)(area->addr + k / 2u), (uint16_t)((src[k] << 8) | lo));
        }
    } else if (area->ctx) {
        for (uint32_t k = 0; k < n; k++) area->ctx->write_byte(area->ctx->cpu, area->addr + k, src[k]);
    }
}

void mon_area_get(const MonArea *area, uint8_t *dst, uint32_t n)
{
    if (area->c) {
        for (uint32_t k = 0; k < n; k += 2u) {
            const uint16_t w = area->c->read_word(area->c->cpu, (uint16_t)(area->addr + k / 2u));
            dst[k] = (uint8_t)(w >> 8);
            if (k + 1u < n) dst[k + 1u] = (uint8_t)w;
        }
    } else if (area->ctx) {
        for (uint32_t k = 0; k < n; k++) dst[k] = area->ctx->read_byte(area->ctx->cpu, area->addr + k);
    }
}
