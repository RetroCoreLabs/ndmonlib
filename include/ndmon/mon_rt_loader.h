/*
 * mon_rt_loader.h - the RT LOADER dialogue (prompt '*'), started by the RT-LOADER command at the
 * @ prompt. Its records are mon_rt.h's.
 *
 * Measured on lane 2 (SINTRAN III VSX/500 L on nd100x, logged in as SYSTEM on the console):
 * nd-lang docs/measurements/rt-loading-lane2-2026-12-05.md (runs 1 to 3) and
 * docs/measurements/rt-loader-dialogue-2026-12-06.md (run 4, the raw console bytes). Every text
 * below is byte for byte from run 4 unless said otherwise. A form not measured stops by name
 * (MON_RT_LOADER_STOP with why), nothing done.
 *
 *   start          CR LF CR LF "REAL TIME LOADER,  SINTRAN III VSX - L" CR LF CR LF "*"
 *   after a line   the answer, then "*" (no line end before the next echo)
 *   NO SUCH COMMAND  a word that is no loader command: "NO SUCH COMMAND" CR LF, no empty line
 *                  before (LIST-RT-DESCRIPTION, XYZ-NOCOMMAND)
 *   NEW-SEGMENT n,ring,,,   n all octal digits: that segment, nothing printed (132, 150; 134
 *                  shown as 134B by LIST-RT-DESCRIPTION, run 3); n with an 8 or 9 in it: the
 *                  lowest free number and "NEW SEGMENT NO:   132" CR LF (2529, run 1 and run 4;
 *                  that an 8 or 9 is what makes it so is read from those cases, BUGS.md M72);
 *                  a third NEW-SEGMENT with no number in one load operation:
 *                  CR LF "THIS COMMAND IS NOT ALLOWED NOW" CR LF
 *   DECLARE-PROGRAM name     asks "RT-DESCRIPTION ADDRESS: "; an empty answer takes the next
 *                  free RT description, nothing printed. "name," the same with no question.
 *   RELEASE-SEGMENT n  of a number with no loader segment: CR LF "SEGMENT NOT USED" CR LF
 *   END-LOAD       for each segment of the load operation nothing was loaded on:
 *                  CR LF "WARNING;  ALLOCATING AN EMPTY SEGMENT!" CR LF; the load operation ends
 *   CHANGE-RT-DESCRIPTION    asks RT-PROGRAM, PRIORITY, SEGMENT ONE, SEGMENT TWO, START
 *                  ADDRESS, RING, INITIAL PAGE TABLE, ALTERNATIVE PAGE TABLE ("RT-PROGRAM: ",
 *                  ...), each with ": "; a SEGMENT ONE nothing was loaded on:
 *                  CR LF "PARAMETER NO.  3 IS ILLEGAL" CR LF (150, before and after END-LOAD)
 *   WRITE-PROGRAMS asks "OUTPUT FILE: "; TERMINAL: CR LF, then one line a program
 *                  " %-8s %5o %5o %5o" CR LF (name, RT description address, segment one,
 *                  segment two), " %-8s %5o ??????" for one with no segment, then CR LF.
 *                  SINTRAN III listed its own RT programs too (DUMMY, XROUT, BAK01, ...);
 *                  ndmonlib has none of them, so only the programs of mon_rt.h are listed, in
 *                  place order (SINTRAN III's order not known: RTXB came before RTXA)
 *   EXIT-LOADER    CR LF, back at the @ prompt
 *
 * From run RTL2 (nd-lang docs/measurements/rt-brf-load-lane2-2026-12-06.md, raw bytes):
 *   LOAD file,seg,  the BRF file (default type :BRF) onto a segment of the load operation
 *                  (mon_rt_brf.h); nothing printed, or for a MAIN that makes a new RT program
 *                  CR LF "NO PRIORITY IN:  CHATSER" CR LF; the RT program's start address is the
 *                  MAIN's address (START ADDRESS 41102B for CHATSER)
 *   WRITE-LOAD-ADDRESS seg   CR LF "L.ADR:%7o  U.ADR:%7o  C.LADR:%7o" CR LF while the segment is
 *                  being built (0 0 0 before a LOAD); after END-LOAD CR LF "ILLEGAL SEGMENT
 *                  NUMBER" CR LF
 *   WRITE-REFERENCES asks "OUTPUT FILE: "; TERMINAL with nothing undefined: CR LF CR LF
 *   END-LOAD       after LOADs with nothing undefined: nothing printed
 * The LOAD cases RTL2 did not reach stop by name (BUGS.md M73).
 */
#ifndef NDMON_MON_RT_LOADER_H
#define NDMON_MON_RT_LOADER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MonRtLoaderNext {
    MON_RT_LOADER_MORE = 0,   /* the answer and the next prompt are written: read the next line */
    MON_RT_LOADER_EXIT = 1,   /* EXIT-LOADER: back at the @ prompt                              */
    MON_RT_LOADER_STOP = 2,   /* a form not measured: why says which; the loader has ended       */
} MonRtLoaderNext;

/* Starts the loader in the session being served and writes its start text and first prompt to the
 * installed console. 0; -1 with why (no memory). */
int mon_rt_loader_begin(char* why, size_t why_max);

/* True while the loader runs in the session being served. */
int mon_rt_loader_running(void);

/* One line typed at the loader's prompt or at one of its questions (the echo is the host's). */
MonRtLoaderNext mon_rt_loader_line(const char* line, char* why, size_t why_max);

/* The session is gone: its loader state is freed. */
struct MonSession;
void mon_rt_loader_session_gone(struct MonSession* s);

#ifdef __cplusplus
}
#endif

#endif
