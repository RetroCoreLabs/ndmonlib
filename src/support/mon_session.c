/*
 * mon_session.c - the system, session and program records (mon_session.h).
 */
#include "mon_session.h"
#include "mon.h"
#include "mon_clock.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

/* The RT descriptions of the terminals' background RT programs, by terminal number: SINTRAN
 * III's addresses, from SYMBOL-2-LIST of L07 (NDInsight SINTRAN/NPL-SOURCE/SYMBOLS/L07/
 * SYMBOL-2-LIST.SYMB.TXT line 175, BAK01=023337) and measured on lane 2 (SINTRAN III VSX/500 L
 * on nd100x): MON 30B gave 023337B to an ND-100 program on terminal 1 (nd-lang probe MONRB) and
 * to an ND-500 program on terminal 1 (nd-lang probe G30R). The other BAKnn are not entered:
 * the shells have one terminal, and an entry would be a number nobody has checked. */
typedef struct {
    uint16_t    terminal;
    uint16_t    address;
    const char* name;
} BackgroundRt;

static const BackgroundRt k_background_rt[] = {
    {1u, 023337u, "BAK01"},
};

/* The one emulated SINTRAN III. In the model of nd-lang docs/plan-sintran-state.md section 7
 * this is the central SINTRAN part; every session and program record hangs off it. */
static MonSystem s_system;
static bool s_system_ready = false;

static void system_init(MonSystem* sys) {
    memset(sys, 0, sizeof *sys);
    strcpy(sys->sintran_root, ".");
    sys->auto_scratch_64 = 1;
    sys->clock_pinned_epoch = MON_CLOCK_PINNED_EPOCH_DEFAULT;
    mon_session_init(&sys->console);
    sys->serving = &sys->console;
    for (size_t i = 0; i < sizeof k_background_rt / sizeof k_background_rt[0]
                       && i < MON_BACKGROUND_RT_MAX; i++) {
        MonRtDescription* rt = &sys->background_rt[sys->background_rt_count++];
        rt->terminal = k_background_rt[i].terminal;
        rt->address = k_background_rt[i].address;
        rt->name = k_background_rt[i].name;
        /* w[] is zero from the memset; only RSEGM is kept (mon_session.h). */
        rt->kept = MON_RT_KEPT(MON_RT_RSEGM);
        rt->connected_devices = 0u;
    }
}

MonSystem* mon_system(void) {
    if (!s_system_ready) {
        system_init(&s_system);
        s_system_ready = true;
    }
    return &s_system;
}

MonSession* mon_session(void) {
    return mon_system()->serving;
}

MonProgram* mon_program(void) {
    return &mon_session()->program;
}

void mon_session_init(MonSession* s) {
    memset(s, 0, sizeof *s);
    strcpy(s->user, "GUEST");
    s->scratch_counter = 1;
    mon_session_set_terminal(s, 1u);
}

void mon_session_set_terminal(MonSession* s, uint16_t terminal_no) {
    s->terminal_no = terminal_no;
    /* SCRATCHnn by terminal number: terminal 1 (lane 2's console) used SCRATCH01, the only file
     * of the pack with the size 62B gave on 100B (34 pages; probe MONSC). That terminal n uses
     * SCRATCHnn for n above 1 is inference from the names on the pack (SCRATCH01..SCRATCH09),
     * not measured. */
    snprintf(s->scratch_file, sizeof s->scratch_file, "(SCRATCH)SCRATCH%02u", (unsigned)terminal_no);
}

MonSession* mon_session_serve(MonSession* s) {
    MonSystem* sys = mon_system();
    MonSession* before = sys->serving;
    sys->serving = s ? s : &sys->console;
    return before;
}

MonRtDescription* mon_session_rt(MonSession* s) {
    MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        if (sys->background_rt[i].terminal == s->terminal_no) {
            return &sys->background_rt[i];
        }
    }
    return NULL;
}

void mon_program_load(MonCpuKind cpu, const char* name, uint32_t start_address) {
    MonProgram* p = mon_program();
    MonDomainInfo domain = p->domain;  /* the domain is set by mon_config_set_domain, kept */
    memset(p, 0, sizeof *p);
    p->domain = domain;
    p->cpu = cpu;
    p->loaded = true;
    mon_session()->ended = false;
    p->start_address = start_address;
    p->started = (int64_t)time(NULL);
    snprintf(p->command_line, sizeof p->command_line, "%s", mon_session()->command_buffer);
    mon_session()->program_no++;
    mon_last_error_program_start();
    if (name) {
        strncpy(p->name, name, sizeof p->name - 1u);
    }
    /* The program runs under its terminal's background RT description. The shells' loaders
     * load no reentrant segment with it, so RSEGM is 0, none (mon_session.h). */
    MonRtDescription* rt = mon_session_rt(mon_session());
    if (rt) {
        rt->w[MON_RT_RSEGM] = 0u;
    }
}

uint32_t mon_program_input_taken(const MonSession* s) {
    return (s ? s : &mon_system()->console)->program.input_taken;
}

void mon_program_note_nd100_call(uint16_t p, uint16_t a, uint16_t d, uint16_t t, uint16_t x,
                                 uint16_t l, uint16_t b) {
    MonCallRegisters* r = &mon_program()->call;
    r->valid = true;
    r->p = p;
    r->a = a;
    r->d = d;
    r->t = t;
    r->x = x;
    r->l = l;
    r->b = b;
}

int mon_session_call_refused(MonContext* ctx) {
    if (!mon_session()->ended) return 0;
    mon_request_halt(ctx, "a monitor call of a session that has ended (mon_session_end)");
    return 1;
}
