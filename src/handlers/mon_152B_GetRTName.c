/*
 * MON 152B (106 decimal): GetRTName (GRTNA)
 *
 * Gets the name of an RT program. You specify the RT description address.
 * 
 * - This monitor call is only available to background programs in SINTRAN III VSX, version K.
 *
 * Parameters:
 *   [I] RTProgram (INTEGER): input
 *   [O] RTProgramName (STRING): output
 *
 * The ND-100 form is built (mon_work_ below, measured on lane 2); the ND-500 entry stops by name (BUGS M104).
 */

#include "mon.h"
#include <string.h>
#include <stdio.h>
#include "mon_rt.h"
#include "mon_session.h"
#include "mon_calling_gen.h"

MonResult mon_152B_GetRTName(MonContext* ctx) {
    /* TODO: Implement GetRTName (GRTNA) */

    /* Log input parameters */
    MON_LOG_IN_WORD(ctx, 0, "RTProgram");

    /* Implementation goes here */

    /* No ND-500 form was measured: stop by name, never a made-up answer (BUGS M104). */
    mon_request_halt(ctx, "GetRTName (152B) from an ND-500 program: no ND-500 form was measured"); /* BUGS.md M104 */

    return MON_ERROR;
}

/* ND-100 form (calling.nd100 in the YAML), measured on lane 2 with nd-lang probe MONWD
 * (docs/measurements/nd100-calling-forms-batch3-2026-12-09.md): A a list whose word 0 holds the
 * address of the cell with the RT description address (0: the calling program); back at P+1 with
 * the name in T A D as one 48-bit number, six bits a character (the low six bits of the ASCII
 * code), the last character in the lowest bits, 0 in front. BAK01 came back as T 0 A 001004B
 * D 136061B, ERS3WD as T 1 A 051117B D 032704B, XTRACE as T 6 A 012110B D 010305B.
 * Answered here: 0 (the caller's own background program BAKnn) and an address of a background
 * program or of an RT program in ndmonlib's own table (mon_rt.h), with a name of 1 to 6
 * characters from 041B to 137B other than '@'. A 7-character name, an address of no program and
 * what SINTRAN gives for one were not measured: they stop by name (BUGS M104). */
static int pack_rt_name(const char* name, uint64_t* out) {
    size_t n = strlen(name);
    uint64_t v = 0;
    if (n == 0u || n > 6u) return 0;
    for (size_t i = 0; i < n; i++) {
        const unsigned c = (unsigned char)name[i];
        if (c <= 040u || c > 0137u || c == 0100u) return 0;
        v = (v << 6) | (c & 077u);
    }
    *out = v;
    return 1;
}

MonResult mon_work_152B_GetRTName(MonContext* ctx, MonArgs_152B* a) {
    static char why[200];   /* mon_request_halt keeps the pointer */
    const char* name = NULL;
    const uint32_t addr = a->RTProgram & 0177777u;
    if (addr == 0u) {
        const MonRtDescription* own = mon_session_rt(mon_session());
        if (own) name = own->name;
    } else {
        const MonSystem* sys = mon_system();
        for (size_t i = 0; i < sys->background_rt_count && !name; i++) {
            if (sys->background_rt[i].address == addr) name = sys->background_rt[i].name;
        }
        if (!name) {
            const MonRtProgram* p = mon_rt_by_address(addr);
            if (p) name = p->name;
        }
    }
    if (!name) {
        snprintf(why, sizeof why, "GetRTName (152B) from the ND-100: no RT program has the RT description "
                 "address %06oB here; what SINTRAN III gives then was not measured", (unsigned)addr); /* BUGS.md M104 */
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    uint64_t v;
    if (!pack_rt_name(name, &v)) {
        snprintf(why, sizeof why, "GetRTName (152B) from the ND-100: the name %s of RT description %06oB is "
                 "not 1 to 6 characters from 041B to 137B; only such names were measured", /* BUGS.md M104 */
                 name, (unsigned)addr);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    a->NameHigh = (uint32_t)(v >> 32) & 0177777u;
    a->NameMid = (uint32_t)(v >> 16) & 0177777u;
    a->NameLow = (uint32_t)v & 0177777u;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
