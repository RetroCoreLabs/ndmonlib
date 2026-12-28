/*
 * mon_session.c - the system, session and program records (mon_session.h).
 */
#include "mon_session.h"
#include "mon_tad.h"
#include "mon.h"
#include "mon_clock.h"
#include "mon_command.h"        /* mon_command_summary (mon_host_start) */
#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_terminal_types.h" /* mon_vtm_invalidate */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The RT descriptions of the terminals' background RT programs, by terminal number: SINTRAN
 * III's addresses, from SYMBOL-2-LIST of L07 (NDInsight SINTRAN/NPL-SOURCE/SYMBOLS/L07/
 * SYMBOL-2-LIST.SYMB.TXT line 175, BAK01=023337) and measured on lane 2 (SINTRAN III VSX/500 L
 * on nd100x): MON 30B gave 023337B to an ND-100 program on terminal 1 (nd-lang probe MONRB) and
 * to an ND-500 program on terminal 1 (nd-lang probe G30R). BAK02 to BAK04: 30B from three other
 * terminals (nd-lang docs/measurements/log-in-out-2026-12-02.md section 4), each the address the
 * list has. BAK05 to BAK99: from the list (lines 179 to 273), not measured. */
typedef struct {
    uint16_t    address;
    const char* name;
} BackgroundRt;

static const BackgroundRt k_background_rt[MON_BACKGROUND_MAX] = {
    {0023337u, "BAK01"}, {0023365u, "BAK02"}, {0023413u, "BAK03"},
    {0023441u, "BAK04"}, {0023467u, "BAK05"}, {0023515u, "BAK06"},
    {0023543u, "BAK07"}, {0023571u, "BAK08"}, {0023617u, "BAK09"},
    {0023645u, "BAK10"}, {0023673u, "BAK11"}, {0023721u, "BAK12"},
    {0023747u, "BAK13"}, {0023775u, "BAK14"}, {0024023u, "BAK15"},
    {0024051u, "BAK16"}, {0024077u, "BAK17"}, {0024125u, "BAK18"},
    {0024153u, "BAK19"}, {0024201u, "BAK20"}, {0024227u, "BAK21"},
    {0024255u, "BAK22"}, {0024303u, "BAK23"}, {0024331u, "BAK24"},
    {0024357u, "BAK25"}, {0024405u, "BAK26"}, {0024433u, "BAK27"},
    {0024461u, "BAK28"}, {0024507u, "BAK29"}, {0024535u, "BAK30"},
    {0024563u, "BAK31"}, {0024611u, "BAK32"}, {0024637u, "BAK33"},
    {0024665u, "BAK34"}, {0024713u, "BAK35"}, {0024741u, "BAK36"},
    {0024767u, "BAK37"}, {0025015u, "BAK38"}, {0025043u, "BAK39"},
    {0025071u, "BAK40"}, {0025117u, "BAK41"}, {0025145u, "BAK42"},
    {0025173u, "BAK43"}, {0025221u, "BAK44"}, {0025247u, "BAK45"},
    {0025275u, "BAK46"}, {0025323u, "BAK47"}, {0025351u, "BAK48"},
    {0025377u, "BAK49"}, {0025425u, "BAK50"}, {0025453u, "BAK51"},
    {0025501u, "BAK52"}, {0025527u, "BAK53"}, {0025555u, "BAK54"},
    {0025603u, "BAK55"}, {0025631u, "BAK56"}, {0025657u, "BAK57"},
    {0025705u, "BAK58"}, {0025733u, "BAK59"}, {0025761u, "BAK60"},
    {0026007u, "BAK61"}, {0026035u, "BAK62"}, {0026063u, "BAK63"},
    {0026111u, "BAK64"}, {0026137u, "BAK65"}, {0026165u, "BAK66"},
    {0026213u, "BAK67"}, {0026241u, "BAK68"}, {0026267u, "BAK69"},
    {0026315u, "BAK70"}, {0026343u, "BAK71"}, {0026371u, "BAK72"},
    {0026417u, "BAK73"}, {0026445u, "BAK74"}, {0026473u, "BAK75"},
    {0026521u, "BAK76"}, {0026547u, "BAK77"}, {0026575u, "BAK78"},
    {0026623u, "BAK79"}, {0026651u, "BAK80"}, {0026677u, "BAK81"},
    {0026725u, "BAK82"}, {0026753u, "BAK83"}, {0027001u, "BAK84"},
    {0027027u, "BAK85"}, {0027055u, "BAK86"}, {0027103u, "BAK87"},
    {0027131u, "BAK88"}, {0027157u, "BAK89"}, {0027205u, "BAK90"},
    {0027233u, "BAK91"}, {0027261u, "BAK92"}, {0027307u, "BAK93"},
    {0027335u, "BAK94"}, {0027363u, "BAK95"}, {0027411u, "BAK96"},
    {0027437u, "BAK97"}, {0027465u, "BAK98"}, {0027513u, "BAK99"},
};

/* The one emulated SINTRAN III. In the model of nd-lang docs/plan-sintran-state.md section 7
 * this is the central SINTRAN part; every session and program record hangs off it. */
static MonSystem s_system;
static bool s_system_ready = false;

/* The lane-2 pack's terminals: @TERMINAL-STATUS took 1, 7, 17B, 44B to 47B, 52B to 77B, 1040B to 1052B, 1400B,
 * 1401B and 1411B of the numbers tried (0 to 77B, 776B to 1103B, 1400B 1401B 1411B 1412B 1440B 1477B 1500B 1537B 1540B, 2000B 2001B
 * 2077B, 2700B, 3000B) and said ILLEGAL PARAMETER for the rest; 122B reserved 1400B to 1411B there
 * (mon_122B_ReserveResource.c). It took 1560B too, a Telefix background terminal (appendix B), which is
 * not entered. Order: appendix B of ND-860228.2. */
static const uint16_t k_terminals[] = {
    1u,                                                     /* 1 */
    044u, 045u, 046u, 047u,                                 /* 5 to 8; 2 to 4 (11B 42B 43B) are not there */
    060u, 061u, 062u, 063u, 064u, 065u, 066u, 067u,         /* 9 to 16 */
    07u, 017u,                                              /* 17, 18 */
    052u, 053u, 054u, 055u, 056u, 057u,                     /* 19 to 24 */
    070u, 071u, 072u, 073u, 074u, 075u, 076u, 077u,         /* 25 to 32 */
    01040u, 01041u, 01042u, 01043u, 01044u, 01045u, 01046u, /* 33 to 43 */
    01047u, 01050u, 01051u, 01052u,
    01400u, 01401u, 01402u, 01403u, 01404u, 01405u, 01406u, /* TAD 1 to 10 */
    01407u, 01410u, 01411u,
};

bool mon_terminal_is_tad(uint32_t dev) {
    return dev >= 01400u && dev <= 01537u;
}

/* An MTAD line of the lane-2 pack: SINTRAN III's CHMTA (resident 016063B) takes a line as MTAD when word
 * -2 of its datafield is 065045B or 066225B (the two MTAD driver addresses), and 263B GetDeviceType
 * (GDEVT 107243B in 025-S3IRPIT) then sets DevAttr bit 1000B. Asked on lane 2 for every terminal of
 * k_terminals but the TADs (nd-lang probes M2DT and M2DU, docs/measurements/263b-mtad-lane2-2026-12-17.md):
 * 1, 44B to 47B and 60B to 62B gave 5B, every other one 1005B, IOFlag 0 and 1 alike. */
bool mon_terminal_is_mtad(uint32_t dev) {
    if (!is_terminal(dev) || mon_terminal_is_tad(dev)) return false;
    return !(dev == 1u || (dev >= 044u && dev <= 047u) || (dev >= 060u && dev <= 062u));
}

bool is_terminal(uint32_t dev) {
    const MonSystem* sys = mon_system();
    for (size_t i = 0; i < sys->terminal_count; i++) {
        if (sys->terminals[i] == dev) return true;
    }
    return false;
}

bool mon_is_other_terminal(uint32_t dev) {
    return dev != 1u && dev != mon_session()->terminal_no && is_terminal(dev);
}

bool mon_terminal_other_session(uint32_t dev, MonSession** other) {
    if (!mon_is_other_terminal(dev)) return false;
    *other = NULL;
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->terminal_no == dev) *other = o;
    }
    return *other == NULL;
}

bool mon_is_no_device(uint32_t dev) {
    return dev == 0777u || (dev <= 077u && !mon_logical_device_defined(dev) && mon_file_number_resolve((int)dev) == (int)dev);
}

bool mon_is_plain_char_device(uint32_t dev) {
    return dev > 2u && dev <= 077u && is_character_device(dev) && mon_logical_device_defined(dev) && !is_terminal(dev);
}

bool mon_console_user_on(void) {
    for (const MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->terminal_no == 1u && (o->logged_in || o->logging_in)) return true;
    }
    return false;
}

int mon_system_set_terminals(const uint16_t* numbers, size_t count, char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    if (!numbers) {
        numbers = k_terminals;
        count = sizeof k_terminals / sizeof k_terminals[0];
    }
    if (count == 0u || count > MON_TERMINALS_MAX) {
        snprintf(why, why_max, "a terminal list has 1 to %u numbers", MON_TERMINALS_MAX);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        const unsigned n = numbers[i];
        if (n == 0u || n > 03777u || (n >= 0100u && n <= 0177u)) {
            snprintf(why, why_max, "%oB is not the logical device number of a terminal", n);
            return -1;
        }
        for (size_t j = 0; j < i; j++) {
            if (numbers[j] == n) {
                snprintf(why, why_max, "%oB is in the terminal list twice", n);
                return -1;
            }
        }
    }
    memcpy(sys->terminals, numbers, count * sizeof numbers[0]);
    sys->terminal_count = count;
    mon_device_records_reset();
    mon_tad_table_build();
    return 0;
}

static void system_init(MonSystem* sys) {
    memset(sys, 0, sizeof *sys);
    strcpy(sys->sintran_root, ".");
    sys->auto_scratch_64 = 1;
    sys->nd100_cpu = 100; /* ND-100/CX, 48-bit floating point: the lane-2 machine */
    sys->nd100_fpu = 48;
    sys->nd500_model = 5800; /* ND-5800, microprogram 11930: the lane-2 machine's 170B answer (probe MRVJ) */
    sys->nd500_micro = 11930u;
    sys->clock_pinned_epoch = MON_CLOCK_PINNED_EPOCH_DEFAULT;
    sys->initial_friend_access = MON_INITIAL_FRIEND_ACCESS_DEFAULT;
    sys->serving = &sys->console;
    sys->background_terminal[0] = 1u;
    memcpy(sys->terminals, k_terminals, sizeof k_terminals);
    sys->terminal_count = sizeof k_terminals / sizeof k_terminals[0];
    mon_tad_table_build_in(sys);
    for (size_t i = 0; i < sizeof k_background_rt / sizeof k_background_rt[0]; i++) {
        MonRtDescription* rt = &sys->background_rt[sys->background_rt_count++];
        rt->background_no = (uint16_t)(i + 1u);
        rt->terminal = (i == 0u) ? 1u : 0u;
        rt->address = k_background_rt[i].address;
        rt->name = k_background_rt[i].name;
        /* w[] is zero from the memset. Kept (mon_session.h): RSEGM, and STATUS, INIPR and ACTPR as an active
         * BAKnn has them. Lane 2 (MON lane low 2026-12-22, WSL ~/laneB-keep/q27/RESULT.txt, BAK01-BAK05 read
         * through the monitor's data page table): STATUS 000007B on every BAKnn, bit 0 5BACKGR (L07 SYMBOL-1-LIST
         * 5BACK=000000, "IF X.STATUS BIT 5BACKGR"), bit 15 5WAIT set only on BAK01 while its program waited in
         * 1B; INIPR 045616B on all five; ACTPR 045616B on BAK01, whose program ran, 0 on the four passive ones.
         * A BAKnn serving a program here is the active one, so ACTPR is INIPR. 5WAIT is left 0: a program
         * calling 27B is running (lane B's NFS-PLACE 27B on terminal 39: U1 bit 15 0, U18 100016B). What bits 1
         * and 2 of STATUS stand for was not read. */
        rt->w[MON_RT_STATU] = 0000007u;
        rt->w[MON_RT_INIPR] = 0045616u;
        rt->w[MON_RT_ACTPR] = 0045616u;
        rt->kept = MON_RT_KEPT(MON_RT_RSEGM) | MON_RT_KEPT(MON_RT_STATU) | MON_RT_KEPT(MON_RT_INIPR) |
                   MON_RT_KEPT(MON_RT_ACTPR);
        rt->connected_devices = 0u;
        /* words 2 and 3 as generated: 100B (044-S3IDPIT, BAK01 023337B and BAK02 023365B); a BAKnn
         * never logged in is listed with 64 on lane 2 (mon_slicer.h) */
        rt->slicer.inpri = 0100u;
        rt->slicer.prity = 0100u;
        rt->slicer.state = MON_SLICER_PASSIVE;
    }
    /* SINTRAN III's own RT programs are in mon_rt_table (mon_rt_table.h), generated from the L07 carve
     * (owner decision 2026-12-19); nothing to set up here. */
}

/* The sizes compiled here against the host's (mon_session.h MON_LAYOUT_CHECK; sintranx BUGS S108). */
int mon_layout_check(size_t system_size, size_t session_size, size_t program_size, char* why, size_t why_max) {
    static const char* const names[3] = { "MonSystem", "MonSession", "MonProgram" };
    const size_t host[3] = { system_size, session_size, program_size };
    const size_t lib[3] = { sizeof(MonSystem), sizeof(MonSession), sizeof(MonProgram) };
    for (int i = 0; i < 3; i++) {
        if (host[i] != lib[i]) {
            if (why != NULL && why_max > 0u) {
                snprintf(why, why_max, "%s is %zu bytes in this program and %zu in the monitor call library: "
                         "the two were built from two versions of the library; build again from one checkout",
                         names[i], host[i], lib[i]);
            }
            return -1;
        }
    }
    if (why != NULL && why_max > 0u) why[0] = '\0';
    return 0;
}

int mon_host_start(size_t system_size, size_t session_size, size_t program_size, const char* root, const char* user,
                   ConsoleIO* console, char* why, size_t why_max) {
    if (root && root[0]) mon_config_set_sintran_root(root);
    mon_config_set_current_user((user && user[0]) ? user : "SYSTEM");
    if (mon_layout_check(system_size, session_size, program_size, why, why_max) != 0) return -1;
    mon_init();
    mon_file_table_init();
    mon_vtm_invalidate();   /* the VTM file is looked for under this root and user */
    mon_file_table_set_console(console);
    static bool s_summary_registered = false;
    if (!s_summary_registered) {
        s_summary_registered = true;
        atexit(mon_command_summary);
    }
    return 0;
}

MonSystem* mon_system(void) {
    if (!s_system_ready) {
        system_init(&s_system);
        s_system_ready = true;
        mon_session_init(&s_system.console);
    }
    return &s_system;
}

const char* mon_session_rights_user(const MonSession* s) {
    if (s == NULL) return "";
    return s->rt_program != NULL ? "RT" : s->user;
}

MonSession* mon_session(void) {
    return mon_system()->serving;
}

MonProgram* mon_program(void) {
    return &mon_session()->program;
}

int mon_program_push(void) {
    MonSession* s = mon_session();
    if (s->caller_count >= MON_PROGRAM_DEPTH) return -1;
    s->callers[s->caller_count++] = s->program;
    memset(&s->program, 0, sizeof s->program);
    mon_file_table_push_generation();
    return 0;
}

int mon_program_pop(void) {
    MonSession* s = mon_session();
    if (s->caller_count == 0u) return -1;
    s->program = s->callers[--s->caller_count];
    mon_file_table_pop_generation();
    return 0;
}

void mon_session_set_hooks(MonSession* s, const MonSessionHooks* hooks) {
    MonSession* to = s ? s : &mon_system()->console;
    if (hooks) {
        to->hooks = *hooks;
    } else {
        memset(&to->hooks, 0, sizeof to->hooks);
    }
}

void mon_session_init(MonSession* s) {
    MonSystem* sys = mon_system();
    mon_session_remove(s);
    memset(s, 0, sizeof *s);
    strcpy(s->user, "GUEST");
    s->scratch_counter = 1;
    mon_session_set_terminal(s, 1u);
    if (s == &sys->console) {  /* the console is on the list until a host without one takes it off */
        s->listed = true;
        s->next = sys->sessions;
        sys->sessions = s;
    }
}

/* The terminal's background program: the one it has, else the lowest one given to none; 0: none left. */
static uint16_t background_of(uint16_t terminal_no, bool give) {
    MonSystem* sys = mon_system();
    uint16_t unused = 0u;
    for (uint16_t i = 0; i < MON_BACKGROUND_MAX; i++) {
        if (sys->background_terminal[i] == terminal_no) return (uint16_t)(i + 1u);
        if (sys->background_terminal[i] == 0u && unused == 0u) unused = (uint16_t)(i + 1u);
    }
    if (give && unused != 0u) sys->background_terminal[unused - 1u] = terminal_no;
    return unused;
}

uint16_t mon_background_give(uint16_t terminal_no) {
    return background_of(terminal_no, true);
}

void mon_session_set_terminal(MonSession* s, uint16_t terminal_no) {
    s->terminal_no = terminal_no;
    /* 5ECHO of the terminal (DFLAG bit 0, its record): off for a session that starts on it, as before the
     * bit moved into the record (mon_session.h tin_driver_echo: inference, the line before ended at its
     * break, which clears 5ECHO, MP-P2-TERM-DRIV 055214B). A free terminal keeps the start value 1. */
    mon_driver_echo_start_off(s);
    s->background_no = background_of(terminal_no, true);
    s->scratch_file[0] = '\0';
    if (s->background_no == 0u) return;
    snprintf(s->scratch_file, sizeof s->scratch_file, "(SCRATCH)SCRATCH%02u", (unsigned)s->background_no);
    MonRtDescription* rt = mon_session_rt(s);
    if (rt) rt->terminal = terminal_no;
}

static bool number_taken(uint16_t n) {
    for (const MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->terminal_no == n) return true;
    }
    return false;
}

uint16_t mon_session_add_why(MonSession* s, uint16_t terminal_no, char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    uint16_t n = terminal_no;
    if (!s || s->listed) {
        snprintf(why, why_max, "the session has a terminal already");
        return 0u;
    }
    for (size_t i = 0; n == 0u && i < sys->terminal_count; i++) {
        const uint16_t t = sys->terminals[i];
        if (!mon_terminal_is_tad(t) && !number_taken(t)) n = t;
    }
    if (n == 0u) {
        snprintf(why, why_max, "no terminal of this SINTRAN is free");
        return 0u;
    }
    if (!is_terminal(n) || number_taken(n)) {
        snprintf(why, why_max, is_terminal(n) ? "terminal %u has a session already"
                                              : "this SINTRAN has no terminal %u", (unsigned)n);
        return 0u;
    }
    if (background_of(n, false) == 0u) {
        snprintf(why, why_max, "no background program is left for terminal %u", (unsigned)n);
        return 0u;
    }
    /* The record is read before the session takes the terminal: the first read fills every record with
     * the start value 5ECHO on, and the session not yet on the list did not take it off, so the first
     * session began with the driver's echo on (sintranx BUGS S120). Read first, mon_session_set_terminal's
     * 5ECHO off goes into the record. */
    for (size_t i = 0; i < sys->terminal_count; i++) {
        if (sys->terminals[i] == n) s->terminals[1].terminal_mode = mon_device_record(n)->mode;   /* 52B (GTOT) */
    }
    mon_session_set_terminal(s, n);
    s->listed = true;
    s->next = sys->sessions;
    sys->sessions = s;
    /* A host that logs the user in before the session has its terminal (sintranx's session_init_call)
     * had no background program to start then: the log-in's slicer step now (mon_slicer.h) */
    if (s->logged_in && mon_session_rt(s) != NULL) mon_slicer_log_in(mon_session_rt(s));
    return n;
}

uint16_t mon_session_add(MonSession* s, uint16_t terminal_no) {
    char why[96];
    return mon_session_add_why(s, terminal_no, why, sizeof why);
}

void mon_session_remove(MonSession* s) {
    if (!s) s = &mon_system()->console;
    for (MonSession** at = &mon_system()->sessions; *at; at = &(*at)->next) {
        if (*at == s) {
            *at = s->next;
            s->next = NULL;
            s->listed = false;
            /* With the terminal goes its scratch file: the console of a host at whose console nobody
             * sits had SCRATCH01 open from mon_init, and the first terminal's open of it was refused
             * as open by another (-2109; sintranx BUGS S43). */
            mon_file_table_close_terminal_scratch(s);
            return;
        }
    }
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
        if (s->background_no != 0u && sys->background_rt[i].background_no == s->background_no) {
            return &sys->background_rt[i];
        }
    }
    return NULL;
}

void mon_program_page_table_switched(bool alternative)
{
    mon_program()->alternative_page_table = alternative;
    mon_log(MON_LOG_INFO, "page table: the program runs on its %s page table",
            alternative ? "alternative" : "normal");
}

void mon_program_load(MonCpuKind cpu, const char* name, uint32_t start_address) {
    MonProgram* p = mon_program();
    MonDomainInfo domain = p->domain;  /* the domain is set by mon_config_set_domain, kept */
    const bool was_running_nd100 = p->loaded && p->cpu == MON_CPU_ND100 && mon_session()->last_error.program_running;
    memset(p, 0, sizeof *p);
    p->domain = domain;
    p->cpu = cpu;
    p->loaded = true;
    mon_session()->mon_call_waits = false;
    mon_session()->ended = false;
    /* a wait of the session's last program is over (nd500x's run library has no end call): out of the queue */
    mon_timeq_hold_end(mon_session());
    p->start_address = start_address;
    if (cpu == MON_CPU_ND100) {
        /* S3CP 014217B: every start of a background program writes 144330B, GOTO-USER's default */
        mon_session()->goto_known = true;
        mon_session()->goto_address = (uint16_t)start_address;
    }
    p->started = (int64_t)time(NULL);
    snprintf(p->command_line, sizeof p->command_line, "%s", mon_session()->command_buffer);
    mon_session()->program_no++;
    /* An ND-500 program is started by the ND-500 monitor, an ND-100 program of the terminal still running (M42) */
    if (cpu == MON_CPU_ND500 && was_running_nd100)
        mon_last_error_nd500_program_start();
    else
        mon_last_error_program_start();
    /* S3CP RECOVER 070430B clears UEFLG bits 6 and 2 when a program is started by name (070213B the same for a
     * reentrant subsystem); its end leaves them. Lane 2 (nd-lang probe M2UF4): after a program ended with bit 2
     * set, errors typed at @ printed nothing until the next program was started (BUGS.md M192). Whether the
     * other ways of starting a program clear them too was not read. */
    mon_session()->ue_flags &= (uint16_t)~0104u;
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
    mon_request_halt(ctx, "a monitor call of a session that has ended");
    return 1;
}

void mon_cpu_executed(MonCpuKind cpu, uint64_t instructions) {
    if (cpu != MON_CPU_ND100 && cpu != MON_CPU_ND500) return;
    MonSession* s = mon_session();
    s->cpu_instructions[cpu] += instructions;
    s->cpu_used[cpu] = true;
    if (s->program.cpu == cpu) s->program.cpu_instructions += instructions;
}

void mon_cpu_rate_set(MonCpuKind cpu, uint64_t instructions_per_second) {
    if (cpu != MON_CPU_ND100 && cpu != MON_CPU_ND500) return;
    mon_system()->cpu_per_second[cpu] = instructions_per_second;
}

int mon_cpu_time_units(const MonSession* s, MonCpuKind cpu, bool program_only, uint64_t* units) {
    if (cpu != MON_CPU_ND100 && cpu != MON_CPU_ND500) return -1;
    const uint64_t rate = mon_system()->cpu_per_second[cpu];
    const MonSession* of = s ? s : mon_session();
    const uint64_t n = program_only ? of->program.cpu_instructions : of->cpu_instructions[cpu];
    if (n == 0u) {   /* nothing ran on that machine: 0 whatever the rate (nd500x has no ND-100) */
        *units = 0u;
        return 0;
    }
    if (rate == 0u) return -1;
    *units = n / rate * 50u + (n % rate) * 50u / rate;   /* 1/50 s, cut */
    return 0;
}
