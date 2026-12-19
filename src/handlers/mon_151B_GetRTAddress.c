/*
 * MON 151B (105 decimal): GetRTAddress (GRTDA)
 *
 * Gets the address of an RT description. You specify the name of the RT program. See the SINTRAN
 * III Real Time Guide (ND-860133) for further information.
 *
 * Parameters:
 *   [I] RTProgramName (STRING): input
 *   [O] RTProgram (INTEGER): output
 *
 * ND-100 form (calling.nd100 in the YAML, mon_work_ below), measured on lane 2 (SINTRAN III VSX/500 L
 * on nd100x) with nd-lang probe MONMC, user SYSTEM on terminal 1, 2026-12-11 (nd-lang
 * docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md): A the address of a one-word list
 * holding the address of the name; back at P+1 every time (no skip return) with A the RT
 * description address, or 177777B when there is no RT program of that name. DUMMY' 012071B,
 * DMASRV' 014773B, BAK01' (the console's background program) 023337B, MONMC' (RT-loaded just
 * before) 015123B; PACT0', NOSUCH', dummy' (small letters) and the seven letters DUMMYXY with no
 * apostrophe 177777B.
 * Here the names looked up are the RT programs this system has: the terminals' background programs
 * (MonSystem.background_rt), SINTRAN III's own generated RT programs at their carved addresses
 * (mon_rt_table.h, owner decision 2026-12-19: DUMMY 012071B and STSIN 012117B as nd-lang probes MONMC
 * and RTA151 measured) and the RT LOADER's programs (mon_rt.h, ndmonlib's own table, not SINTRAN's
 * addresses). A name none of them has gives 177777B as on lane 2. DMASRV is not one of them: on the
 * lane-2 pack it is an RT LOADER program (its RT file lists it after the generated part), so here it
 * gives 177777B until something RT-loads it. An empty name
 * and a byte outside 041B-176B were not measured and stop by name (BUGS M117).
 *
 * ND-500: the registry entry stops by name (no ND-500 form measured from this library).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_rt_table.h"
#include "mon_rt.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>

MonResult mon_151B_GetRTAddress(MonContext* ctx) {
    /* V:151B.nd500_all */
    mon_request_halt(ctx, "GetRTAddress (151B) from an ND-500 program is not built");
    return MON_ERROR;
}

MonResult mon_work_151B_GetRTAddress(MonContext* ctx, MonArgs_151B* a) {
    static char why[160];   /* mon_request_halt keeps the pointer */
    char name[8];
    size_t n = 0;
    /* The name: up to the apostrophe or seven characters (the fetch keeps the apostrophe). */
    while (n < a->RTProgramName_len && n < 7u && a->RTProgramName[n] != 047u) {
        const unsigned c = a->RTProgramName[n];
        if (c <= 040u || c >= 0177u) {   /* V:151B.nd100_odd_name */
            snprintf(why, sizeof why, "GetRTAddress (151B): a name with the byte %03oB was not measured", c);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        name[n] = (char)c;
        n++;
    }
    name[n] = '\0';
    if (n == 0u) {   /* V:151B.nd100_odd_name */
        mon_request_halt(ctx, "GetRTAddress (151B) with an empty name was not measured");
        return MON_ERROR;
    }
    /* V:151B.nd100_found */ /* V:151B.nd100_none */
    uint32_t addr = 0177777u;
    const MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        if (sys->background_rt[i].address != 0u && strcmp(sys->background_rt[i].name, name) == 0) {
            addr = sys->background_rt[i].address;
            break;
        }
    }
    if (addr == 0177777u) {
        const MonRtTablePlace* t = mon_rt_table_find(name);
        if (t) addr = mon_rt_table_address((size_t)(t - mon_rt_table));
    }
    if (addr == 0177777u) {
        const MonRtProgram* p = mon_rt_find(name);
        if (p) addr = p->address & 0177777u;
    }
    a->RTProgram = addr;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
