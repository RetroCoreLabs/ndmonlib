/*
 * mon_slicer.c - RTSLI, the ND-100 time slicer (mon_slicer.h).
 *
 * The tables and the run are SINTRAN III L07's, read in the carved bytes (NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/RTSLI/README.md sections 2-5; the run read again
 * in 025-S3IRPIT 042107B-042332B with nd100-dis for this file). What sintranx does differently, and why,
 * is said where it is done:
 *   - SINTRAN III has one CPU, so one program (CURPR) gets each tick. sintranx runs each terminal's
 *     ND-100 program on a CPU of its own, at the same time; every program that executes ND-100 code
 *     during a tick gets that tick (its own true CPU time).
 *   - A command at the @ prompt runs on the host, not as ND-100 code in the background program: it
 *     takes no tick (the command processor's own CPU time on lane 2 is not there to count).
 */
#include "mon_timeq.h"
#include "mon_slicer.h"

#include "mon_session.h"

#include <string.h>

/* 044-S3IDPIT, read for this file (octal): TSLTU 006635B .. LPTSL 006643B, then the tables. */
#define TSLTU 014u  /* clock ticks in one slicer unit: 12 x 20 ms = 240 ms */
#define TSLLO 040u  /* break limit: break priority only when the priority is at most this */
#define TSLHT 022u  /* a slice of this length or more gets extra units ... */
#define TSLHA 017u  /* ... the low 4 bits of the program's own CPUTI */
/* (TSLSY 067B, the priority of the owner of a waited-for system resource, is not used: no program
 * here owns one, status bit 5 is never set.) */

#define TSLCM 017u  /* class mask (bits 8-11 of TSLST) */
#define TSLEL 077u  /* element mask */

/* By class 0..17B: the start element on break (006644B) and on escape (006664B). */
static const uint8_t k_tslbr[16] = {01, 010, 012, 015, 021, 024, 01, 01, 01, 01, 01, 01, 01, 01, 01, 01};
static const uint8_t k_tsles[16] = {00, 007, 012, 015, 021, 024, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00};
/* By element 0..27B: priority (006724B), slice length in slicer units (007024B), next element
 * (007124B). The words after element 27B are 0 in the bytes. */
#define ELEMENTS 030u
static const uint8_t k_tslpr[ELEMENTS] = {060, 055, 044, 040, 030, 024, 020, 045, 020, 016, 046, 041,
                                          021, 044, 034, 024, 017, 050, 042, 035, 041, 036, 033, 027};
static const uint8_t k_tslti[ELEMENTS] = {01, 03, 06, 014, 030, 050, 04, 04, 022, 022, 02, 022,
                                          040, 02, 010, 040, 010, 03, 06, 014, 010, 010, 010, 010};
static const uint8_t k_tslne[ELEMENTS] = {01, 02, 03, 04, 05, 06, 05, 010, 011, 010, 013, 014,
                                          013, 016, 017, 020, 017, 022, 023, 04, 025, 026, 027, 024};

/* RTSLI's INTV: 25 basic time units (PARSL 146101B: RTSLI, 31B, unit 1) */
#define RTSLI_TICKS 25u

/* BAKnn as generated: word 2 = word 3 = 100B (BAK01 023337B and BAK02 023365B in 044-S3IDPIT) */
#define GENERATED_PRIORITY 0100u

static MonSlicerHostFn s_host;
static void*           s_host_ctx;
static uint32_t        s_ticks;

void mon_slicer_set_host(MonSlicerHostFn fn, void* ctx) {
    s_host = fn;
    s_host_ctx = ctx;
}

uint32_t mon_slicer_ticks(void) {
    return s_ticks;
}

static void record_generated(MonSlicerRecord* r) {
    memset(r, 0, sizeof *r);
    r->inpri = GENERATED_PRIORITY;
    r->prity = GENERATED_PRIORITY;
    r->state = MON_SLICER_PASSIVE;
}

void mon_slicer_reset(void) {
    MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) record_generated(&sys->background_rt[i].slicer);
    s_ticks = 0;
}

/* The session whose background program rt is, logged in; NULL when none. */
static MonSession* session_of(const MonRtDescription* rt) {
    for (MonSession* s = mon_system()->sessions; s; s = s->next) {
        if (s->logged_in && s->background_no != 0u && s->background_no == rt->background_no) return s;
    }
    if (mon_system()->console.logged_in && mon_system()->console.background_no == rt->background_no)
        return &mon_system()->console;
    return NULL;
}

/* What the session's program does now: the host's answer; without a host, the session being served
 * runs (it is the one making a call or a command) and every other one waits for input. */
static void now_of(MonSession* s, MonSlicerNow* out) {
    memset(out, 0, sizeof *out);
    if (s_host) {
        s_host(s_host_ctx, s, out);
        return;
    }
    out->state = (s == mon_session()) ? MON_SLICER_READY : MON_SLICER_IO_WAIT;
}

void mon_slicer_refresh(MonRtDescription* rt) {
    MonSlicerRecord* r = &rt->slicer;
    MonSession* s = session_of(rt);
    if (!s) {
        r->state = MON_SLICER_PASSIVE;
        return;
    }
    MonSlicerNow n;
    now_of(s, &n);
    r->state = n.state;
    /* The P register and the segments: the program's own when an ND-100 program runs (nd100x's P);
     * else 0. The command processor that lane 2 shows there (P 42022B, 27012B, segments 1072B 3B while
     * BAK01 ran a command) does not exist here: sintranx's @ prompt is host code, so it has no P and no
     * segment of its own, and 0 is its true value (owner's rule of 2026-12-09: real layout, own
     * contents). */
    r->p = n.p_known ? n.p : 0u;
    r->act1s = n.p_known ? n.act1s : 0u;
    r->act2s = n.p_known ? n.act2s : 0u;
}

void mon_slicer_start(MonRtDescription* rt) {
    MonSlicerRecord* r = &rt->slicer;
    /* RTENT 011703B-011726B: LDA ,X 2 ; AND 377B ; STA ,X 3, and STZTX 2 ; STZTX 3 on the record */
    r->prity = r->inpri & 0377u;
    r->cputi = 0;
}

void mon_slicer_log_in(MonRtDescription* rt) {
    MonSlicerRecord* r = &rt->slicer;
    if (!r->in_list) {
        /* class 0, element 0: a terminal's default class ([S] PH-P2-OPPSTART 052134B-052223B) */
        r->in_list = true;
        r->tslst = 0;
        r->tslco = 0;
        r->tslnt = 0;
    }
    /* [S] MP-P2-1 OVFILL: time-sliced and escape wanted, so the first run after the log-in gives escape
     * priority; lane 2 printed 60B (48) for BAK01 at once after a log-in (section 6 of the measurement). */
    r->status |= MON_SLICER_SLICED | MON_SLICER_ESCF;
    mon_slicer_start(rt);
    r->state = MON_SLICER_READY;
}

void mon_slicer_log_out(MonRtDescription* rt) {
    /* Lane 2: BAK01 stayed at 55B, PASSIVE, 2 s and 7 s after LOGOUT; the list entry is not seen and
     * is kept (a PASSIVE program is not in the execution queue, so the run passes it over). */
    rt->slicer.state = MON_SLICER_PASSIVE;
}

void mon_slicer_break(MonRtDescription* rt) {
    if (rt && (rt->slicer.status & MON_SLICER_SLICED)) rt->slicer.status |= MON_SLICER_BRKF; /* 005204B */
}

void mon_slicer_escape(MonRtDescription* rt) {
    if (rt && (rt->slicer.status & MON_SLICER_SLICED)) rt->slicer.status |= MON_SLICER_ESCF; /* 005223B */
}

void mon_slicer_line_typed(MonSession* s) {
    if (s && s->logged_in) mon_slicer_break(mon_session_rt(s));
}

/* Step 6 of a run (042262B-042314B) with the new element. */
static void set_element(MonSlicerRecord* r, unsigned el) {
    r->tslst = (uint16_t)((r->tslst & 0177600u) | (el & TSLEL));
    unsigned t = (el < ELEMENTS) ? k_tslti[el] : 0u;
    /* t >= TSLHT: t + (low CPUTI and TSLHA), the "random" extra units */
    if (t >= TSLHT) t += (unsigned)(r->cputi & TSLHA);
    r->tslco = (int16_t)(-(int)t);
    r->prity = (el < ELEMENTS) ? k_tslpr[el] : 0u;
    /* FRWQU / TOWQU move the program in the execution queue by its new priority; this system has no
     * execution queue (each program has a CPU of its own), so only the priority is kept. */
    r->tslnt = (uint16_t)(r->cputi & 0177777u);
}

void mon_slicer_run(void) {
    MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        MonRtDescription* rt = &sys->background_rt[i];
        MonSlicerRecord* r = &rt->slicer;
        if (!r->in_list) continue;
        mon_slicer_refresh(rt);
        /* 1: not in the execution queue (WLINK 0): waiting for input or passive */
        if (r->state != MON_SLICER_READY) continue;
        /* 2: owns a waited-for system resource */
        if (r->status & MON_SLICER_SPRF) continue;
        const unsigned cls = (r->tslst >> 8) & TSLCM;
        /* 3: escape */
        if (r->status & MON_SLICER_ESCF) {
            r->status &= (uint16_t)~(MON_SLICER_ESCF | MON_SLICER_BRKF);
            set_element(r, k_tsles[cls]);
            continue;
        }
        /* 4: break, only at or under the break limit (SKP IF DT GRE SA, 042165B: TSLLO >= priority) */
        if (r->status & MON_SLICER_BRKF) {
            r->status &= (uint16_t)~MON_SLICER_BRKF;
            if ((int16_t)TSLLO >= (int16_t)r->prity) {
                set_element(r, k_tslbr[cls]);
                continue;
            }
        }
        /* 5: units used = (low CPUTI - TSLNT) / TSLTU, unsigned; the slice is over when used + TSLCO
         * is not negative */
        const uint16_t diff = (uint16_t)((r->cputi & 0177777u) - r->tslnt);
        const int used = (int)(diff / TSLTU);
        if ((int16_t)(used + r->tslco) < 0) continue;
        const unsigned el = r->tslst & TSLEL;
        set_element(r, el < ELEMENTS ? k_tslne[el] : 0u);
    }
}

void mon_slicer_tick(void) {
    /* ICLK 033073B: the time queue first (mon_timeq.h); RTSLI itself is one of its programs in SINTRAN */
    (void)mon_timeq_host_tick();
    MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        MonRtDescription* rt = &sys->background_rt[i];
        MonSession* s = session_of(rt);
        if (!s) continue;
        MonSlicerNow n;
        now_of(s, &n);
        if (n.on_cpu) rt->slicer.cputi++;   /* ENT13 071203B-071206B: CPUTI + 1 */
    }
    if (++s_ticks % RTSLI_TICKS == 0u) mon_slicer_run();
}
