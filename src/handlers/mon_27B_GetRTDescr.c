/*
 * MON 27B (23 decimal): GetRTDescr (RTDSC)
 *
 * Reads an RT description: 26 words to the caller's buffer, A the count of connected devices.
 *
 *   [I] RTProgram (INTEGER): the RT description address; 0 the own program
 *   [O] RTDescriptor (ARRAY): 26 words
 *   [O] NoOfConnDev (INTEGER)
 *
 * A program of the shells runs under its terminal's background RT program (BAK01 for terminal
 * 1); the core keeps that RT description in MonSystem (mon_session.h), and this call copies from
 * it, word by word, the way SINTRAN III's worker does. The copy was carved from RDSC 037404B in
 * 016-S3SRPIT of SINTRAN III VSX/500 L07 and measured on lane 2 with probe MONRA (nd-lang
 * docs/measurements/nd100-compilers-shell-2026-11-30.md section 16). U is the caller's buffer, S
 * the internal RT description (MON_RT_* offsets), f(x) = 1 when x > 376B (signed), else x:
 *
 *   U0 S0 TLINK            U1 (S1 AND 177000B) OR ((S16 AND 3) << 8) OR S3
 *   U2, U3 S4, S5          U4, U5 S6, S7            U6 S10 STADR
 *   U7 f(S11) << 8 OR f(S12)                       U8..U15 the register block RTDLG points at
 *   U16 S13 WLINK          U17 f(S14) << 8 OR f(S15)
 *   U18 S17 AND 177B, OR the 3600B field (>> 7) put back << 7 when it is 3 or less, OR the
 *       74000B field (>> 11) put back << 9 when it is 3 or less; bit 13 from S1 bit 8, bit 14
 *       from S1 bit 9, bit 15 from S1 bit 0
 *   U19 S20 BRESL          U20 S21 RSEGM            U21 0 (a constant: STZ at 037657B)
 *   U22 S25 RTDLG          U23..U25 not written (MONRA: they kept 052525B)
 *
 * A word of U is written only when every S word it comes from is kept by the core (`kept`, the
 * register block's `saved`). A word that is not is left as the caller had it, and BUGS.md M43
 * names it: SINTRAN III writes it, the shells have no value for it, and no value is made up.
 * Today that writes U18 (100016B: STATUS 5BACKGR and ACTPR, kept since q27), U20 (RSEGM, 0) and U21 (0)
 * and leaves the rest; PLANC-100-A-I01 and -B-I01 read only A and U20 (section 16); NFS-PLACE tests U18's
 * sign (nd-lang p2-3-to-p2-7-lane2-2026-12-20.md, the fourth round).
 *
 * D, T and X are left as loaded: probe MR27 stores each register alone after the call (lane 2,
 * 2026-12-23): D 1111 and 4444 came back as loaded. MONRA's "D 000116B" was A: it stored with STD,
 * which writes A and D as a pair, just after SAA 116.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

#define RT27_OUT_WORDS 23u  /* U0..U22; U23..U25 are not written */

/* f(x) of the segment words: 1 when x > 376B as a signed compare (RDSC 037466B..037471B,
 * the 376B from the pool word 037573B). */
static uint16_t rt27_seg(uint16_t x) {
    return ((int16_t)x > (int16_t)0376) ? 1u : x;
}

/* U18 from S17 and S1 (RDSC 037576B..037646B). */
static uint16_t rt27_actpri(uint16_t s17, uint16_t s1) {
    uint16_t d = (uint16_t)(s17 & 0177u);
    const uint16_t f1 = (uint16_t)((s17 & 03600u) >> 7);
    if (f1 <= 3u) {
        d = (uint16_t)(d | (uint16_t)(f1 << 7));
    }
    const uint16_t f2 = (uint16_t)((s17 & 074000u) >> 11);
    if (f2 <= 3u) {
        d = (uint16_t)(d | (uint16_t)(f2 << 9));
    }
    if (s1 & (1u << 8)) { d = (uint16_t)(d | (1u << 13)); }
    if (s1 & (1u << 9)) { d = (uint16_t)(d | (1u << 14)); }
    if (s1 & 1u)        { d = (uint16_t)(d | (1u << 15)); }
    return d;
}

/* The S words each U word comes from (bits of `kept`); 0 for U21, the constant. */
static uint32_t rt27_sources(unsigned u) {
    switch (u) {
    case 0:  return MON_RT_KEPT(MON_RT_TLINK);
    case 1:  return MON_RT_KEPT(MON_RT_STATU) | MON_RT_KEPT(MON_RT_INIPR) | MON_RT_KEPT(MON_RT_PRITY);
    case 2:  return MON_RT_KEPT(MON_RT_DTIM1);
    case 3:  return MON_RT_KEPT(MON_RT_DTIM2);
    case 4:  return MON_RT_KEPT(MON_RT_DTIN1);
    case 5:  return MON_RT_KEPT(MON_RT_DTIN2);
    case 6:  return MON_RT_KEPT(MON_RT_STADR);
    case 7:  return MON_RT_KEPT(MON_RT_SEGM1) | MON_RT_KEPT(MON_RT_SEGM2);
    case 16: return MON_RT_KEPT(MON_RT_WLINK);
    case 17: return MON_RT_KEPT(MON_RT_ACT1S) | MON_RT_KEPT(MON_RT_ACT2S);
    case 18: return MON_RT_KEPT(MON_RT_ACTPR) | MON_RT_KEPT(MON_RT_STATU);
    case 19: return MON_RT_KEPT(MON_RT_BRESL);
    case 20: return MON_RT_KEPT(MON_RT_RSEGM);
    case 21: return 0u;
    case 22: return MON_RT_KEPT(MON_RT_RTDLG);
    default: return 0u;  /* 8..15: the register block, tested apart */
    }
}

static uint16_t rt27_word(const MonRtDescription* rt, unsigned u) {
    const uint16_t* s = rt->w;
    switch (u) {
    case 0:  return s[MON_RT_TLINK];
    case 1:  return (uint16_t)((s[MON_RT_STATU] & 0177000u) | ((s[MON_RT_INIPR] & 3u) << 8)
                               | s[MON_RT_PRITY]);
    case 2:  return s[MON_RT_DTIM1];
    case 3:  return s[MON_RT_DTIM2];
    case 4:  return s[MON_RT_DTIN1];
    case 5:  return s[MON_RT_DTIN2];
    case 6:  return s[MON_RT_STADR];
    case 7:  return (uint16_t)((rt27_seg(s[MON_RT_SEGM1]) << 8) | rt27_seg(s[MON_RT_SEGM2]));
    case 16: return s[MON_RT_WLINK];
    case 17: return (uint16_t)((rt27_seg(s[MON_RT_ACT1S]) << 8) | rt27_seg(s[MON_RT_ACT2S]));
    case 18: return rt27_actpri(s[MON_RT_ACTPR], s[MON_RT_STATU]);
    case 19: return s[MON_RT_BRESL];
    case 20: return s[MON_RT_RSEGM];
    case 21: return 0u;
    case 22: return s[MON_RT_RTDLG];
    default: return rt->registers.w[u - 8u];
    }
}

MonResult mon_27B_GetRTDescr(MonContext* ctx) {
    mon_request_halt(ctx, "27B GetRTDescr: no ND-500 calling form (not measured from an ND-500 program)");
    return MON_ERROR;
}

MonResult mon_work_27B_GetRTDescr(MonContext* ctx, MonArgs_27B* a) {
    MonRtDescription* own = mon_session_rt(mon_session());
    MonRtDescription* rt = NULL;
    if (a->RTProgram == 0u) {
        rt = own;
    } else {
        MonSystem* sys = mon_system();
        for (size_t i = 0; i < sys->background_rt_count; i++) {
            if (sys->background_rt[i].address == (uint16_t)a->RTProgram) {
                rt = &sys->background_rt[i];
            }
        }
    }
    if (rt == NULL) {
        /* SINTRAN III has RT descriptions the core does not keep (every other RT program); the
         * manual's -1 for an invalid address cannot be told from those, so stop by name. */
        char why[160];
        snprintf(why, sizeof why, "27B GetRTDescr: RT description %06o is not one the core keeps "
                                  "(only the terminals' background RT programs are kept)",
                 (unsigned)a->RTProgram);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    if (a->RTDescriptor.c == NULL) {
        mon_request_halt(ctx, "27B GetRTDescr: no ND-100 buffer");
        return MON_ERROR;
    }
    MonNd100* c = a->RTDescriptor.c;
    for (unsigned u = 0; u < RT27_OUT_WORDS; u++) {
        bool have;
        if (u >= 8u && u <= 15u) {
            have = rt->registers.saved;
        } else {
            const uint32_t need = rt27_sources(u);
            have = (rt->kept & need) == need;
        }
        if (have) {
            /* through the alternative page table: after MON 33B SINTRAN writes the description behind page
             * table 2 (nd-lang probe M2RD on lane 2; BUGS.md M183) */
            mon_nd100_put_word(c, (uint16_t)(a->RTDescriptor.addr + u), rt27_word(rt, u));
        }
    }
    a->NoOfConnDev = rt->connected_devices;
    mon_log(MON_LOG_DEBUG, "27B: %s, U20 RSEGM %06o, A %u (words of SINTRAN III state the core "
                           "does not keep left as they were)", /* BUGS.md M43 */
            rt->name ? rt->name : "?", (unsigned)rt->w[MON_RT_RSEGM], (unsigned)rt->connected_devices);
    return MON_SUCCESS;
}
