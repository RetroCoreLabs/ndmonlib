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
 * timer table, RTFREE the free user RT programs, SGFREE the free user segments); TERCNT is counted
 * from the system terminal list below, RTFREE and SGFREE stop by name
 * rather than give the lane-2 count. Function 2 of index 7 (BAKS IN USE) reads MXTBPROGS, which the
 * system start sets once (PH-P2-OPPSTART.NPL): the generated number of terminal/TAD background
 * programs, or MXBPROGS (index 6) when that is smaller; it is computed here from the two values of
 * index 6 in the same way (lane 2: generated 171B, MXBPROGS 42B, MONIE gave 42B). Function 2 of
 * index 30B (OPEN FILES) is VOPFI, the smaller of the open file table and the number of buffers,
 * also fixed at generation.
 * The other cases were measured on lane 2 on 2026-12-11 with nd-lang probes MONMA (functions 0-7,
 * value 123456B, as SYSTEM and as user RT), MONMB and MONMD (subindexes) (nd-lang
 * docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md); what they gave is said at each
 * case below; MONMT, MONMU (function 6 of 42B) and MONMV (subindexes 14B-32B of 42B, 46B, 53B) in
 * nd-lang docs/measurements/moncall-343b-f6-hdlc-nd100-2026-12-11.md. Still stopped by name (BUGS
 * M67): a write that would change the save area, function 6 of 47B with a subindex, the two live
 * counts RTFREE and SGFREE, array elements, and an RT program of a user other than SYSTEM.
 *
 * ND-500: the call is internal (no ND-500 form measured); the registry entry stops by name.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

#include <stdbool.h>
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
    {CFG_ERR(0201), 0100014, CFG_ERR(0201), CFG_ERR(0201)},   /* 40B ND110 MICROPROGRAM (MONMB 2026-12-11; MONIE 2026-12-05 gave 0) */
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

/* The functions FUNARR allows per index (RP-P2-CONFG.NPL CFFUN, the VSX parts in), bit n for function
 * n. Every bit agrees with what lane 2 gave user SYSTEM: 201B exactly where a function is not here
 * (MONIE functions 1, 2, 4, 5; MONMA functions 0-7, 2026-12-11). */
#define F(n) (1u << (n))
static const uint8_t confg_legal[CFG_INDEXES] = {
    F(2) | F(4),                      /* 0B */
    F(1) | F(2) | F(3) | F(4),        /* 1B */
    F(1) | F(2) | F(3),               /* 2B */
    F(1) | F(2) | F(3) | F(4),        /* 3B */
    F(1) | F(2) | F(3) | F(4),        /* 4B */
    F(1) | F(2) | F(3) | F(4),        /* 5B */
    F(1) | F(2) | F(3) | F(4),        /* 6B */
    F(2),                             /* 7B */
    F(1) | F(2) | F(3) | F(4),        /* 10B */
    F(1) | F(2) | F(3) | F(4),        /* 11B */
    F(1) | F(2) | F(3) | F(4),        /* 12B */
    F(1) | F(2) | F(3),               /* 13B */
    F(1) | F(2) | F(3),               /* 14B */
    F(1) | F(2) | F(3) | F(4),        /* 15B */
    F(4), F(4),                       /* 16B, 17B */
    F(4) | F(5), F(4) | F(5),         /* 20B, 21B */
    F(2) | F(4),                      /* 22B */
    F(4), F(4), F(4), F(4), F(4),     /* 23B-27B */
    F(2),                             /* 30B */
    F(1) | F(2) | F(3),               /* 31B */
    F(4),                             /* 32B */
    F(1) | F(2) | F(3), F(1) | F(2) | F(3), F(1) | F(2) | F(3),   /* 33B-35B */
    F(2), F(2), F(2), F(2),           /* 36B-41B */
    F(1) | F(2) | F(3) | F(6),        /* 42B */
    F(4), F(4),                       /* 43B, 44B */
    F(1) | F(2) | F(3) | F(4),        /* 45B */
    F(1) | F(2) | F(3),               /* 46B */
    F(1) | F(2) | F(3) | F(6),        /* 47B */
    F(1) | F(2) | F(3) | F(4),        /* 50B */
    F(2),                             /* 51B: the one user function (1BFREAD) */
    F(2),                             /* 52B */
    F(1) | F(2) | F(3),               /* 53B */
    F(1),                             /* 54B */
    F(1) | F(2) | F(3),               /* 55B */
};
#undef F

/* The largest value function 3 takes per index (FUWRITE: WRGENER, the routine of function 4, or
 * CFVAL for an entry without function 4); 0 where function 3 is not allowed or not compared
 * (15B MON ADP is on/off; the descriptor entries go through DEWRITE). */
static const uint16_t confg_write_max[CFG_INDEXES] = {
    [01] = 0100, [02] = 077777, [03] = 062, [04] = 012, [05] = 020, [06] = 0171, [010] = 010,
    [011] = 0201, [012] = 040, [013] = 016, [014] = 010, [031] = 014000, [033] = 04000, [034] = 0100,
    [035] = 04000, [045] = 02, [050] = 06,
};

/* The descriptor entries (PRDESCR: DEREAD for function 2, DESAVE for function 1): lane 2 per
 * subindex 1-13B (MONMB, MONMD, 2026-12-11; subindex 0 gives 3201B) and 14B-32B for 42B, 46B and 53B
 * (MONMV, 2026-12-11: 3201B from 15B, 21B and 31B). last: the highest subindex that has an element
 * (DENUMB; above it 3201B). Every entry's last is measured now. */
#define CONFG_DESCR_MAX 030u  /* the largest DENUMB measured (53B) */
typedef struct ConfgDescr {
    uint8_t  index;
    uint8_t  last;            /* DENUMB, measured */
    uint8_t  limit;           /* DENUMB: 3201B above it */
    int8_t   f1_ok, f2_ok;    /* 1 the function reads here */
    uint16_t f1[CONFG_DESCR_MAX];   /* subindex 1-30B */
    uint16_t f2[CONFG_DESCR_MAX];
} ConfgDescr;

static const ConfgDescr confg_descr[] = {
    { 042, 014, 014, 1, 1, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0} },
    { 046, 020, 020, 1, 1, {5, 015, 022, 023, 01167, 01175, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
                           {5, 015, 022, 023, 01167, 01175, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },
    { 047, 2, 2, 1, 1, {0, 0}, {0, 0} },
    { 052, 7, 7, 0, 1, {0}, {042, 07, 03, 076, 033, 060, 0176000} },
    { 053, 030, 030, 1, 1, {0120, 0176, 01400, 020, 0400, 04704, 030324, 031, 010, 01000, 04,
                            012, 0226, 0310, 0470, 0470, 017, 05, 02, 012, 05, 024, 062, 02},
                           {0120, 0176, 01400, 020, 0400, 04704, 030324, 031, 010, 01000, 04,
                            012, 0226, 0310, 0470, 0470, 017, 05, 02, 012, 05, 024, 062, 02} },
    { 054, 1, 1, 1, 0, {0152113}, {0} },
    { 055, 012, 012, 1, 1, {0250, 0500, 0250, 0300, 010, 010, 02, 0, 0, 0},
                           {0250, 0500, 0250, 0300, 010, 010, 02, 0, 0, 0} },
};

static const ConfgDescr* confg_descr_of(uint32_t index) {
    for (size_t i = 0; i < sizeof confg_descr / sizeof confg_descr[0]; i++)
        if (confg_descr[i].index == index) return &confg_descr[i];
    return NULL;
}

static MonResult confg_stop(MonContext* ctx, const char* what, uint32_t func, uint32_t index, uint32_t sub) {
    static char reason[200];   /* mon_request_halt keeps the pointer */
    snprintf(reason, sizeof reason, "Configuration (343B): function %oB, index %oB, subindex %oB: %s",
             (unsigned)func, (unsigned)index, (unsigned)sub, what);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

static MonResult confg_error(MonContext* ctx, int code) {
    mon_set_error(ctx, code);
    return MON_ERROR;
}

MonResult mon_work_343B_Configuration(MonContext* ctx, MonArgs_343B* a) {
    const uint32_t func = a->FunctionCode & 0177777u;
    const uint32_t index = a->ParameterIndex & 0177777u;
    const uint32_t sub = a->SubIndex & 0177777u;
    const MonSession* s = mon_session();
    /* MNCFG's order: the index, the function, the user, then the function's own work. */
    if (index >= CFG_INDEXES) {   /* V:343B.nd100_index_56b_up */
        return confg_error(ctx, 03201);
    }
    if (func == 0u || func > 6u || (confg_legal[index] & (1u << func)) == 0u) {   /* V:343B.nd100_f0_above_6 */
        return confg_error(ctx, 0201);   /* MONMA: functions 0 and 7 gave 201B below index 56B */
    }
    const bool system_user = s != NULL && strcmp(s->user, "SYSTEM") == 0;
    if (!system_user) {
        if (s == NULL || s->rt_program != NULL) {   /* V:343B.nd100_other_user */
            return confg_stop(ctx, "from an RT program of a user other than SYSTEM, not measured", func, index, sub);
        }
        /* V:343B.nd100_other_user */
        /* "MUST BE USER SYSTEM IF BG-PROG": user RT got 25B for every allowed function but function 2
         * of 51B, the one user function (MONMA as RT, 2026-12-11). */
        if (!(index == 051u && func == 2u)) return confg_error(ctx, 025);
    }
    if (func == 3u) {
        const ConfgDescr* d = confg_descr_of(index);
        if (d != NULL) {   /* V:343B.nd100_f3 */
            if (sub == 0u) return confg_error(ctx, 03201);   /* MONMA: subindex 0, 3201B */
            return confg_stop(ctx, "writing a descriptor element was not measured", func, index, sub);
        }
        if (confg_write_max[index] != 0u && (a->ValueIn & 0177777u) > confg_write_max[index]) {   /* V:343B.nd100_f3 */
            return confg_error(ctx, 0174);   /* MONMA: 123456B, above every maximum, 174B */
        }
        return confg_stop(ctx, "writing the save area is not built (no save area here)", func, index, sub);
    }
    if (func == 6u) {   /* V:343B.nd100_f6 */
        if (sub == 0u) return confg_error(ctx, 03201);   /* MONMA: 42B and 47B, subindex 0, 3201B */
        if (index == 042u) {   /* V:343B.nd100_f6_hdlc */
            /* DELOGNO: DEMOVE over HDDESC ("IF SUBIDEX=0 OR >> DENUMB GO FAR ILLIDX"), then the
             * element's logical device number (RP-P2-CONFG.NPL). Lane 2 as SYSTEM, nd-lang probes MONMT
             * and MONMU (2026-12-11): the skip return, these numbers for subindexes 1-14B, 3201B for
             * 15B; A, D, T, X as loaded. The table is the lane-2 system's generation. */
            static const uint16_t hdlc_lnum[014] = {01360, 01362, 01364, 01366, 01370, 01372,
                                                    0700,  0702,  0704,  0706,  0710,  0712};
            if (sub > 014u) return confg_error(ctx, 03201);
            a->Value[0] = hdlc_lnum[sub - 1u];
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (index == 047u) {   /* V:343B.nd100_f6_lp */
            /* DELOGNO over LPDESC (LINE-PRINTER TYPE, two elements). Lane 2 as SYSTEM, nd-lang probe
             * MONMW (2026-12-11): the skip return, 5 for subindex 1, 15B for 2, 3201B for 3. */
            static const uint16_t lp_lnum[2] = {05, 015};
            if (sub > 2u) return confg_error(ctx, 03201);
            a->Value[0] = lp_lnum[sub - 1u];
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        return confg_stop(ctx, "the special function was not measured", func, index, sub);
    }
    const ConfgDescr* d = confg_descr_of(index);
    if (d != NULL) {   /* V:343B.nd100_subindex */
        /* DEREAD / DESAVE: "IF SUBIDEX=0 OR >> DENUMB GO ILLIDX" */
        if (sub == 0u || (d->limit != 0u && sub > d->limit)) return confg_error(ctx, 03201);
        a->Value[0] = func == 1u ? d->f1[sub - 1u] : d->f2[sub - 1u];
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (sub != 0u && (index == 036u || index == 037u || index == 041u)) {   /* V:343B.nd100_subindex */
        /* the arrays: function 2 of 36B subindex 1 wrote more than the value word (MONMB, lane 2) and
         * 41B subindex 12B did not come back to the probe; what they write was not measured */
        return confg_stop(ctx, "an element of an array entry was not measured", func, index, sub);
    }
    /* Every other entry reads no subindex: MONMB gave the subindex-0 answers with subindex 5 for
     * functions 1, 2, 4 and 5 at every index, and 40B the same for subindexes 0-13B. */
    int col;
    switch (func) {
    case 1u: col = 0; break;   /* V:343B.nd100_f1 */
    case 2u: col = 1; break;   /* V:343B.nd100_f2 */
    case 4u: col = 2; break;   /* V:343B.nd100_f4 */
    default: col = 3; break;   /* V:343B.nd100_f5 */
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
        return confg_stop(ctx, "a live count in SINTRAN, not carried out", func, index, sub);
    }
    if (v < 0) return confg_error(ctx, (int)(-v));
    a->Value[0] = (uint32_t)v;
    mon_set_success(ctx);
    return MON_SUCCESS;
}
