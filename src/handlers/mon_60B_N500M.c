/*
 * MON 60B (48 decimal): N500M (ND-500 monitor function)
 *
 * The ND-100 program's way to control the ND-500 (manual ND-60.136.04A chapter 10; NDInsight
 * mon-analysis/60B-N500M/README.md: A the address of a list, params[0] the function code). ND-100 only.
 *
 * What is built: the functions lane 2 answered, with the ND-500 CPU state SINTRAN keeps between calls
 * (mon_nd500_state.h). Measured on lane 2, SINTRAN III VSX/500 L on nd100x with its ND-5000, user
 * SYSTEM on terminal 1, D T X loaded 2 3 4 (nd-lang probes MRVA-MRVG,
 * docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md section 3):
 *  - 15B RESRV and 16B RELES: back at P+2 with A 0 and D 0, T and X as loaded, every time (with zeros and
 *    with ND-500-MON-J's and NFS-PLACE's parameters, a second 15B while reserved, a 16B with nothing
 *    reserved, a 15B after a program ended holding a reservation). The first 15B after the boot wrote
 *    CR LF before it came back; no later one did, also from other programs in the same boot (run 4).
 *  - 0B RRREG register 5: as the first ND-500 use after the boot, CR LF CR LF "> Loading Control Store"
 *    CR LF "> Loading Swapper" on the terminal, then P+1 with A 002324B (run 5); after a 15B and a
 *    16B in the same log-in, P+1 with A 002007B (run 1). The value words were not written. 002007B is
 *    EILREG, ILLEGAL REGISTER NUMBER (5P-P2-MON60.NPL line 47); 002324B is the error "PLSWAPPER: Error in
 *    linking the pages for SWAPPER:DSEG out of SINTRAN III's memory map" (ND-05.017.01 error table), and
 *    other first uses gave 002007B (BUGS M193), so 002324B was the swapper's placing failing in that boot.
 * So SINTRAN starts its ND-500 at the first use after the boot, and what it prints and answers depends
 * on that. Only CPU 0 was measured (the lane-2 machine has one ND-500); every call here uses CPU 0.
 * The load lines went to terminal 1, which was both the caller's terminal and the console on lane 2:
 * which of the two SINTRAN writes them to is NOT VALIDATED; they go to the caller's terminal here.
 *  - 23B REACS (read control store), as SYSTEM-CONFIG calls it (MRVH, MRVI): the skip return with A 0 and D 0
 *    and the words read into the data area in a later program of the boot; P+1 with A and D 002034B and the area
 *    untouched before the ND-500 is started since the boot (MR23 first after a boot; after MRVB's 0B it skips):
 *    002034B is EUSRON, another user on the ND-500. Answered from the ND-500 machine setting (BUGS M167).
 *  - 170B (not in the manual), as ND-500-MON-J calls it after its 15B (MRVJ): P+2, A 0, D as loaded (MR70), the first parameter
 *    written 0 3 (CPU type), the second 000070B 11930 (version; MRVK). Answered for the setting 5800 / 11930 (M168).
 *  - 25B (micro start) with start address 0 (MRVK): P+2, A 0, D 0, nothing written.
 * Everything else stops by name: other functions, other registers, 16B or a 0B that is not the first
 * use and not after a 15B and a 16B.
 */

#include "mon.h"
#include "mon_config.h"
#include "mon_calling_gen.h"
#include "mon_nd500_state.h"
#include "mon_host_services.h"
#include "mon_nd500_domain.h"
#include "mon_standard_domains.h"
#include "mon_wait.h"
#include "mon_session.h"
#include "mon_terminal_state.h"

#include <stdio.h>
#include <string.h>

MonResult mon_60B_N500M(MonContext* ctx) {
    /* The manual's compatibility box: called from the ND-100 to control the ND-500. */
    mon_request_halt(ctx, "N500M (60B) from an ND-500 program: the call is ND-100 only (the manual)");
    return MON_ERROR;
}

static void put_text(const char* s) {
    for (; *s; s++) mon_terminal_put_byte(1u, (uint8_t)*s);
}

/* A double word of a parameter area, high 16 bits first (the 10B block's order). */
static uint32_t get_double(MonArea* area) {
    uint8_t w[4];
    mon_area_get(area, w, 4u);
    return ((uint32_t)w[0] << 24) | ((uint32_t)w[1] << 16) | ((uint32_t)w[2] << 8) | w[3];
}

static void put_double(MonArea* area, unsigned index, uint32_t v) {
    MonArea at = *area;
    at.addr += 2u * index;   /* ND-100: a word address */
    const uint8_t w[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    mon_area_put(&at, w, 4u);
}

/* The domain host (mon_nd500_domain.h); a stop by name when there is none. */
static const MonNd500DomainHost* domain_host(MonContext* ctx, const char* call) {
    const MonNd500DomainHost* h = mon_host_services()->nd500_domain;
    if (h == NULL || h->place == NULL || h->run == NULL || h->poll == NULL) {
        static char why[120];
        snprintf(why, sizeof why, "N500M (60B) function %s from an ND-100 program: this host runs no ND-500 domain "
                 "for it", call);
        mon_request_halt(ctx, why);
        return NULL;
    }
    return h;
}

static MonResult work_60B(MonContext *ctx, MonArgs_60B *a);

/* 60B 132B, LIST-STANDARD-DOMAINS. 5P-P2-MON60.NPL: no parameters (PARANT 10B, line 316), nothing copied in (5IFUNC
 * 5NOPAR, line 1331) and nothing copied back (FUNCS RET5, line 1939): SINTRAN hands the job to the ND-500 system
 * monitor, which prints the list on the terminal. Lane 2, MON lane low boot 253 (WSL ~/mlow-keep/b253-dbg.txt): the
 * skip return, A 0, D T X as loaded, nothing read changed. The bytes, from boot 200 (WSL ~/mlow-keep/b200-session.log;
 * the program's own CR LF before the call is its MON 2B, boot 253's MON trace): for each domain
 *
 *   CR LF CR LF
 *   CAT-CAT5-B          (Standard domain is initialized)                      the name in 20 places, CR LF
 *       Program segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1             segment in 3 places, decimal; CR LF
 *       Data    segment   1 : (PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1             no line end
 *
 * The program prints CR LF itself after the call returns (boot 253: MON 2B 15B and 12B at 176274B after the GRET
 * of this 60B), then "ND-5000: ". An earlier build here ended every line with CR LF and printed one CR LF before
 * the first domain: the same bytes except one CR LF too many before the prompt (m23 against boot 200, byte 763). A :DOM domain (161B) names its :DOM on both lines,
 * a pair (127B) its :PSEG and :DSEG. The segment is P's top five bits (LINKAGE-LOADER P B0000DD1: 22, COBOL-85-K01
 * P 080003D0: 1; THA gave the same in every domain measured). Every list measured said "initialized": a fresh boot
 * that started no domain (boot 253) and a domain just defined (COBOL-85-K01, new-planc
 * docs/measurements/test-system-layout-2026-12-13.md). The file is printed with the directory PACK-ONE and version 1,
 * as lane 2 printed every one (boot 199: SINTRAN opens the segment files by that name).
 *
 * Not measured, so these stop by name before anything is printed: no standard domain; a name of 20 characters or
 * more; a file not "(USER)NAME" or "(PACK-ONE:USER)NAME" with USER a whole user of USERS.JSON (a short user name,
 * as DEFINE-STANDARD-DOMAIN may be given, would be printed by SINTRAN as the user file holds it); P and THA on
 * different segments; a file typed with a type other than :DOM on a :DOM domain, any type on a pair, or a version.
 * 0, or -1 with why set. */
static int std_domain_line_file(const MonStandardDomain *d, char *file, size_t n, char *why, size_t whyn)
{
    const char *close = strchr(d->file, ')');
    if (d->file[0] != '(' || close == NULL || close[1] == '\0') {
        snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s's file %s is not (USER)NAME: "
                 "not measured", d->name, d->file);
        return -1;
    }
    const char *user = d->file + 1;
    const size_t dlen = (size_t)(close - user);
    const char *colon = memchr(user, ':', dlen);
    if (colon != NULL) {
        if ((size_t)(colon - user) != 8u || strncmp(user, "PACK-ONE", 8u) != 0) {
            snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s's file %s names another "
                     "directory than PACK-ONE: not measured", d->name, d->file);
            return -1;
        }
        user = colon + 1;
    }
    char uname[32];
    const size_t ulen = (size_t)(close - user);
    unsigned dir_index = 0u, user_index = 0u;
    if (ulen == 0u || ulen >= sizeof uname) {
        snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s's file %s has no user name that "
                 "fits: not measured", d->name, d->file);
        return -1;
    }
    memcpy(uname, user, ulen);
    uname[ulen] = '\0';
    if (mon_config_get_user_index(uname, &dir_index, &user_index) != 1) {
        snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s's file %s: %s is not a whole user "
                 "of " MON_CONFIG_USER_FILE ", how SINTRAN prints it is not measured", d->name, d->file, uname);
        return -1;
    }
    /* The file as typed to DEFINE-STANDARD-DOMAIN may carry its type. A :DOM domain given "(SYSTEM)CAT-CAT5-B06:DOM"
     * lists ":DOM;1" once, the same as one given no type (MON lane low boot 472, new-planc row MLB-DSD18B, lane 2), so
     * a typed :DOM is dropped here and the list adds it. Any other type, a :DOM typed on a :PSEG/:DSEG pair, or a
     * version is not measured and stops by name. */
    const char *fname = close + 1;
    const char *ftype = strchr(fname, ':');
    if (strchr(fname, ';') != NULL || (ftype != NULL && (!d->dom || strcmp(ftype, ":DOM") != 0))) {
        snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s's file %s carries a type or version "
                 "other than :DOM on a :DOM domain: not measured", d->name, d->file);
        return -1;
    }
    const size_t flen = (ftype != NULL) ? (size_t)(ftype - fname) : strlen(fname);
    snprintf(file, n, "(PACK-ONE:%s)%.*s", uname, (int)flen, fname);
    return 0;
}

static int list_standard_domains(MonContext *ctx, char *why, size_t whyn)
{
    MonStandardDomain d;
    char file[128];
    char line[200];
    size_t count = 0u;
    int r;
    (void)ctx;
    /* first every entry checked, so a stop prints nothing */
    for (; (r = mon_standard_domain_at(count, &d, why, whyn)) == 1; count++) {
        if (strlen(d.name) >= 20u) {
            snprintf(why, whyn, "N500M (60B) function 132B: the standard domain name %s of 20 characters or "
                     "more: not measured", d.name);
            return -1;
        }
        if ((d.p >> 27) != (d.tha >> 27)) {
            snprintf(why, whyn, "N500M (60B) function 132B: the standard domain %s has P %08X and THA %08X on "
                     "different segments: not measured", d.name, (unsigned)d.p, (unsigned)d.tha);
            return -1;
        }
        if (std_domain_line_file(&d, file, sizeof file, why, whyn) != 0)
            return -1;
    }
    if (r < 0)
        return -1;
    if (count == 0u) {
        snprintf(why, whyn, "N500M (60B) function 132B with no standard domain defined: not measured");
        return -1;
    }
    for (size_t i = 0u; i < count; i++) {
        if (mon_standard_domain_at(i, &d, why, whyn) != 1 ||
            std_domain_line_file(&d, file, sizeof file, why, whyn) != 0)
            return -1;
        const unsigned seg = (unsigned)(d.p >> 27);
        snprintf(line, sizeof line, "\r\n\r\n%-20s(Standard domain is initialized)\r\n", d.name);
        put_text(line);
        snprintf(line, sizeof line, "    Program segment %3u : %s:%s;1\r\n", seg, file, d.dom ? "DOM" : "PSEG");
        put_text(line);
        snprintf(line, sizeof line, "    Data    segment %3u : %s:%s;1", seg, file, d.dom ? "DOM" : "DSEG");
        put_text(line);
    }
    return 0;
}

/* Every 60B call from an ND-100 program leaves its registers in SINTRAN's record (lane B 2026-12-23, write watch on
 * 166006B-166015B over ND-500-MON-J, WSL ~/laneB-keep/qmonjrec): 034465B MOVEWs P X T A D L S B in at the call,
 * 141571B steps P to the skip and 141631B stores the answered A. Both of ND-500-MON-J's 60B calls did it (their
 * GMON registers, then A 0). An ESC after 15B restarts the program with them (mon_nd500_escape_break_stop). */
MonResult mon_work_60B_N500M(MonContext* ctx, MonArgs_60B* a) {
    const MonResult r = work_60B(ctx, a);
    MonNd100 *c = a->Area1.c;
    if (r == MON_SUCCESS && c != NULL && !ctx->wait_requested && !ctx->halt_requested)
    {
        MonNd500Cpu *cpu = mon_nd500_cpu(0u);
        cpu->regs60_x = c->x;
        cpu->regs60_t = c->t;
        cpu->regs60_a = (uint16_t)a->ValueA;
        cpu->regs60_d = c->d;
        cpu->regs60_l = c->l;
        cpu->regs60_b = c->b;
        cpu->have_regs60 = true;
    }
    return r;
}

static MonResult work_60B(MonContext *ctx, MonArgs_60B *a)
{
    static char why[320]; /* room for a standard domain file name (80) in the texts below */
    MonNd500Cpu* cpu = mon_nd500_cpu(0u);
    switch (a->FuncCode) {
    case 015u:   /* RESRV */
        if (!cpu->started) {
            put_text("\r\n");   /* the first 15B after the boot: CR LF only (MRVA, MRVC, MRVD runs 1-4) */
            cpu->started = true;
        }
        cpu->reserved = true;
        /* SGBRKADR := the address of the first parameter (5P-P2-MON60.NPL line 1899). ND-500-MON-J's entry is
         * 000011B, and on lane 2 an ESC restarted it at 000011B (S3SM5 150341B-150344B store SGBRKADR-1 as the
         * saved P; MON lane high 2026-12-23, nd100x -B and -R on lane 2). */
        cpu->break_addr = (uint16_t)a->Area1.addr;
        cpu->break_terminal = mon_session()->terminal_no; /* whose ESC it is (BUGS.md M190) */
        /* ND-500-MON-J's 15B has a second parameter (list 000011B, 000112B): lane 2 wrote the nine bytes "88. 8.17'"
         * there, from its first byte (lane B 2026-12-22, the debugger at 146256B, WSL ~/laneB-keep/nd60dbg3; before
         * it the area held 000000 000003 " 6. 6'"), and a zero byte after the apostrophe; the word after that is not
         * touched. The same ten bytes come on the first 15B after the boot and on a second 15B after a 16B (probe
         * MR15V, area filled with 125252B, lane 2 2026-12-23, WSL ~/laneB-keep/qmr15v).
         * Where the text comes from (read 2026-12-23, MON lane low): FRES5 (5P-P2-MON60.NPL 035152B, function 15B)
         * does T:=5P2; A:=11; CALL TOUSMOVE, copying 11B (nine) bytes from the ND-500 system monitor's message
         * buffer to the second parameter. On the lane-2 pack ND5000.IMG the bytes "88. 8.17'" then a 0 byte then
         * "L00'" lie at byte 821258 (2048-byte page 401) and again at page 1355, and the monitor's banner text
         * "ND-500/5000 MONITOR  Version J04 88. 6.16 / 88. 8.17" is at page 7467: the date of the ND-500 monitor
         * J04. Which file those pages belong to is not read. A list with no second
         * parameter (the probes MRVA-MRVD) gets nothing written. */
        if (a->Area2.addr != 0u) {
            static const uint8_t ver[10] = {'8', '8', '.', ' ', '8', '.', '1', '7', '\'', 0};
            mon_area_put(&a->Area2, ver, sizeof ver);
        }
        /* D back as loaded: MR70's 15B (ND-500-MON-J's list, D 6) stored D 6 after the call (lane 2 2026-12-23, WSL
         * ~/laneB-keep/qmr70). The earlier probes stored with STD, so the D they showed was A. */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 016u:   /* RELES */
        if (!cpu->started) {
            mon_request_halt(ctx, "N500M (60B) function 16B as the first ND-500 use since the start: not measured");
            return MON_ERROR;
        }
        if (cpu->reserved) cpu->released = true;
        cpu->reserved = false;
        /* The ESC restart address goes with the process: SGBRK = DASEG+1, a word of the ND-500 process's data
         * segment (5P-P2-MON60.NPL lines 157, 1899). On lane 2, after ND-500-MON-J's EXIT (this 16B, read with the
         * debugger at its MON) PLANC-100-C on the same terminal answered ESCAPE with "USER BREAK AT 2176B" (MON lane
         * high 2026-12-23, WSL ~/laneH-keep/m2-same; BUGS.md M190). */
        cpu->break_addr = 0u;
        cpu->break_terminal = 0u;
        /* D as loaded: 0 -> 0 and 5 -> 5 (MRVK, M2VKD with D stored alone, lane 2 2026-12-23) */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 0u:     /* RRREG */
        if (a->Param1 != 5u) {
            snprintf(why, sizeof why, "N500M (60B) function 0B register %o: only register 5 was measured",
                     (unsigned)a->Param1);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (!cpu->started) {
            put_text("\r\n\r\n> Loading Control Store\r\n> Loading Swapper");   /* MRVB run 5 */
            cpu->started = true;
            /* A 002007B EILREG, D as loaded: the A FRREG gives back is the ND-500 system monitor's error word
             * (ZAREG; 5P-P2-MON60.NPL 035035B-035042B: an error goes to RET5 before FRREG copies a value). The
             * first use gave it with MRVB's :PROG alone (qdbg0b-a) and with MRVB then MR30 (qmrvb-b), lane 2
             * 2026-12-23. One boot gave 002324B, PLSWAPPER failing to link SWAPPER:DSEG's pages from SINTRAN's
             * memory map (BUGS M193); the swapper here has no such memory map to fail on. */
            a->ValueA = 02007u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
        } else if (cpu->released && !cpu->reserved) {
            /* after a 15B and a 16B (MRVB run 1; MRVA then MRVB, D stored alone: A 002007B, D 2 -> 2, BUGS M193) */
            a->ValueA = 02007u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
        } else {
            mon_request_halt(ctx, "N500M (60B) function 0B: only the first ND-500 use and after a 15B and a 16B "
                                  "were measured");
            return MON_ERROR;
        }
        a->Skip = 0u;
        break;
    case 023u: {  /* REACS, read control store (SYSTEM CONFIGURATION A00 at its P=036727) */
        /* Answered as if the microprogram of the ND-500 machine setting were loaded (Ronny 2026-12-18: "high level,
         * version only"; BUGS M167). A control-store cell is eight words of CONT-STORE-5000:DATA, a read of nine
         * gives them and a 0 (lane 2, nd-lang xmsg-200b-plan-2026-12-18.md section 14). SYSTEM-CONFIG uses only word
         * 6 of the nine, masked to 14 bits, at cells 0 and 7777B, as the microprogram number (its disassembly,
         * 027470B and 027755B). That word gets the setting's number; no other word is invented, so the rest of the
         * area is not written and any other cell or count stops by name. NOTE: in the real ND-5800 file word 6 of
         * cell 0 is 014517B and the number 11930 is word 7; word 6 is where the program looks (section 14). */
        if (!cpu->started) {
            /* Before the ND-500 is started since the boot (no 0B first use yet): P+1, A 002034B (EUSRON), D T X as
             * loaded, the data area not written, at cells 0 and 7777B and again; the call does not start it (probe
             * MR23 as the first program after a boot, D stored alone, lane 2 2026-12-23, WSL ~/laneB-keep/qmr23;
             * after MRVB's 0B in the same boot MR23 got the skip and the words, qmr23b; BUGS M193) */
            a->ValueA = 02034u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 0u;
            break;
        }
        uint8_t w[4];
        mon_area_get(&a->Area1, w, 4u);
        const uint32_t cell = ((uint32_t)w[0] << 24) | ((uint32_t)w[1] << 16) | ((uint32_t)w[2] << 8) | w[3];
        mon_area_get(&a->Area2, w, 4u);
        const uint32_t count = ((uint32_t)w[0] << 24) | ((uint32_t)w[1] << 16) | ((uint32_t)w[2] << 8) | w[3];
        if ((cell != 0u && cell != 07777u) || count != 011u) {
            snprintf(why, sizeof why, "N500M (60B) function 23B: control-store cell %lo, %lu words: only the "
                     "microprogram number at cells 0 and 7777B, nine words, is given", (unsigned long)cell,
                     (unsigned long)count);
            mon_request_halt(ctx, why);   /* BUGS M167 */
            return MON_ERROR;
        }
        unsigned micro = 0;
        mon_config_get_nd500_machine(NULL, &micro);
        MonArea word6 = a->Area3;
        word6.addr += 6u;   /* ND-100: a word address */
        const uint8_t v[2] = {(uint8_t)(micro >> 8), (uint8_t)micro};
        mon_area_put(&word6, v, 2u);
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;   /* MRVI: skip, A 0; D as loaded, 11B -> 11B (MRVH/MRVI rerun with D stored alone, 2026-12-23) */
        break;
    }
    case 025u: {  /* MICST, micro start: SYSTEM-CONFIG's call with address 0 */
        /* Lane 2 (probe MRVK, SYSTEM-CONFIG's list): skip, A D 0, the text area after the address not written.
         * As if the microprogram is loaded there is nothing to start. Other addresses were not measured. */
        uint8_t w[4];
        mon_area_get(&a->Area1, w, 4u);
        if (w[0] | w[1] | w[2] | w[3]) {
            mon_request_halt(ctx, "N500M (60B) function 25B with a start address other than 0: not measured");
            return MON_ERROR;
        }
        /* D as loaded: 0 -> 0 and 5 -> 5 (MRVK, M2VKD with D stored alone, lane 2 2026-12-23) */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    }
    case 0170u: {  /* FGCPUTYPE: READ ND-500 CPU-TYPE AND MIC.VERSION (5P-P2-MON60.NPL) */
        /* Lane 2 (probes MRVJ, MRVK, the parameters set to 125252B first): skip, A D 0, the CPU type 0 3 and the
         * version 000070B 11930 written. Measured only on the ND-5800 with microprogram 11930; what 3 and 070B
         * stand for is not known, so another setting stops by name (BUGS M168). */
        int model = 0; unsigned micro = 0;
        mon_config_get_nd500_machine(&model, &micro);
        if (model != 5800 || micro != 11930u) {
            snprintf(why, sizeof why, "N500M (60B) function 170B on an ND-%d with microprogram %u: only the ND-5800 "
                     "with 11930 was measured", model, micro);
            mon_request_halt(ctx, why);   /* BUGS M168 */
            return MON_ERROR;
        }
        static const uint8_t type[4] = {0u, 0u, 0u, 3u};
        const uint8_t ver[4] = {0u, 070u, (uint8_t)(micro >> 8), (uint8_t)micro};
        mon_area_put(&a->Area1, type, 4u);
        mon_area_put(&a->Area2, ver, 4u);
        /* D back as loaded: probe MR70 loads D 7 and stores D alone after the MON 60 (COPY SD DA, STA): 7 (lane 2
         * 2026-12-23, WSL ~/laneB-keep/qmr70). MRVJ's "D 0" was A: it stored with STD, which writes A and D as a pair.
         * FGCPUTYPE only writes the two parameters and goes to RET5 (5P-P2-MON60.NPL). */
        a->ValueA = 0u;
        a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
        a->Skip = 1u;
        break;
    }
    /* ND-500-MON-J's calls for ND TEST-REAL, ND BM-FILERE-B02 and ND NC-A06 on lane 2 (lane B 2026-12-22, the
     * debugger at its MON 60 146256B and both returns, guest trace in WSL ~/laneB-keep/nd60dbg3): A as below, D T X
     * back as loaded every time, no parameter area written. The SINTRAN side only hands these to the ND-500 monitor
     * (5P-P2-MON60.NPL: 55B ISPLACE clears 55REP in the message, 130B ISFSYDOM copies the name, 142B 5NOPAR). */
    case 0127u:
    case 0161u:
    { /* DEFDOM, define a standard domain (DEFINE-STANDARD-DOMAIN in the ND-500 monitor); 161B the same for a domain
       * that is one :DOM file ("new domain format"). SINTRAN's side is one body for both: INDFSYDOM and IDFSYDOM
       * copy the record to the MON 60 buffer and hand the call to the ND-500 monitor (5P-P2-MON60.NPL 033512B);
       * there they are FUNCS 161 5NDFS and 127 5DFSY (030-S3SM5 167744B and 167736B), two bodies, 170164B and
       * 167752B, not read through. */
        /* 161B, lane 2 (ND-500 lane 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md section 20,
         * nd-lang 51a968a01, WSL ~/n500-lane/pdd0 and pdd8): DEFINE-STANDARD-DOMAIN PLANC2,(DOMAIN-USER)PLANC-500-G00
         * gave the list 002601 (161B) 000525 011101 000000 000031 000722 and the record 050114 040516 041462 023404
         * 000001 000003 000000 000000 000000 004000 003134 004015 110656: the name as in 127B, P and THA at the same
         * words, words 7-8 0 0 (in every 127B record 016523 000102). Word 2 is the domain file, ended by an
         * apostrophe (word 4 is 31B, the length less one). The answer: the skip, A 0. What words 4-5 (1, 3) are is
         * NOT VALIDATED: they lie in the name field of words 0-6, where 127B's records hold bytes left over from
         * earlier use, and they are not kept, as there. Words 7-8 other than 0 0 are not measured and stop. */
        const bool dom = a->FuncCode == 0161u;
        /* Lane 2 (ND-500 lane 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md section 16, nd-lang
         * 9c43dffd7, WSL ~/n500-lane/defc8): DEFINE-STANDARD-DOMAIN ADA2,(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00 gave
         * the list 003525 (127B) 000630 000066 000065 001151. Word 1 is a record: the name ended by an apostrophe at
         * word 0 (040504 040462 023560 for ADA2, 040504 040447 000560 for ADA), P at words 9-10 (004000 037551),
         * THA at words 11-12 (004004 021116); words 3-8 were the same for both names. Word 4 is the domain file,
         * ended by an apostrophe. Inside the call SINTRAN opened and closed the :PSEG and :DSEG; the answer was the
         * skip, A 0, D T X as loaded. The same name again: P+1, A 002102B (the monitor printed "Name already
         * used"). A domain that is not there makes no 127B (the monitor prints NO SUCH DOMAIN). SINTRAN keeps the
         * entry in a segment on the pack (SEGFIL0), so it lasts over a restart: here SINTRANX/STANDARD-DOMAINS.json.
         * The name is ended by an apostrophe within bytes 0-14 (LINK-LOAD-ADA: the apostrophe in the low byte of
         * word 6; LLADA2: words 4-6 left over from earlier use, ND-500 lane ~/n500-lane/lla and llb). A name of 14
         * characters fills words 0-6 and its apostrophe is the high byte of word 7 (MON lane low boot 376, MLB-DSD16:
         * COBOL-85-K01XY and LINKAGE-LOADER gave word 7 023523, COBOL-85-K01 016523, WSL ~/mlow-keep/b376-dbg.txt;
         * the skip, A 0 for the new name). A name of 17 characters fills bytes 0-16 with its apostrophe in byte 17,
         * just before P (MON lane low boot 497, MLB-DSD17: COBOL-85-K01XYZWV, record words 0-8 041517 ... 055127
         * 053047, the skip, A 0, WSL ~/mlow-keep/b497-dbg.txt). No apostrophe within bytes 0-17 (a name of 18 or
         * more, which would reach P) is not measured and stops. 15 and 16 characters are not measured either; they
         * are taken the same way, since the apostrophe ends the name in every length seen. Words 7-8 (016523 000102) were the same for every
         * domain defined, on two packs and two users; their meaning and that of the entry words 1D53 0042 0005 are
         * NOT VALIDATED, so they are not kept. */
        uint8_t rec[26], text[96];
        MonStandardDomain sd;
        memset(&sd, 0, sizeof sd);
        mon_area_get(&a->Area1, rec, sizeof rec);
        size_t n = 0;
        while (n < 18u && rec[n] != '\'')
            n++;
        if (n == 0u || n == 18u)
        {
            mon_request_halt(
                ctx,
                "N500M (60B) function 127B with a name not ended within the record's bytes 0-17: "
                "not measured");
            return MON_ERROR;
        }
        memcpy(sd.name, rec, n);
        /* 161B: record words 7-8 (bytes 14-17) were 0 0 in every short name measured. A name whose apostrophe is
         * in word 7 (byte 14) is a 14-character name, and real SINTRAN accepts it for 161B (MON lane low boot 481,
         * new-planc row MLB-DSD19: DSD14CHARNAMEX, the skip, A 0). Its record words were not seen there (no
         * debugger), only sintranx m26's (LINKAGE-LOADER', word 7 023400B, word 8 0). So the apostrophe itself
         * may be in those bytes; any other byte there not 0 is not measured and stops. BUGS M249. */
        if (dom)
        {
            for (size_t i = 14u; i < 18u; i++)
            {
                if (i != n && rec[i] != 0u)
                {
                    mon_request_halt(
                        ctx, "N500M (60B) function 161B with record words 7-8 not 0 0 after the name: not measured");
                    return MON_ERROR;
                }
            }
        }
        sd.dom = dom;
        sd.p = ((uint32_t)rec[18] << 24) | ((uint32_t)rec[19] << 16) | ((uint32_t)rec[20] << 8) |
               rec[21];
        sd.tha = ((uint32_t)rec[22] << 24) | ((uint32_t)rec[23] << 16) | ((uint32_t)rec[24] << 8) |
                 rec[25];
        mon_area_get(dom ? &a->Area2 : &a->Area4, text, sizeof text);
        size_t m = 0;
        while (m < sizeof sd.file - 1u && text[m] != '\'' && text[m] != 0u)
            m++;
        if (m == 0u || text[m] != '\'')
        {
            mon_request_halt(ctx, dom ? "N500M (60B) function 161B with a domain file text not "
                                        "ended by an apostrophe "
                                        "within 79 characters: not measured"
                                      : "N500M (60B) function 127B with a domain file text not "
                                        "ended by an apostrophe "
                                        "within 79 characters: not measured");
            return MON_ERROR;
        }
        memcpy(sd.file, text, m);
        const int added = mon_standard_domain_define(&sd, why, sizeof why);
        if (added < 0)
        {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        a->ValueA = added ? 0u : 02102u;
        a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
        a->Skip = added ? 1u : 0u;
        break;
    }
    case 0130u:
    { /* PLADOM, start standard domain */
        /* The name is kept for the place (10B): lane 2's NC-A06 gave "NC-A06'" (047103 026501 030066 023455), the
         * apostrophe ending it; the bytes after it are not part of the name. */
        uint8_t name[32];
        mon_area_get(&a->Area1, name, sizeof name);
        size_t n = 0;
        while (n + 1u < sizeof name && name[n] != '\'' && name[n] != 0u)
            n++;
        memcpy(cpu->domain, name, n);
        cpu->domain[n] = '\0';
        cpu->placed = false;
        cpu->have_start = false;
        cpu->named = true;
        cpu->running = false;
        cpu->standard = false;
        MonStandardDomain sd;
        const int found = mon_standard_domain_find(cpu->domain, &sd, why, sizeof why);
        if (found < 0)
        {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (found == 0)
        {
            /* No standard domain of that name: P+1 with A 002113B (TEST-REAL, BM-FILERE-B02, NC-A06, COBOL-85-K01,
             * FORTRAN-500-K02 on lane 2). What 002113B means is NOT VALIDATED. */
            a->ValueA = 02113u;
            a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
            a->Skip = 0u;
            break;
        }
        /* A standard domain (ND ADA on lane 2, ND-500 lane 2026-12-23, nd-lang
         * docs/measurements/nd500-registers-2026-12-23.md section 16, WSL ~/n500-lane/ad7): the skip, A 0, D T X as
         * loaded; its P (004000 037551) in words 0-1 of the second area, words 2-23 unchanged; no 55B, 6B or 56B
         * follow, so the start is the one 127B kept, and the 10B places the domain from its file. The ND-100 made
         * one 274B for (PACK-ONE:ADA-COMMON)ADA-COMPILER-A00:PSEG;1 and no file open: the domain is placed from its
         * file by the host here. Whether THA must be set at the place is NOT VALIDATED (the 10B gave THA 0804224E,
         * the value 127B kept). */
        memcpy(cpu->std_name, cpu->domain, n); /* n < 31: the name as read above */
        cpu->std_name[n] = 0;
        snprintf(cpu->domain, sizeof cpu->domain, "%s", sd.file);
        cpu->standard = true;
        cpu->std_tha = sd.tha;
        cpu->std_dom = sd.dom;
        cpu->start = sd.p;
        cpu->have_start = true;
        put_double(&a->Area2, 0u, sd.p);
        a->ValueA = 0u;
        a->ValueD = a->Area1.c ? a->Area1.c->d : 0u;
        a->Skip = 1u;
        break;
    }
    case 0132u:   /* LISYDOM, list the standard domains (LIST-STANDARD-DOMAINS in the ND-500 monitor) */
        if (list_standard_domains(ctx, why, sizeof why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 0142u:   /* DEFINF: the skip return, A 0 (TEST-REAL, BM-FILERE-B02, NC-A06 after its RUNN too) */
    case 055u:    /* SPLAC, start place: the skip return, A 0 (BM-FILERE-B02, NC-A06) */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    /* ND NC-A06 on lane 2 (lane B 2026-12-22, the debugger at the MON 60 146256B, WSL
     * ~/laneB-keep/q42/laneB-q42-calls.txt): every one of these came back at P+2 with A 0 and D T X as loaded. */
    /* 6B, place one segment in the old domain format (5P-P2-MON60.NPL line 1350, ISEGLOAD: the name, P1, and the
     * shared-part words, P5, copied to the MON 60 buffer, then 5NOPAR hands the job to the ND-500 side). ND
     * FORTRAN-500-K02 on lane 2 (lane B 2026-12-23, WSL ~/laneB-keep/q60b6 and q60b6m): two calls between 55B and
     * 56B, P1 "(PACK-ONE:DOMAIN-USER)FORTRAN-500-K02'"; each came back at P+2 with A 0, D T X B L as loaded, and
     * the list and the first 16 words of each area unchanged. On the ND-5000 each followed a MON 377B of
     * SINTRAN's ND-500 swapper (nd100x bridge log "MON 377B swapper words") and changed no mailbox, page or
     * segment that the bridge logs. sintranx runs no ND-500 swapper: the host places the domain from its name at
     * the first 10B (the Q42 design), as for 160B below. What the swapper does with the words is not carved. */
    case 06u:
        /* ND (ADA-COMMON)ADA-COMPILER-A00, the file form of the start (lane 2, MON lane low 2026-12-24, list address
         * trace and dumps; nd-lang docs/measurements/nd500-registers-2026-12-23.md has the list addresses): no 130B
         * comes, the calls are 55B, 6B, 6B, 56B, 10B. Its P1 is "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00'", so when no
         * 130B has named the domain since the last place, the first 6B's P1 is the domain (up to the apostrophe). */
        if (!cpu->named) {
            uint8_t name6[sizeof cpu->domain];
            mon_area_get(&a->Area1, name6, sizeof name6);
            size_t n6 = 0;
            while (n6 + 1u < sizeof name6 && name6[n6] != '\'' && name6[n6] != 0u)
                n6++;
            if (n6 == 0u || n6 + 1u >= sizeof name6 || name6[n6] != '\'') {
                mon_request_halt(ctx, "N500M (60B) function 6B with no 130B before it: its P1 is no name ending in "
                                      "an apostrophe (not measured)");
                return MON_ERROR;
            }
            memcpy(cpu->domain, name6, n6);
            cpu->domain[n6] = '\0';
            cpu->named = true;
            cpu->placed = false;
            cpu->have_start = false;
            cpu->running = false;
            cpu->standard = false;
        }
        /* the answer is that of 160B (lane B q60b6, the comment above) */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 0160u:   /* place a segment: two calls; neither area changed */
        /* The segment words 160B is given (at 053432B: 000101 000000 040000 000002 166276 ...) are not used: the
         * domain is placed by the host from its name at the first 10B (the Q42 design, nd-lang plan page). What
         * the words mean was not read (ndmonlib BUGS M184). */
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 056u:    /* end the place: its first area holds the start address (004000 000004 for NC-A06) */
        cpu->start = get_double(&a->Area1);
        cpu->have_start = true;
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 010u: {  /* read the register block into the first area: 53 registers, high word first */
        const MonNd500DomainHost* h = domain_host(ctx, "10B");
        if (h == NULL) return MON_ERROR;
        if (!cpu->placed) {
            if (cpu->domain[0] == '\0' || !cpu->have_start) {
                mon_request_halt(ctx, "N500M (60B) function 10B before 130B and 56B named the domain and its start: "
                                      "not measured");
                return MON_ERROR;
            }
            char hw[160] = "";
            /* A standard domain: the host is given its 127B record (ND-500 lane 2026-12-23: `ND ADA` reads no DESC,
             * :LINK or :DOM, only the :PSEG is looked up; 127B opened the :PSEG and the :DSEG). */
            /* One defined by 161B is one :DOM file (LIST-STANDARD-DOMAINS gave program and data segment both
             * (PACK-ONE:DOMAIN-USER)PLANC-500-G00:DOM;1, section 20). */
            char pseg[sizeof cpu->domain + 8], dseg[sizeof cpu->domain + 8],
                domf[sizeof cpu->domain + 8];
            snprintf(pseg, sizeof pseg, "%s:PSEG", cpu->domain);
            snprintf(dseg, sizeof dseg, "%s:DSEG", cpu->domain);
            snprintf(domf, sizeof domf, "%s:DOM", cpu->domain);
            const MonNd500StandardDomain std = {
                cpu->std_name, cpu->std_dom ? NULL : pseg, cpu->std_dom ? NULL : dseg, cpu->start,
                cpu->std_tha,  cpu->std_dom ? domf : NULL};
            if (h->place(h->ctx, mon_session(), cpu->domain, cpu->start,
                         cpu->standard ? &std : NULL, cpu->regs, hw, sizeof hw) != 0)
            {
                snprintf(why, sizeof why, "N500M (60B) function 10B: the domain %s could not be placed: %s",
                         cpu->domain, hw);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
            if (cpu->regs[0] != cpu->start) {
                snprintf(why, sizeof why, "N500M (60B) function 10B: the domain %s starts at %08lX, 56B gave %08lX",
                         cpu->domain, (unsigned long)cpu->regs[0], (unsigned long)cpu->start);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
            cpu->placed = true;
            cpu->named = false;   /* the next place is named again, by 130B or a 6B */
        }
        /* Lane 2 wrote P (004000 000004) and PS (046110 000012) there and left the zero words zero; lane B's earlier
         * read (WSL ~/laneB-keep/q10b) gave the whole 53 registers. That the count in the list (77B) does not cut
         * the block was NOT VALIDATED. */
        for (unsigned i = 0; i < MON_ND500_REGS; i++) put_double(&a->Area1, i, cpu->regs[i]);
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    }
    case 1u: {    /* write a register: the register number, then the value, both double words */
        const uint32_t n = get_double(&a->Area1);
        if (n >= MON_ND500_REGS) {
            snprintf(why, sizeof why, "N500M (60B) function 1B, register %lo: there are 65B registers",
                     (unsigned long)n);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        /* NC-A06 wrote register 47B := 0; a value written comes back in the next 10B (lane B q39). What it does
         * to the run is the host's: the block goes to it at 12B. */
        cpu->regs[n] = get_double(&a->Area2);
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    }
    case 012u: {  /* RUNN: start the domain and wait until it stops */
        const MonNd500DomainHost* h = domain_host(ctx, "12B");
        if (h == NULL) return MON_ERROR;
        char hw[160] = "";
        if (!cpu->running) {
            if (!cpu->placed) {
                mon_request_halt(ctx, "N500M (60B) function 12B before the domain was placed (10B): not measured");
                return MON_ERROR;
            }
            if (h->run(h->ctx, mon_session(), cpu->regs, hw, sizeof hw) != 0) {
                snprintf(why, sizeof why, "N500M (60B) function 12B: the domain %s could not be started: %s",
                         cpu->domain, hw);
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
            cpu->running = true;
        }
        uint32_t regs[MON_ND500_REGS];
        memcpy(regs, cpu->regs, sizeof regs);
        MonNd500DomainEnd how = MON_ND500_END_OTHER;
        MonCallWait w;
        memset(&w, 0, sizeof w);
        const MonNd500DomainState st = h->poll(h->ctx, mon_session(), regs, &how, &w, hw, sizeof hw);
        if (st == MON_ND500_DOMAIN_RUNNING) {
            mon_request_wait(ctx, &w);   /* made again when the host wakes it */
            return MON_SUCCESS;
        }
        cpu->running = false;
        if (st != MON_ND500_DOMAIN_STOPPED) {
            snprintf(why, sizeof why, "N500M (60B) function 12B: the domain %s: %.80s", cpu->domain, hw);
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        memcpy(cpu->regs, regs, 37u * sizeof regs[0]);   /* 37 to 52 stay as the program wrote them */
        if (how != MON_ND500_END_PROGRAM) {
            /* the host's text for the stop (sintranx gives the inner halt's own text, a MON call stopped by name
             * for one) is carried on, so the real stop is not hidden behind this one */
            snprintf(why, sizeof why, "N500M (60B) function 12B: the domain %s stopped other than by its own end: %s",
                     cpu->domain, hw[0] != '\0' ? hw : "not measured");
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        /* Lane 2, NC-A06 ended by EXIT: the stop reason (first area) 0 0. RUNN also wrote 40 words of its second
         * area (000306B: "SCRATCH-0001:NRF' " and then binary words); what they are was not read, so nothing is
         * written there (ndmonlib BUGS M184). */
        put_double(&a->Area1, 0u, 0u);
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    }
    /* 37B (CSLOA, load the control store) and 54B (RUNSW, start the swapper), as ND FORTRAN-500-K02 calls them as its
     * third and fourth 60B (ND-500 lane on lane 2, 2026-12-23, nd-lang docs/measurements/nd500-registers-2026-12-23.md
     * sections 13 and 14): both back at P+2 with A 0 and D T X as loaded, the list not written. On lane 2 37B opened
     * (SYSTEM)CONTROL-1-STORE:DATA (056B, not there), then (SYSTEM)CONTROL-STORE:DATA, read it whole and closed it;
     * 54B starts SINTRAN's ND-500 swapper process. Ronny 2026-12-23 (plan page question 60): sintranx emulates the
     * ND-500 at a high level, so both act as done: the states set, no file read, no swapper run. The 174B check
     * CSLOA makes on an empty name (words 40B and 43B of the ND-500 CPU datafield not 0) was read in the code only,
     * not measured, so it is not built (BUGS.md M196). */
    case 037u:
        cpu->control_store_loaded = true;
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    case 054u:
        cpu->swapper_placed = true;
        a->ValueA = 0u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 1u;
        break;
    default:
        snprintf(why, sizeof why, "N500M (60B) function %oB from an ND-100 program: not measured",
                 (unsigned)a->FuncCode);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
