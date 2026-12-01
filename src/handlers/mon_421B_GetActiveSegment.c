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
 * An old-format domain (nd-lang docs/measurements/moncall-421b-old-format-2026-12-01.md):
 * G421 loaded by LINKAGE-LOAD-H02 into domain G421O of LANE2's DESCRIPTION-FILE:DESC, whose
 * one segment NLL named SEGMENT-D002-S01 (number 1). The same layout, and at byte 384 the
 * segment's name, not the domain's: "(PACK-ONE:LANE2)SEGMENT-D002-S01'", end offset 40B.
 * With the DESC entry edited to "(LANE2)SEGMENT-D002-S01'" SINTRAN III still gave
 * "(PACK-ONE:LANE2)SEGMENT-D002-S01'": the name is built from the directory, the user that
 * holds the segment files and the segment name, not copied from the DESC.
 *
 * Segment files of another user (nd-lang moncall-421b-old-format-2026-12-01.md section 5):
 * G421 loaded by LINKAGE-LOADER as SYSTEM into SYSTEM's DESC as domain G421S (segment
 * SEGMENT-D003-S01), made a standard domain and run by LANE2, gave the normal return, the
 * same layout and "(PACK-ONE:SYSTEM)SEGMENT-D003-S01'", end offset 41B: the user holding the
 * segment files, not the one running the program. COBOL-85-K01 is run this way.
 *
 * A scratch segment and files connected as segments (nd-lang probe G421T, the same SYSTEM
 * old-format domain run by LANE2, after 422B of 764000B bytes on segment 2 and 412B of
 * G421T:PLNC and "G421T-W":DATA, given segments 3 and 4): normal return; every used entry is
 * (the caller's address of its own name, 0, the offset of its apostrophe); the names follow
 * each other from byte 384 in segment order:
 *     384 "(PACK-ONE:SYSTEM)SEGMENT-D003-S01'"  (34)
 *     418 "(LANE2)SCRATCH-SEGMENT'"             (23) - the running user, no directory
 *     441 a byte 0
 *     442 "(PACK-ONE:LANE2)G421T'"              (22) - the file's owner and name, no type
 *     464 "(PACK-ONE:LANE2)G421T-W'"            (24)
 * and the bytes after the last name not written. That a name starts at an even byte, and
 * the 0 at 441 fills the odd byte before it, is read from this one case (the 21-character
 * G421 name alone had nothing after it). Whether the order is the segment number or the
 * order the segments were made is not known: both are the same in G421T. COBOL-85-K01 asks
 * 422B for the first segment after the ones 421B names (5 on lane 2), so a missing name gave
 * it segment 2 again and 174B (ILLEGAL PARAMETER).
 *
 * Not measured, so stopped by name, never guessed: a domain with segments other than
 * segment 1 alone (where the second name goes), a :DOM owned by another user than the one
 * running it, and no domain known to the front end. The directory is PACK-ONE, as in 256B
 * and 327B.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_config.h"
#include "mon_session.h"
#include "mon_file_table.h"
#include "mon_path.h"
#include <stdio.h>
#include <string.h>

#define GASGM_ENTRIES     32u
#define GASGM_ENTRY_BYTES 12u
#define GASGM_NAMES_AT    (GASGM_ENTRIES * GASGM_ENTRY_BYTES) /* 384, measured */
#define GASGM_BUFFER      2048u

static void put_word(MonContext* ctx, uint32_t addr, uint32_t v) {
    ctx->write_byte(ctx->cpu, addr + 0u, (uint8_t)(v >> 24));
    ctx->write_byte(ctx->cpu, addr + 1u, (uint8_t)(v >> 16));
    ctx->write_byte(ctx->cpu, addr + 2u, (uint8_t)(v >> 8));
    ctx->write_byte(ctx->cpu, addr + 3u, (uint8_t)v);
}

/* The open file connected as segment seg by 412B, or NULL. */
static const OpenFileEntry* file_on_segment(uint32_t seg) {
    int n;
    for (n = FILE_NUMBER_MIN; n <= FILE_NUMBER_MAX; n++) {
        const OpenFileEntry* e = mon_file_table_get(n);
        if (e && e->in_use && e->mapped_as_segment && e->mapped_segment_no == seg) return e;
    }
    return NULL;
}

MonResult mon_421B_GetActiveSegment(MonContext* ctx) {
    MonDomainInfo dom;
    char names[GASGM_ENTRIES][128];
    int lens[GASGM_ENTRIES];
    char why[128];
    uint32_t used = 0, scratch, buf, s, at;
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
    if (dom.old_format && (!dom.segment_name[0] || !dom.segment_owner[0])) {
        mon_request_halt(ctx, "GetActiveSegment (421B): the front end gave no segment name for "
                              "this old-format :PSEG/:DSEG domain");
        return MON_ERROR;
    }
    if (dom.segment_mask != (1u << 1)) {
        mon_request_halt(ctx, "GetActiveSegment (421B): a domain with segments other than "
                              "segment 1 alone is not measured");
        return MON_ERROR;
    }
    /* An old-format domain names the user holding its segment files whoever runs it
     * (measured, see the head of this file); a :DOM of another user is not measured. */
    if (!dom.old_format && strcmp(dom.owner, mon_config_get_current_user()) != 0) {
        mon_request_halt(ctx, "GetActiveSegment (421B): the name of a domain owned by another "
                              "user than the one running it is not measured");
        return MON_ERROR;
    }

    /* Segment 1: the domain's own. */
    if (dom.old_format)
        len = snprintf(names[1], sizeof names[1], "(PACK-ONE:%s)%s'", dom.segment_owner, dom.segment_name);
    else
        len = snprintf(names[1], sizeof names[1], "(PACK-ONE:%s)%s'", dom.owner, dom.name);
    if (len <= 0 || len >= (int)sizeof names[1]) {
        mon_request_halt(ctx, "GetActiveSegment (421B): segment name too long");
        return MON_ERROR;
    }
    lens[1] = len;
    used = 1u << 1;

    /* Scratch segments (422B) and files connected as segments (412B). */
    scratch = mon_program()->scratch_segments;
    for (s = 0; s < GASGM_ENTRIES; s++) {
        const OpenFileEntry* f = file_on_segment(s);
        if (!(scratch & (1u << s)) && !f) continue;
        if (used & (1u << s)) {
            snprintf(why, sizeof why, "GetActiveSegment (421B): segment %u is the domain's and "
                                      "also a scratch segment or a file's", (unsigned)s);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if ((scratch & (1u << s)) && f) {
            snprintf(why, sizeof why, "GetActiveSegment (421B): segment %u is both a scratch "
                                      "segment and a file's", (unsigned)s);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (scratch & (1u << s)) {
            len = snprintf(names[s], sizeof names[s], "(%s)SCRATCH-SEGMENT'",
                           mon_config_get_current_user());
        } else {
            char owner[64], name[20];
            mon_path_owner(f->host_path, owner, sizeof owner);
            mon_strcpy_sintran(name, f->object_entry.object_name, sizeof name);
            if (!owner[0] || !name[0]) {
                snprintf(why, sizeof why, "GetActiveSegment (421B): the file on segment %u has "
                                          "no owner or name", (unsigned)s);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
            len = snprintf(names[s], sizeof names[s], "(PACK-ONE:%s)%s'", owner, name);
        }
        if (len <= 0 || len >= (int)sizeof names[s]) {
            mon_request_halt(ctx, "GetActiveSegment (421B): segment name too long");
            return MON_ERROR;
        }
        lens[s] = len;
        used |= 1u << s;
    }

    /* The names from byte 384 in segment order, each starting at an even byte; the odd
     * byte before one is written 0 (G421T byte 441). */
    buf = ctx->arg_addresses[0];
    at = GASGM_NAMES_AT;
    for (s = 0; s < GASGM_ENTRIES; s++) {
        uint32_t e = buf + s * GASGM_ENTRY_BYTES;
        if (!(used & (1u << s))) {
            put_word(ctx, e, 0u);
            put_word(ctx, e + 4u, 0u);
            put_word(ctx, e + 8u, 0xFFFFFFFFu);
            continue;
        }
        if (at & 1u) {
            ctx->write_byte(ctx->cpu, buf + at, 0u);
            at++;
        }
        if (at + (uint32_t)lens[s] > GASGM_BUFFER) {
            mon_request_halt(ctx, "GetActiveSegment (421B): the names do not fit in 2048 bytes");
            return MON_ERROR;
        }
        put_word(ctx, e, buf + at);
        put_word(ctx, e + 4u, 0u);
        put_word(ctx, e + 8u, (uint32_t)(lens[s] - 1));
        for (i = 0; i < lens[s]; i++)
            ctx->write_byte(ctx->cpu, buf + at + (uint32_t)i, (uint8_t)names[s][i]);
        mon_log(MON_LOG_DEBUG, "421B GetActiveSegment: segment %u = %s", (unsigned)s, names[s]);
        at += (uint32_t)lens[s];
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
