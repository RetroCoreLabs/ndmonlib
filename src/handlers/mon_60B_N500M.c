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
 *    CR LF "> Loading Swapper" on the terminal, then P+1 with A and D 002324B (run 5); after a 15B and a
 *    16B in the same log-in, P+1 with A and D 002007B (run 1). The value words were not written. What
 *    002324B and 002007B are was not looked up.
 * So SINTRAN starts its ND-500 at the first use after the boot, and what it prints and answers depends
 * on that. Only CPU 0 was measured (the lane-2 machine has one ND-500); every call here uses CPU 0.
 * The load lines went to terminal 1, which was both the caller's terminal and the console on lane 2:
 * which of the two SINTRAN writes them to is NOT VALIDATED; they go to the caller's terminal here.
 *  - 23B REACS (read control store), as SYSTEM-CONFIG calls it (MRVH, MRVI): the skip return with A 0 and D 0
 *    and the words read into the data area in a later program of the boot; P+1 with A and D 002034B and the area
 *    untouched in the first program after the boot: 002034B is EUSRON, another user on the ND-500. Answered from
 *    the ND-500 machine setting (BUGS M167).
 *  - 170B (not in the manual), as ND-500-MON-J calls it after its 15B (MRVJ): P+2, A 0, D 0, the first parameter
 *    written 0 3 (CPU type), the second 000070B 11930 (version; MRVK). Answered for the setting 5800 / 11930 (M168).
 *  - 25B (micro start) with start address 0 (MRVK): P+2, A 0, D 0, nothing written.
 * Everything else stops by name: other functions, other registers, 16B or a 0B that is not the first
 * use and not after a 15B and a 16B.
 */

#include "mon.h"
#include "mon_config.h"
#include "mon_calling_gen.h"
#include "mon_nd500_state.h"
#include "mon_terminal_state.h"

#include <stdio.h>

MonResult mon_60B_N500M(MonContext* ctx) {
    /* The manual's compatibility box: called from the ND-100 to control the ND-500. */
    mon_request_halt(ctx, "N500M (60B) from an ND-500 program: the call is ND-100 only (the manual)");
    return MON_ERROR;
}

static void put_text(const char* s) {
    for (; *s; s++) mon_terminal_put_byte(1u, (uint8_t)*s);
}

MonResult mon_work_60B_N500M(MonContext* ctx, MonArgs_60B* a) {
    static char why[160];
    MonNd500Cpu* cpu = mon_nd500_cpu(0u);
    switch (a->FuncCode) {
    case 015u:   /* RESRV */
        if (!cpu->started) {
            put_text("\r\n");   /* the first 15B after the boot: CR LF only (MRVA, MRVC, MRVD runs 1-4) */
            cpu->started = true;
        }
        cpu->reserved = true;
        /* ND-500-MON-J's 15B has a second parameter (list 000011B, 000112B): lane 2 wrote the nine bytes "88. 8.17'"
         * there, from its first byte (lane B 2026-12-22, the debugger at 146256B, WSL ~/laneB-keep/nd60dbg3; before
         * it the area held 000000 000003 " 6. 6'"). The bytes after the apostrophe were not read; none is written.
         * Where SINTRAN takes the text from is NOT VALIDATED. A list with no second
         * parameter (the probes MRVA-MRVD) gets nothing written. */
        if (a->Area2.addr != 0u) {
            static const uint8_t ver[9] = {'8', '8', '.', ' ', '8', '.', '1', '7', '\''};
            mon_area_put(&a->Area2, ver, sizeof ver);
        }
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
        break;
    case 016u:   /* RELES */
        if (!cpu->started) {
            mon_request_halt(ctx, "N500M (60B) function 16B as the first ND-500 use since the start: not measured");
            return MON_ERROR;
        }
        if (cpu->reserved) cpu->released = true;
        cpu->reserved = false;
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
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
            a->ValueA = a->ValueD = 02324u;
        } else if (cpu->released && !cpu->reserved) {
            a->ValueA = a->ValueD = 02007u;   /* after a 15B and a 16B (MRVB run 1) */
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
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;   /* MRVI: skip, A D 0 */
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
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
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
        a->ValueA = 0u; a->ValueD = 0u; a->Skip = 1u;
        break;
    }
    /* ND-500-MON-J's calls for ND TEST-REAL, ND BM-FILERE-B02 and ND NC-A06 on lane 2 (lane B 2026-12-22, the
     * debugger at its MON 60 146256B and both returns, guest trace in WSL ~/laneB-keep/nd60dbg3): A as below, D T X
     * back as loaded every time, no parameter area written. The SINTRAN side only hands these to the ND-500 monitor
     * (5P-P2-MON60.NPL: 55B ISPLACE clears 55REP in the message, 130B ISFSYDOM copies the name, 142B 5NOPAR). */
    case 0130u:   /* PLADOM, start standard domain: P+1 with A 002113B for all three names */
        /* sintranx defines no standard domain (127B DEFDOM stops by name), so no name is one. What 002113B
         * means, and the answer for a name that IS a standard domain, are NOT VALIDATED. */
        a->ValueA = 02113u; a->ValueD = a->Area1.c ? a->Area1.c->d : 0u; a->Skip = 0u;
        break;
    case 0142u:   /* DEFINF: the skip return, A 0 (TEST-REAL, BM-FILERE-B02, NC-A06 after its RUNN too) */
    case 055u:    /* SPLAC, start place: the skip return, A 0 (BM-FILERE-B02, NC-A06) */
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
