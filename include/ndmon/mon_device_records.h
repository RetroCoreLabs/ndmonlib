/*
 * mon_device_records.h - the logical-device database: one datafield record per terminal.
 *
 * SINTRAN III keeps one datafield per logical device, filled at start-up from the generated values
 * (NDInsight SINTRAN/NPL-SOURCE/NPL/PH-P2-OPPSTART.NPL lines 2660-2830, "INITIALIZE INPUT DF OUTSIDE
 * RESIDENT": ZCTTYP=:X.CTTYP, ZDFLAG=:X.DFLAG, ZCESCP=:X.CESCP, HDEV=:X.HDEV, A=:X.TINFO). Offsets of the
 * input datafield words in SINTRAN III VSX/500 L (NDInsight SINTRAN/NPL-SOURCE/SYMBOLS/L07/
 * SYMBOL-1-LIST.SYMB.TXT): CTTYP 177761B (-17B), CESCP 177762B, DFLAG 177766B (-12B), BRECH 177756B
 * (-22B), TINFO 177733B, HDEV 177775B, FLAGB 42B.
 *
 * Kept here: CTTYP (the terminal type: 16B, 17B, 336B function 101B, SET-TERMINAL-TYPE) and the terminal
 * mode bits (52B, 306B, TERMINAL-MODE). Both belong to the terminal, not to who is logged in there:
 * - a type set while logged in on terminal 39 stayed over LOGOUT and the next log-in (nd-lang
 *   docs/measurements/terminal-type-over-login-2026-12-12.md, commands TTL);
 * - the mode stays too, but a log-in clears bit 2 (stop on a full page): 17B before the log-out gave 13B
 *   after the next log-in, 10B gave 10B (nd-lang docs/measurements/terminal-mode-over-login-2026-12-12.md,
 *   commands TML, probe GTMOB).
 * A type SYSTEM sets on a terminal nobody is on stays over the connect, ESCAPE and the log-in, for SYSTEM and
 * an ordinary user (nd-lang terminal-type-over-login-2026-12-12.md, commands TTF1, TTF2, probe GTPD).
 * SET-TERMINAL-TYPE and CHANGE-DATAFIELD write CTTYP of the datafield in memory only; the image and the
 * save-area stay 0 (nd-lang change-datafield-terminal-lane2-2026-12-12.md). The record is that memory copy.
 * DFLAG and BRECH are kept here too: they are words of the terminal's input datafield (offsets above), so
 * a program on another terminal that reads or changes them (DISABLE-ESCAPE-FUNCTION n by SYSTEM, 71B/72B,
 * 323B, the driver's break and echo bits) works on the same word as the terminal's own session. A log-out
 * clears DFLAG bit 5IESC (CPRLOGOUT, NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-1.NPL 072177B: "DFLAG ...
 * A BZERO 5IESC"). Start value 0 for both, as the session copy had before. Not modelled: lane 2 read DFLAG
 * 1 in memory for terminal 39 with nobody on it and 0 for terminal 1 with SYSTEM on it, 1 in the image
 * for both (nd-lang change-datafield-terminal-lane2-2026-12-12.md section 2); who clears bit 0 is not
 * carved (BUGS M125). TINFO, CESCP and the other driver words are still in each session's TerminalState.
 *
 * Start values: the host's data file DEVICES.JSON in the SINTRAN root, read the first time a record of
 * that root is looked up:
 *     { "terminal_type": 93,                                       every terminal of the list
 *       "devices": [ { "device": 39, "terminal_type": 0 } ] }       one logical device (decimal number)
 * No file, or no value for a device: type 0, as a terminal nobody set reads on SINTRAN III (BUGS M24).
 * The owner's choice for sintranx is 93 for every terminal (2026-12-12); that is the host's file, not a
 * value built in here. Mode start value: 10B, what terminals 1 and 39 gave after the boot before anybody
 * set a mode (nd-lang docs/measurements/get-terminal-mode-other-terminal-2026-12-12.md run 1).
 */
#ifndef NDMON_MON_DEVICE_RECORDS_H
#define NDMON_MON_DEVICE_RECORDS_H

#include <stdbool.h>
#include <stdint.h>

#include "mon_terminal_state.h"   /* MON_UE_DATA_WORDS */

#define MON_DEVICES_FILE "DEVICES.JSON"

/* The 52B mode a terminal has after the boot (above) */
#define MON_DEVICE_MODE_START 010

/* The 52B bit a log-in clears (TML above): stop on a full page */
#define MON_DEVICE_MODE_LOGIN_CLEARS 04

typedef struct MonDeviceRecord {
    uint16_t lu;        /* the logical device number */
    int32_t  cttyp;     /* CTTYP (-17B): the terminal type, 0 = not set; kept as the 16-bit word was given,
                           sign included, as 16B and GET-TERMINAL-TYPE gave it back (-1 for 177777B) */
    int32_t  mode;      /* the 52B mode bits: 1 capitals, 2 delay after CR, 4 stop on a full page, 10B
                           logout on missing carrier */
    uint16_t dflag;     /* DFLAG (-12B): bit 13 5IESC (ESCAPE off), and the driver bits TERM_DFLAG_* of
                           mon_terminal_state.h */
    uint16_t brech;     /* BRECH (-22B, BRECHOFL): the driver bits TERM_BRECH_* of mon_terminal_state.h */
    /* The UE area of the terminal while nobody is logged in on it (word 12B of the datafield; MON 321B with T
       the terminal, UEADM 065575B): 30B words, 0 at start (nd-lang probes MOZY, R21A on lane 2) */
    uint16_t ue_data[MON_UE_DATA_WORDS];
    bool     ue_last_error_read;  /* 321B function 7 with T the terminal has given its first answer */
} MonDeviceRecord;

/* DFLAG bit 5IESC: ESCAPE is off (L07 SYMBOL-1-LIST.SYMB.TXT line 725, 5IESC=000015, bit 13) */
#define MON_DFLAG_5IESC (1u << 015)

/* DFLAG bit 5ECHO: the driver has echo control (5ECHO=000000 in the J and K03 SYMBOL-1-LIST / FILSYS-SYMBOLS
 * and the N500 symbol tables). TTGET sets it when a read finds nothing waiting (13-MRES-SINI 110616B;
 * MP-P2-N500 141402B); the driver clears it at a break and when the output buffer is locked (MP-P2-TERM-DRIV
 * 055214B, 062013B, 065166B). A free terminal holds the start value of the disk image, 1 (lane 2: nd-lang
 * change-datafield-terminal-lane2-2026-12-12.md section 2). */
#define MON_DFLAG_5ECHO (1u << 0)

/* The record of a terminal of the list by its logical device number; NULL for any other number. Reads
 * DEVICES.JSON of the present SINTRAN root the first time. */
MonDeviceRecord* mon_device_record(uint32_t lu);

/* Forgets the records, so the next lookup reads the start values again (a new SINTRAN root, a new
 * terminal list, a test). */
void mon_device_records_reset(void);

#endif
