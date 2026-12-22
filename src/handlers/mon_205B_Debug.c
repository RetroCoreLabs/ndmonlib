/*
 * MON 205B (133 decimal): Debug (DEBUG), the symbolic debugger's call
 *
 * Not in the manual. Worker DEBUG 105075B in 025-S3IRPIT (NDInsight L07 carve
 * tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/205B-Debug/README.md); the NPL
 * source has the same routine (NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-MONCALLS.NPL, "SYMBOLIC
 * DEBUGGER", DEBUGGER:, function 0 = GETDSEG).
 *
 * The function code is the caller's T (105100B LDA ,B 11 = ZTREG; lane 2 round 28: DEBUGGER sets
 * only A and its T was 0). Above 17B: 105101B-105103B go to the exit 106407B, back at P+1 with
 * nothing changed (nd-lang probe MONHC: T 374B, A D T X as loaded).
 *
 * Function 0, body 106151B, step by step (carve README "Function 0 body", NPL GETDSEG):
 *  1-2 the slot of RTREF in DBGPR (114064B, 1..MXSDB), else a free slot; table full: the exit.
 *      Here: MonSystem.debug_programs, slots 1 and 2 (measured on two terminals; MXSDB not read, a third stops by name).
 *  3-4 T := SGNUM + slot (1062B + slot); CALL M1MEXY 4735B: T goes into word 14B of the running
 *      program's RT description (ACT1SEG), the old word comes back (4740B-4743B), and the level-2
 *      segment administration is started to bring the page tables up to date (IRW 20 DP; NPL
 *      "FORCE SEGADM TO UPDATE BITMAP").
 *  5   OLDSEG(slot) := the old segment, DBRSEGM(slot) := 0.
 *  6-7 the segment table entry's word 3 and RT word 21B (RSEGM) into the debugger's tables.
 *  8   MIN ,B 7: the saved P raised by one, the return at P+2 (measured: no other saved register
 *      changed).
 *
 * What the program sees (lane 2, nd-lang docs/measurements/round28-lane2-2026-12-13.md section 1,
 * moncall-331b-205b-nd100-2026-12-10.md section 2, error-device-report-faults-lane2-2026-12-11.md
 * section 3): its old first segment is no longer active, so the fetch at P+2 finds no page there
 * (the instruction page table gave no word for 0-37B) and SINTRAN III ends it with
 * "ERROR 14 AT <P+2>; OUTSIDE SEGMENT BOUNDS", "PAGE NO.: 100" (page table 1, page 0). Here the work
 * part does steps 1-8 on the session records and takes the old segment's pages out of page table 1;
 * the host's run library then meets the page fault and asks mon_nd100_page_fault (below), which
 * finds the page in no active segment. The steps 6-7 tables are not kept: nothing reads them here.
 *
 * Stops by name (ndmonlib docs/BUGS.md M113): functions 1-17B; an RT program; a third debugger
 * slot; a host without ND-100 page-table hooks; after function 0, a fault on any page but page 0 of
 * page table 1 at an instruction fetch (whether segment 1063B covers it was not read).
 * No ND-500 entry: no ND-500 form is known.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_session.h"
#include "mon_calling_gen.h"
#include "mon_terminal_state.h" /* mon_error_report_set */
#include "ndmon/mon_clock.h"    /* mon_clock_now, mon_date_host_to_sintran */
#include "mon_batch.h"          /* mon_error_device_get */

#include <stdio.h>
#include <string.h>
#include <time.h>

/* SGNUM, the first debugger data segment less one: the word in 106244B (L07), "SGNUM" + X in NPL */
#define MON_205B_SGNUM 01062u

MonResult mon_work_205B_Debug(MonContext* ctx, MonArgs_205B* a) {
    const uint32_t function = a->Function & 0177777u;
    if (function > 017u) {
        /* 105101B-105103B: SAT 17; SKP IF DT MGRE SA; JMP I -> 106407B (MONHC: P+1, as loaded) */
        mon_log(MON_LOG_INFO, "MON 205B: function %oB above 17B: back at P+1, nothing changed", (unsigned)function);
        return MON_ERROR;
    }
    if (function != 0u) {
        char why[120];
        snprintf(why, sizeof why, "Debug (205B) function %oB from an ND-100 program: not measured", (unsigned)function);
        mon_request_halt(ctx, why); /* BUGS.md M113 */
        return MON_ERROR;
    }
    MonSession* s = mon_session();
    if (s == NULL || s->rt_program != NULL) {
        mon_request_halt(ctx, "Debug (205B) function 0 from an RT program: not measured"); /* BUGS.md M113 */
        return MON_ERROR;
    }
    if (ctx->nd100_pit_read == NULL || ctx->nd100_pit_write == NULL) {
        mon_request_halt(ctx, "Debug (205B) function 0: this host has no ND-100 page tables for monitor calls");
        return MON_ERROR;
    }
    /* steps 1-2 (NPL GETDSEG): the slot of RTREF in 1..MXSDB-1, else the first free one; slot 0 is the
     * RT debugger's. A slot is freed only by RELDSEG (function 5), never when the program ends. Kept
     * here: slots 1 and 2, the two measured (two terminals on lane 2, nd-lang LB7S); a third terminal
     * stops by name, as the word MXSDB (5114B) was not read. */
    const MonRtDescription* rtref = mon_session_rt(s);
    if (rtref == NULL) {
        mon_request_halt(ctx, "Debug (205B) function 0 from a session with no RT description: not measured");
        return MON_ERROR;
    }
    MonSystem* sys = mon_system();
    const unsigned kept = (unsigned)(sizeof sys->debug_programs / sizeof sys->debug_programs[0]);
    unsigned slot = 0u;
    for (unsigned k = 0; k < kept && slot == 0u; k++) {
        if (sys->debug_programs[k] == rtref) slot = k + 1u;
    }
    for (unsigned k = 0; k < kept && slot == 0u; k++) {
        if (sys->debug_programs[k] == NULL) {
            sys->debug_programs[k] = rtref;
            slot = k + 1u;
        }
    }
    if (slot == 0u) {
        mon_request_halt(ctx, "Debug (205B) function 0: a third debugger slot (two measured, MXSDB not read)"); /* BUGS.md M113 */
        return MON_ERROR;
    }
    /* steps 3-5: ACT1SEG := SGNUM + slot through M1MEXY, the old one to OLDSEG; the segment
     * administration takes the old first segment's pages out of the page table */
    MonProgram* p = mon_program();
    uint64_t pages = 0u;
    for (unsigned page = 0; page < 64u; page++) {
        const uint16_t protect = (uint16_t)(ctx->nd100_pit_read(ctx->cpu, 1u, page) >> 16);
        if ((protect & 0160000u) != 0u) { /* WPM, RPM or FPM: a page the program has */
            pages |= (uint64_t)1u << page;
            ctx->nd100_pit_write(ctx->cpu, 1u, page, 0u, 0u);
        }
    }
    p->debug_act1seg = (uint16_t)(MON_205B_SGNUM + slot);
    p->debug_old_pt1_pages = pages;
    mon_log(MON_LOG_INFO, "MON 205B: function 0, slot %u: first active segment %oB, the old segment's pages of "
            "page table 1 taken out (%llx); back at P+2", slot, (unsigned)p->debug_act1seg,
            (unsigned long long)pages);
    /* step 8: MIN ,B 7, the return at P+2 */
    return MON_SUCCESS;
}

int mon_nd100_page_fault(MonContext* ctx, uint16_t pgs, uint16_t at, char* text, size_t text_max, char* why,
                         size_t why_max) {
    text[0] = '\0';
    why[0] = '\0';
    MonSession* before = mon_session_serve(ctx->session);
    const MonProgram* p = mon_program();
    int r = 0;
    if (p->debug_act1seg != 0u) {
        const unsigned pvpage = pgs & 01777u; /* page table << 6 | page, as PAGE NO. prints it */
        const bool fetch = (pgs & 0100000u) != 0u;
        if (fetch && pvpage == 0100u && (p->debug_old_pt1_pages & 1u) != 0u) {
            /* page 0 of page table 1: in the old first segment only, which 205B made inactive
             * (lane 2: DEBUGGER AT 7, MONHB AT 55, MONHD AT 54, ERDB AT 12, all PAGE NO. 100) */
            /* The error device's block that follows (nd-lang docs/measurements/
             * error-device-report-faults-lane2-2026-12-11.md section 3, ERDB; DEBUGGER-F01:BPUN the same on lane 2,
             * M2DBU 2026-12-22): CR LF, "ERROR   * 15B:16B * <date> * BAKnn.<address>B", then "SINTRAN III Runtime
             * System", "Outside segment bounds" and "Page number...........<page>B", indented 10, for the host to
             * print after its @ (mon_error_report_take), as for 65B. Measured for BAK01 on terminal 1 with error device 1;
             * BAKnn is the terminal's background program as 65B and 105B showed from terminal 39 (BAK02, to the
             * console). An RT program, no background program and another error device stop by name. */
            const MonSession *s = mon_session();
            uint16_t dev = 1u;
            struct tm d;
            if (mon_error_device_get(&dev) && dev != 1u)
            {
                snprintf(
                    why, why_max,
                    "ERROR 14 after Debug (205B): the report on error device %oB is not measured",
                    (unsigned)dev);
                r = -1;
            }
            else if (s->rt_program != NULL || s->background_no == 0u)
            {
                snprintf(why, why_max,
                         "ERROR 14 after Debug (205B): the error device's report for an RT program "
                         "or a program with no background program is not measured");
                r = -1;
            }
            else if (mon_date_host_to_sintran(mon_clock_now(), &d) == NULL)
            {
                snprintf(
                    why, why_max,
                    "ERROR 14 after Debug (205B): no time of day for the error device's report");
                r = -1;
            }
            else
            {
                char report[320];
                snprintf(report, sizeof report,
                         "\r\nERROR   * 15B:16B * %04d-%02d-%02d %02d:%02d:%02d * BAK%02u.%oB\r\n"
                         "          SINTRAN III Runtime System\r\n"
                         "          Outside segment bounds\r\n"
                         "          Page number...........%oB\r\n",
                         d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec,
                         (unsigned)s->background_no, (unsigned)at, pvpage);
                mon_error_report_set(report);
                snprintf(text, text_max, "\n  ERROR 14 AT%7o; OUTSIDE SEGMENT BOUNDS\nPAGE NO.:%8o",
                         (unsigned)at, pvpage);
                r = 1;
            }
        } else {
            snprintf(why, why_max, "a %s fault on page %oB after Debug (205B) function 0: whether segment %oB "
                     "covers it was not read", fetch ? "fetch" : "data", pvpage, (unsigned)p->debug_act1seg);
            r = -1; /* BUGS.md M113 */
        }
    }
    (void)mon_session_serve(before);
    return r;
}
