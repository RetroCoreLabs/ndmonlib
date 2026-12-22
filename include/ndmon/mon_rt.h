/*
 * mon_rt.h - the segments the RT LOADER builds and the RT descriptions of RT programs, kept in
 * MonSystem (MonSystem.rt).
 *
 * What the records hold comes from the RT LOADER commands and the LIST-RT-DESCRIPTION screen as
 * measured on lane 2 (SINTRAN III VSX/500 L on nd100x, nd-lang
 * docs/measurements/rt-loading-lane2-2026-12-05.md) and from the manual SINTRAN III Real Time
 * Loader ND-60.051.8 (NDInsight Reference-Manuals):
 *   - NEW-SEGMENT (<segment>) (<ring>) (<segment type>) (<protection bits>) (<WP/NP>) (manual
 *     line 1487); NEW-SEGMENT 2529,2,,, gave "NEW SEGMENT NO:   132" on lane 2 (run 1), the
 *     lowest free number from 132B on, as LOAD-REENTRANT-SEGMENT takes (mon_segments.h), so the
 *     loader's segments and the named segments share one set of numbers here;
 *   - LOAD <file>,<segment> puts a BRF on a segment; the BRF files loaded are kept in order
 *     (CHATSV, CHATLIB, XMP-100-1-B02, MON-CALL-1B-A00, PLANC-1BANK-I01 on segment 134B, run 3);
 *   - RELEASE-SEGMENT of a number no segment has: SEGMENT NOT USED (run 1);
 *   - CHANGE-RT-DESCRIPTION asks, in this order: RT-PROGRAM, PRIORITY, SEGMENT ONE, SEGMENT TWO,
 *     START ADDRESS, RING, INITIAL PAGE TABLE, ALTERNATIVE PAGE TABLE (run 1);
 *   - LIST-RT-DESCRIPTION shows an INITIAL line and an ACTUAL line, each with segments 1 and 2,
 *     NPIT, APIT, RING and PRIORITY; START ADDRESS; LAST STARTED; ND-100 CPU TIME USED; the
 *     registers P X T A D L S B; the state (PASSIVE, IN TIME QUEUE) (runs 1 and 3). A PASSIVE
 *     program never started showed ACTUAL 0B 0B 0B 0B 0 and its priority (run 1);
 *   - DECLARE-PROGRAM <rt program> (<rt description address>) allocates an RT description (manual
 *     line 607); a blank address on lane 2 took the next one (run 3);
 *   - WRITE-PROGRAMS listed DEV1A 15123, DEV1B 15151, CHATSER 15177: the RT description
 *     addresses of SINTRAN III's table in its memory, 26B (5RTSI) apart. ndmonlib has no SINTRAN
 *     memory, so its table is its own: the addresses are MON_RT_TABLE_BASE + 26B * place, a
 *     sintranx/ndmonlib choice, NOT the real numbers (plan-xmsg 5b step 1: only the forms are
 *     copied).
 * After a new start of SINTRAN III the RT descriptions and the loader segments are there again (lane 2,
 * runs RTP1 to RTP4, nd-lang docs/measurements/rt-loader-files-2026-12-18.md): ndmonlib keeps them in
 * the root's SINTRANX folder (mon_rt_store_save; Ronny's answer to question 27 of 2026-12-18, option 1).
 * Not measured, so not here: what NEW-SEGMENT does with its
 * first parameter (2529 gave 132B; 132 typed gave no answer line and segment 132B was used).
 *
 * New XMSG-era code: self-contained, uses only mon_system() and the segment numbers of
 * mon_segments.h.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_RT_H
#define NDMON_MON_RT_H

#include <stddef.h>
#include <stdint.h>

#include "mon_rt_brf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Longest RT program name kept: CHATSER is 7. The loader's own limit was not measured. */
#define MON_RT_NAME_MAX 16
#define MON_RT_PROGRAMS_MAX 64
#define MON_RT_SEGMENTS_MAX 32
#define MON_RT_BRF_MAX 16
#define MON_RT_FILE_MAX 64

/* The address of place 0 in ndmonlib's own RT description table (see above: not SINTRAN's). */
#define MON_RT_TABLE_BASE 0100000u
#define MON_RT_DESCRIPTION_WORDS 026u   /* 5RTSI, as MON_RT_WORDS in mon_session.h */

/* The RT LOADER's work kept between starts (question 27, option 1): this file and, for each loader
 * segment's words, files in the folder MON_RT_STORE_DIR, both in the root's SINTRANX folder (mon_rt.c). */
#define MON_RT_STORE_FILE "RT-LOADER.json"
#define MON_RT_STORE_DIR "RT-LOADER"

/* The state LIST-RT-DESCRIPTION shows (lane 2: PASSIVE before RT and after ABORT or the end,
 * IN TIME QUEUE while CHATSER waited). */
typedef enum MonRtState {
    MON_RT_PASSIVE = 0,
    MON_RT_IN_TIME_QUEUE = 1,
} MonRtState;

/* One line of LIST-RT-DESCRIPTION: segments 1 and 2, NPIT, APIT, RING, PRIORITY. */
typedef struct MonRtLine {
    unsigned segment1, segment2;
    unsigned npit, apit, ring;
    unsigned priority;
} MonRtLine;

typedef struct MonRtProgram {
    char name[MON_RT_NAME_MAX + 1];
    unsigned address;          /* in ndmonlib's own table (MON_RT_TABLE_BASE + 26B * place) */
    MonRtLine initial;         /* what CHANGE-RT-DESCRIPTION set */
    MonRtLine actual;          /* what the last start used; zero but priority before any start */
    unsigned start_address;
    MonRtState state;
    int started;               /* 1 once RT has started it (LAST STARTED is shown) */
    uint64_t cpu_units;        /* ND-100 CPU time used, in basic time units */
    uint16_t regs[8];          /* P X T A D L S B as LIST-RT-DESCRIPTION shows them: the register
                                * block RT starts the program with and its end leaves (run RTL6) */
    int running;               /* 1 from RT until the host says it ended (mon_rt_ended) */
    int repeat;                /* REPEAT on LIST-RT-DESCRIPTION: a message reached a port whose
                                * wake-up bit it set while it ran; SINTRAN starts it again after its
                                * end (nd-lang probe MONYJ, xmsg-rt-xfprv-xfwak-2026-12-06.md) */
    int rtwt;                  /* 1 while it waits in MON 135B (WaitForRestart, RTWT on LIST-RT-DESCRIPTION) */
    int rtwt_woken;            /* a letter reached a port it armed with XFGST+XFWAK while it waited in 135B:
                                * the 135B comes back (nd-lang probes XWRT, XWSN on lane 2,
                                * xmsg-200b-plan-2026-12-18.md section 6; mon_rt_restart_waiting) */
    int hold;                  /* 1 while it waits in MON 104B (HOLD): SINTRAN has it in the time queue (LIST-RT-DESCRIPTION
                                * IN TIME QUEUE, TIME LEFT; nd-lang probe RTWT, rt-of-waiting-rt-lane2-2026-12-19.md). ndmonlib
                                * has no time queue yet (nd-lang time-manager-host-time-2026-12-19.md, option B): the wait is the
                                * program thread's own host-time wait, and this flag stands for its place in the queue. */
    int hold_cut;              /* RT of it while it holds: the wait ends at once and its 104B comes back (RTWT: no message,
                                * not started again). SINTRAN takes it out of the time queue (FTIMQ) and RTENT puts it in
                                * the execution queue; here the 104B made again sees this and returns. */
    int rt_off;                /* 1 after RTOFF (MON 137B) until RTON (MON 136B): its start is not allowed
                                * (ND-60.128.5 @RTOFF). LIST-RT-DESCRIPTION shows RTOFF in the seventh column of
                                * the state line (lane 2, COSPO; nd-lang operator-available-schedule-2026-12-09.md) */
    char started_by[32];       /* the user who gave the RT command of the last start ("" before any).
                                * RT is a command of user RT and SYSTEM: user LANE2 got PROTECTED
                                * COMMAND (nd-lang probe MONDB, moncall-220b-access-rt-2026-12-10.md).
                                * 220B DirectOpen reads it (mon_220B_DirectOpen.c). */
    unsigned account_block;    /* START-RT-ACCOUNT: the block of RTPROJ:DATA that holds this program
                                * (1 up), 0 when it is not accounted (STOP-RT-ACCOUNT). S3CP 122146B
                                * stores where the name was found in the description and LIST-RT-ACCOUNT
                                * (122403B) reads that block back (nd-lang rt-accounting-2026-12-12.md) */
    int term_handling;         /* FLRTTERM: termination handling on (1) or off (0), set and cleared by MON 206B
                                * (NPL RP-P2-MONCALLS.NPL EDTRM 102157B-102171B) */
} MonRtProgram;

/* The host that runs RT programs. ndmonlib keeps the descriptions and the loader's segments;
 * running a program's words is the host's work (sintranx plan-xmsg 5b step 5). */
typedef struct MonRtHost {
    /* Starts p: its words are loader segment p->actual.segment1's image, its registers p->regs
     * (P is the start address). 0 when it runs; -1 with why when not (nothing started). */
    int (*start)(void* context, MonRtProgram* p, char* why, size_t why_max);
    /* Ends p (ABORT); it need not have ended on return: the host calls mon_rt_ended when it has. */
    void (*abort)(void* context, MonRtProgram* p);
    /* A message reached a port whose wake-up bit running program p set (XFRRH or XFRCV with XFWAK
     * on an empty port): p->repeat is set; the host starts p again at START ADDRESS after its own
     * end, with its memory as that run left it and the other registers as they were (MONYJ: started
     * again after each MON 0 until ABORT, its letters went on, ACTIVE with REPEAT), and clears
     * p->repeat when it does. On the thread that owns the SINTRAN records. NULL: such a message
     * stops the sender's call by name. */
    void (*woken)(void* context, MonRtProgram* p);
    void* context;
} MonRtHost;

/* A segment the loader is building or has built. */
typedef struct MonRtSegment {
    unsigned number;
    unsigned ring;
    unsigned pages;            /* pages loaded; 0 until a LOAD put words on it */
    char brf[MON_RT_BRF_MAX][MON_RT_FILE_MAX];   /* the BRF files loaded, in order */
    size_t brf_count;
    MonRtImage image;          /* the words LOAD put on it (mon_rt_brf.h) */
    char name[MON_RT_NAME_MAX + 1];   /* NEW-SEGMENT 2529 or COSPOOL: the text that stands for it (run RTL3,
                                       * COS-COSP-VSX-E02); "": none */
    int demand;                /* NEW-SEGMENT with segment type DM (WRITE-SEGMENTS: DEMAND) */
    int background;            /* made by NEW-BACKGROUND-SEGMENT: its addresses may overlap RTCOMMON
                                * (ND-60.051.8 NEW-BACKGROUND-SEGMENT); ndmonlib has no RTCOMMON yet */
    unsigned pit;              /* the page table it uses: the loader's SET-PAGE-TABLE when it was made, 1 or 2.
                                * Lane 2 (nd-lang test-content-lane2-2026-12-17.md section 4): after
                                * SET-PAGE-TABLE 2, WRITE-SEGMENT showed PIT 2 and LIST-SEGMENT FIRST PAGE 200B
                                * (100B with page table 1); READ-PROGFILE leaves PIT 1 after SET-PAGE-TABLE 2,
                                * its page table field given as 2 or empty (QQA1 to QQA3, the same document, section
                                * 6); 0 for a segment not made by the loader */
    MonRtImage upper;          /* the words from 200000B up: READ-PROGFILE's second bank (see mon_rt_loader.c) */
    int read_fetch_only;       /* protection bits RF: no write permit (WRITE-SEGMENT SEG. PROT RF, not RFW;
                                * LIST-SEGMENT RPM FPM without WPM; lane 2, the same section) */
    /* WRITE-SEGMENT's MASS ADDR.: the segment's first page in the segment file, given at the END-LOAD that closed
     * the load operation it got its words in. On SINTRAN III the page in SEGFIL0 (lane 2: TCPPS 17763B, the next
     * segment 17763B plus TCPPS's 45B pages); here sintranx's own count of segment-file pages (Ronny, 2026-12-18,
     * question 11 of nd-lang test-system-layout-2026-12-13.md), from 0, kept in MonRtTable.mass_next. */
    unsigned mass;
    int mass_set;              /* 1: mass is given */
    uint64_t stored_sum[2];    /* the sums of image and upper as last written to the root (mon_rt_store_save),
                                * so that words that did not change are not written again; 0: not written */
} MonRtSegment;

typedef struct MonRtTable {
    MonRtProgram programs[MON_RT_PROGRAMS_MAX];
    unsigned char used[MON_RT_PROGRAMS_MAX];   /* 1: the place holds a program */
    MonRtSegment segments[MON_RT_SEGMENTS_MAX];
    size_t segment_count;
    MonRtHost host;            /* kept by mon_rt_forget */
    unsigned mass_next;        /* the next free page of sintranx's own segment-file count (MonRtSegment.mass) */
    char store_root[512];      /* the root whose MON_RT_STORE_FILE was read since the last start (512 as
                                * MON_ROOT_PATH_MAX); "": not read yet */
} MonRtTable;

/* ---- RT descriptions ---- */

/* Allocates an RT description for `name` (DECLARE-PROGRAM with a blank address, or the program
 * record of a LOAD): the lowest free place. Initial and actual lines zero, PASSIVE. 0 and the
 * program in *out; -1 with why when the name is too long, already there or the table full. */
int mon_rt_declare(const char* name, MonRtProgram** out, char* why, size_t why_max);

/* The RT program called `name` (exact match); NULL when there is none. */
MonRtProgram* mon_rt_find(const char* name);

/* The RT program whose RT description address is `address` (MonRtProgram.address); NULL when
 * none. 0 is not looked up (the calls take 0 as "the calling program"). */
MonRtProgram* mon_rt_by_address(unsigned address);

/* The program at `index` counting only used places, in place order; NULL past the end. */
MonRtProgram* mon_rt_at(size_t index);

/* Frees the RT description of `name`; 0, or -1 when there is none. */
int mon_rt_free(const char* name);

/* ---- loader segments ---- */

/* A new segment of ring `ring`. number 0: the lowest number free in both this table and the
 * named segments (mon_segments.h) from their first free number on; else that number, which must
 * be free. 0 and the number in *number; -1 with why. */
int mon_rt_segment_new(unsigned number, unsigned ring, unsigned* out_number, char* why, size_t why_max);

/* The loader segment with that number; NULL when none. */
MonRtSegment* mon_rt_segment(unsigned number);

/* The loader segment with that name (compared as kept, in capitals); NULL when none. */
MonRtSegment* mon_rt_segment_named(const char* name);

/* Adds a BRF file name to segment `number`'s list. 0, or -1 with why. */
int mon_rt_segment_add_brf(unsigned number, const char* file, char* why, size_t why_max);

/* RELEASE-SEGMENT: 0 when freed, -1 when no loader segment has that number (SEGMENT NOT USED). */
int mon_rt_segment_release(unsigned number);
/* The first page of the lowest run of `pages` free pages in the segment file, first-fit from page 0 as RT-LOADER
 * gives them (lane 2, lane B 2026-12-22, DUMP-SEGFILE-BITMAP). A page is in use while a segment with mass_set
 * covers it; a segment let go (CLEAR-SEGMENT) frees its pages. sintranx's own count from 0 (mon_rt_loader.c). */
unsigned mon_rt_segfile_first_fit(unsigned pages);

/* Forgets every RT description and loader segment (a new start). The next use of the table reads
 * what the root keeps (MON_RT_STORE_FILE) again, as SINTRAN III finds the loader's work on its pack
 * after a new start (lane 2, nd-lang docs/measurements/rt-loader-files-2026-12-18.md). */
void mon_rt_forget(void);

/* Writes the RT LOADER's work to the root's SINTRANX folder: MON_RT_STORE_FILE with the RT
 * descriptions and the loader segments, and in MON_RT_STORE_DIR the words of each segment whose
 * words changed since they were last written. What is written is what lane 2 found again after a
 * new start (rt-loader-files-2026-12-18.md): each program's name, address, INITIAL line and start
 * address, and each segment whole. The run state (ACTUAL line, started, CPU time, registers, REPEAT,
 * RTOFF, the starting user, the account block, termination handling) is not written: lane 2 showed
 * ACTUAL 0B, CPU time 0 and registers 0 after the new start; for RTOFF, the account block and
 * termination handling it was not measured. 0 when written or when no SINTRAN root is set; -1 with
 * why when a file could not be written. */
int mon_rt_store_save(char* why, size_t why_max);

/* ---- running RT programs (the host) ---- */

/* Sets the host that runs RT programs; NULL: none (RT of a loaded program then stops by name). */
void mon_rt_set_host(const MonRtHost* host);

/* An XMSG message is about to be queued on a port whose wake-up bit task `address` (an RT
 * description address, MON_RT_TABLE_BASE and up) set. 0: the program runs, p->repeat is set and
 * the host told (MonRtHost.woken); -1: not built - no RT program there, it is not running (not
 * measured), or the host takes no wake-up. On the thread that owns the SINTRAN records. */
int mon_rt_woken(unsigned address);

/* An XMSG letter is about to be queued on a port that RT program `address` armed with XFGST+XFWAK while
 * it waits in MON 135B: its 135B comes back after it (rtwt_woken set; the queued letter moves the
 * XMSG counter its wait looks at). nd-lang probes XWRT and XWSN on lane 2. 0 when so; -1 when no
 * such program waits in 135B (not measured). On the thread that owns the SINTRAN records. */
int mon_rt_restart_waiting(unsigned address);

/* The end of one run of p, also one after which it starts again (REPEAT): its XMSG ports are
 * closed and its messages freed (nd-lang probe MONYN on lane 2: its second start's XFSND from the
 * port the first start opened gave XEIPN). mon_rt_ended calls it. On the thread that owns the
 * SINTRAN records. */
void mon_rt_run_ended(MonRtProgram* p);

/* The host says p has ended (its own end, a fault, ABORT): regs (P X T A D L S B) as it left them
 * become its register block, the next RT starts from them with P = start address (run RTL6), and
 * it is PASSIVE. On the thread that owns the SINTRAN records. */
void mon_rt_ended(MonRtProgram* p, const uint16_t regs[8]);

/* Ends the HOLD (104B) of the running RT program at address: 0 when it was in HOLD (its 104B comes back when the
 * wait looks again: hold_cut set, mon_wait_wake), -1 when there is no such program or it is not in HOLD. Used by RT
 * of it and by a letter by name to a port it armed with XFRCV + XFWAK (nd-lang probes RTWT and XWHO on lane 2). */
int mon_rt_cut_hold(unsigned address);

#ifdef __cplusplus
}
#endif

#endif
