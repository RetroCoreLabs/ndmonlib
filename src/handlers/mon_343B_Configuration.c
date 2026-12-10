/*
 * MON 343B (227 decimal): Configuration (CONFG)
 *
 * Reads and writes SINTRAN III's configuration parameters, by index (VSX). Internal-use call
 * (manual ND-860228.2 EN sections 2.14 and 2.17). The NPL source is RP-P2-CONFG.NPL, MNCFG:
 *   entry  A - parameter list: FUNCTION, PARAMETER INDEX, PARAMETER SUBINDEX, VALUE (in/out)
 *   exit   skip return OK; error return A the error code: 25 not authorized, 33 no such logical
 *          unit, 174 illegal parameter, 201 illegal function code, 3201 illegal index
 *   functions 1 read save area (next value), 2 read active value, 3 write save area, 4 read
 *          generated value, 5 available units (in memory), 6 special (parameter dependent)
 * The index selects an entry of FUNARR; on the lane-2 pack the entries run 0-55B in the order of
 * the source with the VSX parts in (index 0 STANDARD SYSTEM, 1 DEVICE BUFFERS, ... 55B NUCLEUS
 * CONFIGURATION), and an index of 56B or more gives 3201 (the check IDEX*5+FUNARR >>= PENARR).
 *
 * ND-100 form: A the address of a list of four addresses (function, index, subindex, value); the
 * value is written on success. Measured on SINTRAN III VSX/500 L on nd100x (lane 2) with nd-lang
 * probe MONIE, 2026-12-05, user SYSTEM, subindex 0, functions 1, 2, 4 and 5 for the indexes 0-77B
 * (nd-lang docs/measurements/moncall-336b-nd100-2026-12-05.md): the skip return with A as loaded
 * and the value written, or P+1 with A 201B or 3201B and the value word kept. S3-CONFIG-E01 makes
 * this call after its MON 336 (sintranx BUGS S48: function 2, index 1).
 *
 * The values below are that system's (they describe how the lane-2 SINTRAN was generated). Three
 * of them are counted by a routine in MNCFG from SINTRAN's own tables (TERCNT the terminals in the
 * timer table, RTFREE the free user RT programs, SGFREE the free user segments); those stop by name
 * rather than give the lane-2 count. Function 2 of index 7 (BAKS IN USE) reads MXTBPROGS, which the
 * system start sets once (PH-P2-OPPSTART.NPL): the generated number of terminal/TAD background
 * programs, or MXBPROGS (index 6) when that is smaller; it is computed here from the two values of
 * index 6 in the same way (lane 2: generated 171B, MXBPROGS 42B, MONIE gave 42B). Function 2 of
 * index 30B (OPEN FILES) is VOPFI, the smaller of the open file table and the number of buffers,
 * also fixed at generation. Functions 3 (write) and 6 (special), a subindex other than 0, a user other than
 * SYSTEM (MNCFG answers 25 for a background program of another user unless the function is in
 * the entry's user bits, not measured), and function 0 or above 6 (201 by the source, not
 * measured) stop by name (BUGS M67).
 *
 * ND-500: the call is internal (no ND-500 form measured); the registry entry stops by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

#include <stdio.h>
#include <string.h>

/* The ND-500 entry the registry calls: not measured, stopped by name. */
MonResult mon_343B_Configuration(MonContext* ctx) {
    /* V:343B.nd500_all */
    mon_request_halt(ctx, "Configuration (343B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}

#define CFG_ERR(code) (-(int32_t)(code))   /* P+1 with this code in A */
#define CFG_LIVE      INT32_MIN            /* a count made from SINTRAN's tables: stopped by name */
#define CFG_BAKS      (INT32_MIN + 1)      /* MXTBPROGS: computed from index 6 */
#define CFG_TERCNT    (INT32_MIN + 2)      /* TERCNT: the terminals of the system's list, TADs not counted */
#define CFG_INDEXES   056                  /* 3201 for this index and above (MONIE: 56B-77B) */

/* MONIE (lane 2, user SYSTEM, subindex 0): per index the answer of function 1, 2, 4 and 5. */
static const int32_t confg_answers[CFG_INDEXES][4] = {
    {CFG_ERR(0201), 07, 01, CFG_ERR(0201)},   /* 0B STANDARD SYSTEM */
    {0100, 0100, 0100, CFG_ERR(0201)},   /* 1B DEVICE BUFFERS */
    {00, 00, CFG_ERR(0201), CFG_ERR(0201)},   /* 2B FIRST DVBUF PAGE */
    {012, 012, 062, CFG_ERR(0201)},   /* 3B TADS */
    {05, 05, 012, CFG_ERR(0201)},   /* 4B BATCHES */
    {010, 010, 020, CFG_ERR(0201)},   /* 5B SPOOLERS */
    {042, 042, 0171, CFG_ERR(0201)},   /* 6B BAKS */
    {CFG_ERR(0201), CFG_BAKS, CFG_ERR(0201), CFG_ERR(0201)},   /* 7B BAKS IN USE */
    {010, 010, 010, CFG_ERR(0201)},   /* 10B DEBUGGERS */
    {060, 060, 0201, CFG_ERR(0201)},   /* 11B ND500 PROCS */
    {020, 020, 040, CFG_ERR(0201)},   /* 12B RFA SEGMENTS */
    {04, 04, CFG_ERR(0201), CFG_ERR(0201)},   /* 13B SPOOL-Q SIZE */
    {05, 05, CFG_ERR(0201), CFG_ERR(0201)},   /* 14B SYS.SEG SIZE */
    {00, 00, 01, CFG_ERR(0201)},   /* 15B MON ADP */
    {CFG_ERR(0201), CFG_ERR(0201), 01, CFG_ERR(0201)},   /* 16B 8BACS */
    {CFG_ERR(0201), CFG_ERR(0201), 01, CFG_ERR(0201)},   /* 17B COSMOS SPOOLING */
    {CFG_ERR(0201), CFG_ERR(0201), 0226, CFG_LIVE},   /* 20B USER RTP */
    {CFG_ERR(0201), CFG_ERR(0201), 01625, CFG_LIVE},   /* 21B USER SEGS */
    {CFG_ERR(0201), CFG_TERCNT, 0175, CFG_ERR(0201)},   /* 22B TERMINALS */
    {CFG_ERR(0201), CFG_ERR(0201), 01, CFG_ERR(0201)},   /* 23B TELEFIXES */
    {CFG_ERR(0201), CFG_ERR(0201), 062, CFG_ERR(0201)},   /* 24B SEMAPHORES */
    {CFG_ERR(0201), CFG_ERR(0201), 036, CFG_ERR(0201)},   /* 25B INT. DEV. (TOTAL) */
    {CFG_ERR(0201), CFG_ERR(0201), 02, CFG_ERR(0201)},   /* 26B INT. DEV. (BLOCK) */
    {CFG_ERR(0201), CFG_ERR(0201), 014, CFG_ERR(0201)},   /* 27B SIBAS */
    {CFG_ERR(0201), 060, CFG_ERR(0201), CFG_ERR(0201)},   /* 30B OPEN FILES */
    {0160, 0160, CFG_ERR(0201), CFG_ERR(0201)},   /* 31B ALLOCATED MEMORY */
    {CFG_ERR(0201), CFG_ERR(0201), 01, CFG_ERR(0201)},   /* 32B MON LAMU (PRESENT) */
    {040, 040, CFG_ERR(0201), CFG_ERR(0201)},   /* 33B MAX NUMBER OF LAMUS */
    {02, 02, CFG_ERR(0201), CFG_ERR(0201)},   /* 34B MAX LAMUS PER PROG */
    {0100, 0100, CFG_ERR(0201), CFG_ERR(0201)},   /* 35B MAX SYSTEM LAMUS */
    {CFG_ERR(0201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 36B ND500 SOFTWARE VERSIONS */
    {CFG_ERR(0201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 37B ND500 MICROPROGRAM (PER CPU) */
    {CFG_ERR(0201), 00, CFG_ERR(0201), CFG_ERR(0201)},   /* 40B ND110 MICROPROGRAM */
    {CFG_ERR(0201), 014000, CFG_ERR(0201), CFG_ERR(0201)},   /* 41B MEMORY CONFIGURATION */
    {CFG_ERR(03201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 42B HDLC TYPE */
    {CFG_ERR(0201), CFG_ERR(0201), 013, CFG_ERR(0201)},   /* 43B # HDLC-HDLC */
    {CFG_ERR(0201), CFG_ERR(0201), 06, CFG_ERR(0201)},   /* 44B # HDLC-SYNCH.MOD. */
    {01, 01, 02, CFG_ERR(0201)},   /* 45B X21 */
    {CFG_ERR(03201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 46B SPOOLING DEVICES */
    {CFG_ERR(03201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 47B LINE-PRINTER TYPE */
    {00, 00, 06, CFG_ERR(0201)},   /* 50B FAST UDMA */
    {CFG_ERR(0201), 04100, CFG_ERR(0201), CFG_ERR(0201)},   /* 51B FIRST PAGE IN MULTIPORT */
    {CFG_ERR(0201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 52B XMSG PARAMETERS FOR SPACE */
    {CFG_ERR(03201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 53B XMSG PARAMETERS */
    {CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201), CFG_ERR(0201)},   /* 54B FIRST FREE ADDRESS ON XMSG SEGMENT */
    {CFG_ERR(03201), CFG_ERR(03201), CFG_ERR(0201), CFG_ERR(0201)},   /* 55B NUCLEUS CONFIGURATION */
};

MonResult mon_work_343B_Configuration(MonContext* ctx, MonArgs_343B* a) {
    char reason[200];
    const uint32_t func = a->FunctionCode & 0177777u;
    const uint32_t index = a->ParameterIndex & 0177777u;
    const uint32_t sub = a->SubIndex & 0177777u;
    const MonSession* s = mon_session();
    if (s == NULL || strcmp(s->user, "SYSTEM") != 0) {   /* V:343B.nd100_other_user */
        mon_request_halt(ctx, "Configuration (343B) from a user other than SYSTEM was not measured");
        return MON_ERROR;
    }
    int col;
    switch (func) {
    case 1u: col = 0; break;   /* V:343B.nd100_f1 */
    case 2u: col = 1; break;   /* V:343B.nd100_f2 */
    case 4u: col = 2; break;   /* V:343B.nd100_f4 */
    case 5u: col = 3; break;   /* V:343B.nd100_f5 */
    default: col = -1; break;
    }
    /* V:343B.nd100_f3 */ /* V:343B.nd100_f6 */ /* V:343B.nd100_f0_above_6 */ /* V:343B.nd100_subindex */
    if (col < 0 || sub != 0u) {
        snprintf(reason, sizeof reason,
                 "Configuration (343B): function %oB, index %oB, subindex %oB was not measured",
                 (unsigned)func, (unsigned)index, (unsigned)sub);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (index >= CFG_INDEXES) {   /* V:343B.nd100_index_56b_up */
        mon_set_error(ctx, 03201);   /* illegal index */
        return MON_ERROR;
    }
    int32_t v = confg_answers[index][col];
    if (v == CFG_BAKS) {
        /* PH-P2-OPPSTART.NPL: IF generated > MXBPROGS THEN MXBPROGS ELSE generated; =: MXTBPROGS */
        const int32_t generated = confg_answers[6][2];
        const int32_t mxbprogs = confg_answers[6][1];
        v = (generated > mxbprogs) ? mxbprogs : generated;
    }
    if (v == CFG_TERCNT) {   /* V:343B.nd100_terminals */
        /* RP-P2-CONFG.NPL TERCNT: "COUNT NUMBER OF TERMINALS IN TIMER TABLE", one per terminal present
         * there. The timer table is made at generation from the terminals the system has; here that is
         * the system's terminal list (mon_system_set_terminals). On lane 2 MONIE gave 50B (40), and the
         * lane-2 list has 40 terminals besides its ten TADs (1400B-1411B): the TADs are not counted. */
        const MonSystem* sys = mon_system();
        uint32_t n = 0u;
        for (size_t i = 0; i < sys->terminal_count; i++) {
            if (!mon_terminal_is_tad(sys->terminals[i])) n++;
        }
        v = (int32_t)n;
    }
    if (v == CFG_LIVE) {   /* V:343B.nd100_live_count */
        snprintf(reason, sizeof reason,
                 "Configuration (343B): function %oB, index %oB is a live count in SINTRAN, not "
                 "carried out", (unsigned)func, (unsigned)index);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (v < 0) {
        mon_set_error(ctx, (int)(-v));
        return MON_ERROR;
    }
    a->Value[0] = (uint32_t)v;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
