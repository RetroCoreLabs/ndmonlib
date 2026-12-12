/*
 * MON 336B (222 decimal): Terminal / TerminalFunction (IOMTY)
 *
 * I/O multifunction call: changes the attributes of terminal and terminal access
 * device (TAD) input/output. Also configures NET/One interfaces and SCSI disks.
 * The number of parameters varies by function, so they are passed in an array.
 *
 * PARAMETERS - the ND-500 form is FOUR arguments, from the manual's own
 * ASSEMBLY-500 example (ND-860228.2 EN page 503):
 *
 *     CALLG TerminalFunction, 4, Func, Size, ParamArray, Status2
 *     IF K GO Error
 *     W1 =: Status1
 *
 *   [I]  FunctionCode  - see the table below
 *   [I]  ArrayLength   - array size (no. of parameters); must be >= the minimum
 *                        for the function
 *   [IO] ParameterArray- function parameter array (max 760B)
 *   [O]  Status2       - standard error code (appendix A)
 *
 * NOTE: the extracted YAML lists only THREE parameters - it dropped Status2.
 * Status2 is an OUT parameter; failing to write it is the 412B FSCNT / 144B
 * MAGTP defect class, where a call returns success but the caller reads a stale
 * value and fails far away from the real cause.
 *
 * FUNCTION CODES ARE OCTAL. Primary source: ND-860228.2 EN pages 504-505
 * (`NDInsight repository: Reference-Manuals/ND-860228-2-EN SINTRAN III Monitor Calls.md`).
 * The ranges are 0-77, 100-177, 200-277, 300-377; the list runs 7 -> 10, and
 * later entries are written 112B/113B, both confirming octal.
 *
 *    0 Set logical device number to become own terminal
 *    1 Reset to original own terminal
 *    2 Set character conversion mode for device no. 0
 *    3 Get character conversion mode for device no. 0
 *    4 Set echo strategy                 5 Get echo strategy
 *    6 Set break strategy                7 Get break strategy
 *   10 Set communication mode for terminal
 *   11 Get communication mode for terminal
 *   12 Set/reset 8-bit unmodified input and output      <-- IMPLEMENTED
 *   13 List logical device numbers of terminals and TADs in system
 *   14 Display functions                15 Change signals on an RS-232 (V.24) connection
 *   16 Set/reset terminal interface in/from test mode
 *   17 Connect NIU on specified device number (VSX only)
 *   20 Disconnect NIU on specified device number (VSX only)
 *   21 Read/write on a PIO interface     22 Get magic number for a TAD (VSX only)
 *   23 Access the CI window on a NQTS controller (VSX only)
 *   24 Get no-reserve status of a device (VSX only)
 *   25 Set/reset no-reserve status of a device (VSX only)
 *  100 Return function parameters set by functions 101-177
 *  101 Set terminal type                102 Set escape or local character
 *  103 Xon/Xoff protocol, input control 104 Xon/Xoff protocol, output control
 *  105 Set Xon/Xoff only or dual        106 Set character length
 *  107 Set baud rate for terminal       110 Set number of stop bits
 *  111 Set terminal to printer / reset  112 Set half or full duplex on terminal
 *  113 Set/reset variable speed         114 Set/reset terminal connected to printer
 *  200-203 NOTS configuration (VSX only)
 *  300-303 SCSI device definition (VSX only)
 *
 * Manual notes (page 505): device number 1 is the console terminal; for a
 * background program logical device number 0 means own terminal.
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_terminal_state.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include "mon_log.h"

/* Function codes, written as the raw values the caller passes.
 * The manual numbers them in OCTAL, so 012B == 10 decimal. */
#define IOMTY_FUNC_SET_8BIT_UNMODIFIED  012   /* 12B - set/reset 8-bit unmodified I/O */

/* Read a big-endian 32-bit word from guest memory. */
static uint32_t iomty_read_word(MonContext* ctx, uint32_t addr) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v = (v << 8) | ctx->read_byte(ctx->cpu, addr + i);
    return v;
}

/* Write a big-endian 32-bit word to guest memory. */
static void iomty_write_word(MonContext* ctx, uint32_t addr, uint32_t value) {
    for (int i = 0; i < 4; i++)
        ctx->write_byte(ctx->cpu, addr + i, (uint8_t)((value >> (24 - 8 * i)) & 0xFF));
}

/*
 * Function 12B - Set/reset 8-bit unmodified input/output.
 * "Unmodified means no parity on the most significant bit in byte."
 *
 *   Word 1 = logical device number
 *   Word 2 = 8-bit status: 0 = set 8-bit unmodified I/O
 *                          1 = reset to 7-bit I/O, parity on most significant bit
 *
 * Minimum function parameter array size is 2 (manual page 506 rules table).
 *
 * The ND linker issues exactly this at startup: Func=12B, Size=2,
 * ParamArray=[1, 0] - i.e. "set 8-bit unmodified on the console terminal".
 */
static MonResult iomty_set_8bit(MonContext* ctx, uint32_t array_addr, uint32_t array_len) {
    if (array_len < 2) {
        mon_log(MON_LOG_WARN, "MON 336B IOMTY: function 12B needs array size >= 2, got %u", array_len);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }

    uint32_t device_no  = iomty_read_word(ctx, array_addr);
    uint32_t bit_status = iomty_read_word(ctx, array_addr + 4);

    /* SINTRAN III VSX/500 L refused [1, 0] on the console of lane 2 with 356B NOT 8 BITS
     * CHARACTER LENGTH and left the terminal as it was: 301B written with 2B came out as 101B
     * before and after the call (nd-lang probe G336P, docs/measurements/
     * moncall-144b-write-2026-12-02.md). That line has 7-bit characters (TINFO 58BIT clear,
     * mon_terminal_state.h; nothing in ndmonlib sets it).
     * The device word and the status word choose nothing there: [47B, 0], [47B, 1], [1, 0],
     * [0, 0], [44B, 0] and [1, 1] all gave 356B, the array and D T X kept, from a program on
     * terminal 1 and from one on terminal 39 (47B), so for the program's own terminal also when
     * that is not the console (nd-lang probe MONIG, commands MNG2,
     * docs/measurements/terminal-8bit-other-terminal-2026-12-12.md; an ND-100 program, the same
     * IOMTY worker; earlier MONIF: [0, 2], [7, 0]). So the answer is taken from the program's own
     * line (device 1 here), as the ND-100 form below. LINKER-B01 in a sintranx desktop window
     * passes [44B, 0] (BUGS M127). A line with 8-bit characters was not measured and stops. */
    TerminalState* term = mon_terminal_state_get(1u);
    if (term == NULL) {
        mon_request_halt(ctx, "TerminalFunction (336B): function 12B with no terminal record for the "
                              "program's own terminal");
        return MON_ERROR;
    }
    if ((term->tinfo & TERM_TINFO_8BIT) == 0u) {
        mon_log(MON_LOG_DEBUG, "MON 336B IOMTY: function 12B [%o, %o]: own line 7-bit, 356B",
                device_no, bit_status);
        mon_set_error(ctx, MON_ERR_NOT_8BIT_CHAR_LENGTH);  /* 356B, G336P */
        return MON_ERROR;
    }
    mon_request_halt(ctx, "TerminalFunction (336B): function 12B on a line with 8-bit characters "
                          "(TINFO 58BIT) was not measured under SINTRAN III");
    return MON_ERROR;
}

/*
 * Functions 0 (set a logical device number to become own terminal) and 1 (reset to the
 * original own terminal), as SINTRAN III VSX/500 L answered a PLANC-500 program (nd-lang
 * probe G336, lane 2, docs/measurements/moncall-237b-214b-2026-12-01.md section 4):
 *   function 0, size 1, device 1 or 0   normal, array unchanged
 *   function 1, size 1                  normal
 *   function 0, size 0                  354B
 *   function 0, size 1, device 777B     240B
 * Device 1 is the own terminal and, for a background program, 0 means own terminal too
 * (manual page 505), so both leave the own terminal where it is; the shells have one
 * terminal, so nothing changes. Any other device, and function 1 with size 0, were not
 * measured and stop by name. That 354B means "array too short" and 240B "not a terminal"
 * is inference from one case each.
 */
static MonResult iomty_own_terminal(MonContext* ctx, uint32_t func, uint32_t array_addr,
                                    uint32_t array_len) {
    char reason[160];
    if (func == 0u && array_len == 0u) {
        mon_set_error(ctx, 0354);
        return MON_ERROR;
    }
    if (array_len >= 1u) {
        uint32_t device_no = iomty_read_word(ctx, array_addr);
        if (func == 1u || device_no == 0u || device_no == 1u) {
            mon_log(MON_LOG_DEBUG, "MON 336B IOMTY: function %o, device %o: own terminal kept",
                    func, device_no);
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (device_no == 0777u) {
            mon_set_error(ctx, 0240);
            return MON_ERROR;
        }
        snprintf(reason, sizeof reason,
                 "TerminalFunction (336B): function %oB with device %oB was not measured",
                 (unsigned)func, (unsigned)device_no);
    } else {
        snprintf(reason, sizeof reason,
                 "TerminalFunction (336B): function %oB with array size 0 was not measured",
                 (unsigned)func);
    }
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

MonResult mon_336B_Terminal(MonContext* ctx) {
    if (ctx->arg_count < 3) {
        mon_log(MON_LOG_WARN, "MON 336B IOMTY: Missing parameters (need at least 3, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B */
        return MON_ERROR;
    }

    uint32_t func       = mon_read_param_word(ctx, 0);
    uint32_t array_len  = mon_read_param_word(ctx, 1);
    uint32_t array_addr = ctx->arg_addresses[2];

    MON_LOG_IN_WORD(ctx, 0, "FunctionCode");
    MON_LOG_IN_WORD(ctx, 1, "ArrayLength");

    mon_log(MON_LOG_DEBUG, "MON 336B IOMTY: IN: Func=%o, ArrayLength=%u, ArrayAddr=0x%08X",
            func, array_len, array_addr);

    MonResult r;
    switch (func) {
    case IOMTY_FUNC_SET_8BIT_UNMODIFIED:
        r = iomty_set_8bit(ctx, array_addr, array_len);
        break;

    case 0u:
    case 1u:
        r = iomty_own_terminal(ctx, func, array_addr, array_len);
        break;

    default:
        /* Every other function is a real terminal/NIU/SCSI attribute operation not
         * carried out here. Never a success: a silent success would let a caller act on
         * an unchanged parameter array, the failure mode that made 144B MAGTP so
         * expensive to find. */
        /* No error code either: 174B was never measured for these functions, and an
         * answer nobody measured lets the caller go on wrongly (ADA's run-time raised
         * PROGRAM_ERROR on it, nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md
         * section 4). The program stops by name, so the function is measured and built. */
        {
            char reason[160];
            snprintf(reason, sizeof reason,
                     "TerminalFunction (336B): function %oB (array size %u) is not carried out",
                     (unsigned)func, (unsigned)array_len);
            mon_log(MON_LOG_WARN, "MON 336B IOMTY: function %o not carried out: stopped", func);
            mon_request_halt(ctx, reason);
        }
        r = MON_ERROR;
        break;
    }

    /* Status2 is the 4th ND-500 argument and is an OUT parameter carrying the
     * standard error code. The caller separately takes its own status from W1
     * ("W1 =: Status1" in the manual's example, which the linker does verbatim at
     * 0xB004C2C7). Only write it when the caller actually passed it, and only for
     * function 12B: for functions 0 and 1 SINTRAN III left it as it was, on a normal
     * and on an error return (nd-lang probe G336, lane 2: 123456B kept in every case). */
    if (ctx->arg_count >= 4 && func == IOMTY_FUNC_SET_8BIT_UNMODIFIED)
        iomty_write_word(ctx, ctx->arg_addresses[3], (r == MON_SUCCESS) ? 0u : 1u);

    /* W1 = Status1 (ND-860228 line 22542: "W1 =: Status1" on the OK return).
     * mon_set_success only clears K; without an explicit W1 the linker reads a
     * stale value (the CALLG target address) as Status1 - the 144B MAGTP / 412B
     * FSCNT stale-value defect class. Set W1=0 on success so Status1 reads OK. */
    if (r == MON_SUCCESS)
        ctx->set_error_code(ctx->cpu, 0);

    return r;
}

/*
 * The ND-100 form (the generated entry calls this; the ND-500 entry is mon_336B_Terminal above).
 * A = the address of a list of three addresses: the function code, the array length, the array.
 * D T X are not read and are kept. Measured on SINTRAN III VSX/500 L on nd100x (lane 2) with
 * nd-lang probes MONIB, MONIC and MONID, 2026-12-05 (nd-lang
 * docs/measurements/moncall-336b-nd100-2026-12-05.md), from S3-CONFIG-E01's first call (sintranx
 * BUGS S48: function 301B, length 1, array 2210B 0 5 44B):
 *   functions 301B and 303B   the skip return, A 0, array words 2-4 the device's definition
 *   length 0                  P+1, A 354B, array kept (301B)
 *   a device not in the list  P+1, A 174B, array kept (7, 2226B)
 *   2206B, 2207B              as the manual's devices: 1 0 0 (MONNA, 2026-12-11; not in the
 *                             manual's list, yet SCSI devices of the lane-2 pack)
 *   2200B-2205B, 2226B-2231B, P+1, A 174B, array kept, for 301B and 303B alike (MONNA)
 *   2236B, 2237B
 *   function 77B              P+1, A 201B (MONIA case 6)
 *   function 12B              length 2: P+1, A 356B on a 7-bit line; length 0 or 1: P+1, A 354B
 *                             (MONIF, 2026-12-09)
 * Length 1 is enough for 301B, though the manual's table says 4 (MONIC K). Every other function
 * and case stops by name.
 */

/* The SCSI device definitions of 301B/303B: device, word 2 (logical unit number), word 3 (SCSI
 * adapter), word 4 (SCSI ID). These are the definitions of the lane-2 pack (ND5000.IMG, SINTRAN
 * III VSX/500 L), read with probe MONID for every device number the manual lists for function
 * 301B (ND-860228.2 EN page 528). Functions 300B and 302B, which change them, are not carried out,
 * so the table does not change. */
typedef struct IomtyScsiDefinition {
    uint16_t device;
    uint16_t lun;
    uint16_t adapter;
    uint16_t scsi_id;
} IomtyScsiDefinition;

static const IomtyScsiDefinition iomty_scsi_definitions[] = {
    {0560, 1, 0, 0},  {01111, 1, 0, 0}, {01224, 0, 0, 0}, {01231, 0, 0, 0},
    {02210, 1, 02202, 0}, {02211, 1, 0, 0}, {02212, 1, 0, 0}, {02213, 1, 0, 0},
    {02214, 1, 0, 0}, {02215, 1, 0, 0}, {02216, 1, 0, 0}, {02217, 1, 0, 0},
    {02220, 0, 0, 0}, {02221, 0, 0, 0}, {02222, 0, 0, 0}, {02223, 0, 0, 0},
    {02224, 0, 0, 0}, {02225, 0, 0, 0}, {02232, 1, 0, 0}, {02233, 1, 0, 0},
    {02234, 0, 0, 0}, {02235, 0, 0, 0},
    /* not in the manual's list; measured with nd-lang probe MONNA (2026-12-11), the device the
     * four S3-CONFIG programs ask for with 303B, and the one after it */
    {02206, 1, 0, 0}, {02207, 1, 0, 0},
};

#define IOMTY_SCSI_COUNT (sizeof iomty_scsi_definitions / sizeof iomty_scsi_definitions[0])

/*
 * Function 100B, return the parameters set by one of the functions 101B-177B: array word 1 the
 * device, word 2 the function. Measured on lane 2 with nd-lang probe MONNB (2026-12-11; the call
 * OWS-MAIN-A01 makes: length 24B, array 1 106B), on the console:
 *   106B on device 1 or 0, length 24B  the skip return, A as loaded, word 3 = 2 (two words per area),
 *                                      then memory, image, save each 1 1 (7-bit, even parity);
 *                                      the words after 9 kept
 *   length 5                           P+1, A 354B, array kept
 *   word 2 = 3 (not 101B-177B)         P+1, A 201B
 *   device 7                           P+1, A 240B
 * 101B (terminal type 0), 102B (33B 0) and 107B (0 0) were measured too, but ndmonlib does not keep
 * those terminal words per terminal (sintranx PLAN C9), so they stop by name; so does a line with
 * 8-bit characters, any other length, device or function.
 */
static MonResult iomty_nd100_get_parameters(MonContext* ctx, MonArgs_336B* a, uint32_t len) {
    char reason[200];
    uint8_t in[4];
    mon_area_get(&a->ParameterArray, in, 4u);
    const uint16_t device = (uint16_t)((in[0] << 8) | in[1]);
    const uint16_t which = (uint16_t)((in[2] << 8) | in[3]);
    if (len == 5u) {
        mon_set_error(ctx, 0354);   /* function parameter array too small (MONNB F) */
        return MON_ERROR;
    }
    if (device == 07u) {
        mon_set_error(ctx, 0240);   /* illegal device type (MONNB H) */
        return MON_ERROR;
    }
    if (which == 03u) {
        mon_set_error(ctx, 0201);   /* illegal function code (MONNB G) */
        return MON_ERROR;
    }
    const TerminalState* own = mon_terminal_state_get(1u);
    if (len >= 024u && (device == 0u || device == 1u) && which == 0106u && own != NULL
        && (own->tinfo & TERM_TINFO_8BIT) == 0u) {
        /* words 3-9: count 2, then character length 1 (7-bit) and parity 1 (even) for the
         * memory, image and save areas (MONNB A, E) */
        const uint8_t out[18] = {in[0], in[1], in[2], in[3], 0, 2, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1};
        mon_area_put(&a->ParameterArray, out, sizeof out);
        a->Status = a->ListAddress;   /* A as loaded (MONNB A, E) */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    snprintf(reason, sizeof reason,
             "TerminalFunction (336B) from an ND-100 program: function 100B of function %oB on device "
             "%oB, array length %u, was not measured or is not kept", (unsigned)which, (unsigned)device,
             (unsigned)len);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

/*
 * Function 2B, set the character conversion mode for reads from device 0: word 1 the device, word 2
 * the mode (0 none, 1 upper case). Measured on lane 2 with nd-lang probe MONNB (2026-12-11; the call
 * TCPIP-MONITOR makes: length 2, array 0 0): device 0 mode 0 or 1, device 1 mode 0, device 0 mode 2
 * and device 7 mode 0 all gave the skip return with A as loaded and the array kept; function 3B read
 * back the mode set; length 1 gave P+1 with 354B. Device 0 with mode 0 is carried out: it is how
 * ndmonlib reads device 0 already. Upper case is not built, and what the other accepted cases
 * change was not measured, so they stop by name.
 */
static MonResult iomty_nd100_conversion_mode(MonContext* ctx, MonArgs_336B* a, uint32_t len) {
    char reason[160];
    if (len < 2u) {
        mon_set_error(ctx, 0354);   /* function parameter array too small (MONNB P) */
        return MON_ERROR;
    }
    uint8_t in[4];
    mon_area_get(&a->ParameterArray, in, 4u);
    const uint16_t device = (uint16_t)((in[0] << 8) | in[1]);
    const uint16_t mode = (uint16_t)((in[2] << 8) | in[3]);
    if (device == 0u && mode == 0u) {
        a->Status = a->ListAddress;   /* A as loaded, array kept (MONNB I, R) */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    snprintf(reason, sizeof reason,
             "TerminalFunction (336B) from an ND-100 program: function 2B, device %oB, mode %u is "
             "not carried out", (unsigned)device, (unsigned)mode);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}

MonResult mon_work_336B_Terminal(MonContext* ctx, MonArgs_336B* a) {
    char reason[160];
    const uint32_t func = a->FunctionCode & 0177777u;
    const uint32_t len = a->ArrayLength & 0177777u;
    if (func == 077u) {
        mon_set_error(ctx, 0201);   /* illegal function code (MONIA 6) */
        return MON_ERROR;
    }
    if (func == IOMTY_FUNC_SET_8BIT_UNMODIFIED) {
        /* Function 12B, measured on lane 2 with nd-lang probe MONIF (nd-lang
         * docs/measurements/d100-copy-connect-to-2026-12-09.md section "Results"; the call
         * COS-CONN-TO-E02 makes: length 2, array word 1 = 0, D=1), on the console, whose line has
         * 7-bit characters: length 0 or 1 gave P+1 with 354B; length 2 gave P+1 with 356B NOT 8 BITS
         * CHARACTER LENGTH for arrays [0, 0] [0, 1] [1, 0] [1, 1] [0, 2] [7, 0], the array and D T X
         * kept. The test here is the program's own terminal (device 1): devices 0 and 7 gave the
         * same answer there. A line with 8-bit characters (TINFO 58BIT) was not measured. */
        if (len < 2u) {
            mon_set_error(ctx, 0354);   /* function parameter array too small (MONIF F, G) */
            return MON_ERROR;
        }
        const TerminalState* own = mon_terminal_state_get(1u);
        if (own == NULL || (own->tinfo & TERM_TINFO_8BIT) != 0u) {
            mon_request_halt(ctx, "TerminalFunction (336B) from an ND-100 program: function 12B on a "
                                  "line with 8-bit characters (TINFO 58BIT) was not measured");
            return MON_ERROR;
        }
        mon_set_error(ctx, MON_ERR_NOT_8BIT_CHAR_LENGTH);   /* 356B (MONIF A-E, H, I) */
        return MON_ERROR;
    }
    if (func == 0100u) return iomty_nd100_get_parameters(ctx, a, len);
    if (func == 02u) return iomty_nd100_conversion_mode(ctx, a, len);
    if (func != 0301u && func != 0303u) {
        snprintf(reason, sizeof reason,
                 "TerminalFunction (336B) from an ND-100 program: function %oB (array length %u) "
                 "was not measured", (unsigned)func, (unsigned)len);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    if (len == 0u) {
        mon_set_error(ctx, 0354);   /* function parameter array too small (MONIB E) */
        return MON_ERROR;
    }
    uint8_t word1[2];
    mon_area_get(&a->ParameterArray, word1, 2u);
    const uint16_t device = (uint16_t)((word1[0] << 8) | word1[1]);
    for (size_t i = 0; i < IOMTY_SCSI_COUNT; i++) {
        const IomtyScsiDefinition* d = &iomty_scsi_definitions[i];
        if (d->device != device) continue;
        /* words 1-4: word 1 unchanged, then the definition (MONID; also with length 1, MONIC K) */
        const uint8_t out[8] = {word1[0], word1[1], (uint8_t)(d->lun >> 8), (uint8_t)d->lun,
                                (uint8_t)(d->adapter >> 8), (uint8_t)d->adapter,
                                (uint8_t)(d->scsi_id >> 8), (uint8_t)d->scsi_id};
        mon_area_put(&a->ParameterArray, out, 8u);
        a->Status = 0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* illegal parameter: 7 and 2226B (MONID W, X, [), 2200B-2205B, 2226B-2231B, 2236B, 2237B
     * (MONNA, 301B and 303B). Any other device was not measured and stops by name. */
    if (device == 07u || (device >= 02200u && device <= 02205u) || (device >= 02226u && device <= 02231u)
        || device == 02236u || device == 02237u) {
        mon_set_error(ctx, 0174);
        return MON_ERROR;
    }
    snprintf(reason, sizeof reason,
             "TerminalFunction (336B) from an ND-100 program: function %oB with device %oB was "
             "not measured", (unsigned)func, (unsigned)device);
    mon_request_halt(ctx, reason);
    return MON_ERROR;
}
