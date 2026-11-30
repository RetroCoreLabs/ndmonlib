/*
 * MON 421B (273 decimal): GetActiveSegment (GASGM)
 *
 * Gets the name of the segments in your domain. A 2048 byte buffer is returned. It contains
 * 32 pointers to segment names in the buffer. Each pointer consists of 12 bytes. The first
 * four is an address. The second four is the offset from this address to the start of the
 * segment name. The last four are the offset to the end of the segment name.
 * (SINTRAN III Monitor Calls ND-860228.2 EN, page 217.)
 *
 * Parameters:
 *   [O] Buffer (INTEGER2[1024]): output
 *
 * What SINTRAN III VSX/500 L gave, measured on lane 2 (nd100x with its ND-5000, PLANC-500 G
 * probes G421 and G421P of nd-lang docs/measurements/moncall-421b-2026-11-30.md, a :DOM
 * linked by LINKER-B01 with one segment, number 1, run by its owner LANE2):
 *
 *   - the normal return, K clear;
 *   - 32 entries of 12 bytes at buffer offsets 0..383, entry s for segment s;
 *   - an unused segment: address 0, start 0, end 37777777777B (-1);
 *   - segment 1: address = the caller's address of buffer byte 384 (G421P moved the buffer
 *     by 100 bytes and the address moved with it), start 0, end = the offset of the last
 *     character of the name;
 *   - at byte 384 the name "(PACK-ONE:LANE2)G421'": the domain file's directory, owner and
 *     name, with the apostrophe that ends a SINTRAN string, which the end offset includes;
 *   - the bytes after the name were not written.
 *
 * Not measured, so stopped by name, never guessed: a domain with segments other than
 * segment 1 alone (where the second name goes), an old-format :PSEG/:DSEG domain (which
 * name its segments get), a domain owned by another user than the one running it, and no
 * domain known to the front end. The directory is PACK-ONE, as in 256B and 327B.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include <stdio.h>
#include <string.h>

#define GASGM_ENTRIES     32u
#define GASGM_ENTRY_BYTES 12u
#define GASGM_NAMES_AT    (GASGM_ENTRIES * GASGM_ENTRY_BYTES) /* 384, measured */

static void put_word(MonContext* ctx, uint32_t addr, uint32_t v) {
    ctx->write_byte(ctx->cpu, addr + 0u, (uint8_t)(v >> 24));
    ctx->write_byte(ctx->cpu, addr + 1u, (uint8_t)(v >> 16));
    ctx->write_byte(ctx->cpu, addr + 2u, (uint8_t)(v >> 8));
    ctx->write_byte(ctx->cpu, addr + 3u, (uint8_t)v);
}

MonResult mon_421B_GetActiveSegment(MonContext* ctx) {
    MonDomainInfo dom;
    char name[128];
    uint32_t buf, s;
    int len, i;

    if (ctx->arg_count < 1u || !ctx->write_byte) {
        mon_request_halt(ctx, "GetActiveSegment (421B): no buffer parameter");
        return MON_ERROR;
    }
    mon_config_get_domain(&dom);
    if (!dom.known) {
        mon_request_halt(ctx, "GetActiveSegment (421B): the front end has set no running domain, "
                              "so there is no segment name to give");
        return MON_ERROR;
    }
    if (dom.old_format) {
        mon_request_halt(ctx, "GetActiveSegment (421B): the names SINTRAN III gives the segments "
                              "of an old-format :PSEG/:DSEG domain are not measured");
        return MON_ERROR;
    }
    if (dom.segment_mask != (1u << 1)) {
        mon_request_halt(ctx, "GetActiveSegment (421B): a domain with segments other than "
                              "segment 1 alone is not measured");
        return MON_ERROR;
    }
    if (strcmp(dom.owner, mon_config_get_current_user()) != 0) {
        mon_request_halt(ctx, "GetActiveSegment (421B): the name of a domain owned by another "
                              "user than the one running it is not measured");
        return MON_ERROR;
    }

    len = snprintf(name, sizeof name, "(PACK-ONE:%s)%s'", dom.owner, dom.name);
    if (len <= 0 || len >= (int)sizeof name) {
        mon_request_halt(ctx, "GetActiveSegment (421B): segment name too long");
        return MON_ERROR;
    }

    buf = ctx->arg_addresses[0];
    for (s = 0; s < GASGM_ENTRIES; s++) {
        uint32_t e = buf + s * GASGM_ENTRY_BYTES;
        if (dom.segment_mask & (1u << s)) {
            put_word(ctx, e, buf + GASGM_NAMES_AT);
            put_word(ctx, e + 4u, 0u);
            put_word(ctx, e + 8u, (uint32_t)(len - 1));
        } else {
            put_word(ctx, e, 0u);
            put_word(ctx, e + 4u, 0u);
            put_word(ctx, e + 8u, 0xFFFFFFFFu);
        }
    }
    for (i = 0; i < len; i++)
        ctx->write_byte(ctx->cpu, buf + GASGM_NAMES_AT + (uint32_t)i, (uint8_t)name[i]);

    mon_log(MON_LOG_DEBUG, "421B GetActiveSegment: segment 1 = %s", name);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
