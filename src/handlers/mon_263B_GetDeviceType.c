/*
 * MON 263B (179 decimal): GetDeviceType (GDEVT)
 *
 * Gets the device type (terminal, floppy, mass-storage file, ...) and how the
 * device is to be handled. Spec: SINTRAN III Monitor Calls (ND-860228.2 EN).
 *
 * Parameters:
 *   [I] DeviceNo (INTEGER): logical device number (1 = own terminal); appendix B
 *   [I] IOFlag   (INTEGER): 0 = input part, 1 = output part
 *   [O] DevType  (INTEGER): device type (values below)
 *   [O] DevAttr  (INTEGER4): device attribute bits (below)
 *
 * DevType values (manual):
 *   0 Unspecified   1 Terminal   2 Terminal access device (TAD)
 *   3 Communication channel      4 Internal block device
 *   5 Floppy disk drive          6 Magnetic tape station
 *   7 Mass-storage file
 *
 * DevAttr bits (manual):
 *   0 InByte/OutByte allowed      1 StartOnInterrupt allowed
 *   2 DeviceControl allowed       3 Block calls allowed
 *   4 ClearDevice available       5 Reservation not needed
 *   6 COSMOS remote open file    10B NOTS terminal    11B MTAD device
 */

#include "mon_session.h"
#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>

/* DevType */
#define GDEVT_UNSPECIFIED   0
#define GDEVT_TERMINAL      1
#define GDEVT_MASS_FILE     7

/* DevAttr bits */
#define GDEVT_ATTR_INOUTBYTE   (1u << 0)
#define GDEVT_ATTR_DEVCONTROL  (1u << 2)
#define GDEVT_ATTR_NO_RESERVE  (1u << 5)
/* bit 11B (1000B), "MTAD device" in the manual: set by GDEVT 107243B when CHMTA (016063B) takes the line
 * as MTAD (its datafield word -2 is an MTAD driver address); see mon_terminal_is_mtad */
#define GDEVT_ATTR_MTAD        (1u << 9)

/* The answer SINTRAN III gives for one device and IOFlag, for both callers. Returns MON_SUCCESS
 * with *dev_type and *dev_attr set, or MON_ERROR with the error code or the halt already set.
 * nd100 is set for an ND-100 program: there IOFlag 2 on the terminal was measured (as 1).
 *
 * What SINTRAN III VSX/500 L gave (lane 2):
 *
 *   device                      IOFlag  return  DevType  DevAttr
 *   1 (own terminal)            0       normal  1        5B   (bits 0 and 2)
 *   1                           1       normal  1        45B  (bits 0, 2 and 5)
 *   1, ND-100 program           2       normal  1        45B  (MONQK case 5)
 *   1, away from the console    1       normal  1        5B   (GTNS; MONTW IOFlag 1 and 2)
 *   2, ND-100 program           1 and 2 normal  1        45B  (MONTW)
 *   another terminal            0 and 1 normal  1        5B; 1005B for an MTAD line (M2DT, M2DU: all but 44B-47B, 60B-62B);
 *                                                        ND-100 IOFlag 1 and 2 as 0 (MONTW)
 *   a TAD (1400B)               0 and 1 normal  2        5B   (GTNS ND-500; MONTM ND-100 IOFlag 0)
 *   an open file                0 and 1 normal  7        0    (ND-500 101B :DATA; ND-100 100B)
 *   0, 777B                     0       033B    not written
 *
 * ND-500: nd-lang probe G263 (docs/measurements/moncall-263b-2026-12-01.md), DevType and
 * DevAttr filled with 175252B before the call; DevAttr is one 32-bit word (the word after it
 * kept 175252B). ND-100: nd-lang probe MONQK (docs/measurements/nd100-compilers-shell-2026-11-30.md
 * section 11). Every other device and IOFlag was not measured and stops by name. */
static MonResult gdevt_answer(MonContext* ctx, uint32_t device_no, uint32_t io_flag, int nd100,
                              uint32_t* dev_type, uint32_t* dev_attr) {
    /* A second TERMINAL number (130B): SINTRAN III answered IOFlag 0 as for the terminal,
     * type 1 and DevAttr 5B (nd-lang probe G5T2). IOFlag 1 on it was not measured. */
    if (mon_file_is_terminal_number(device_no)) {
        if (io_flag != 0) {
            mon_request_halt(ctx, "GetDeviceType (263B): IOFlag 1 on the file number of a second TERMINAL open was not measured on SINTRAN III");
            return MON_ERROR;
        }
        device_no = 1;
    }
    if (io_flag > 1 && !(nd100 && io_flag == 2)) {
        mon_request_halt(ctx, "GetDeviceType (263B): this IOFlag was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (device_no == 0 || mon_is_no_device(device_no) || (nd100 && device_no == 2 && io_flag == 0)) {
        mon_set_error(ctx, MON_ERR_NO_SUCH_LOGICAL_UNIT);  /* 033B, G263 cases 5 and 6, MONQK 3 and 4; 11B GTNA, MONTM; 2 MONTM */
        return MON_ERROR;
    }
    if (is_mass_storage_file(device_no)) {
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        if (!entry || !entry->in_use) {
            /* From an ND-100 program: 033B at P+1, D T X kept (nd-lang probe M2DN, MON lane low boot 76, lane 2:
             * 105B with IOFlag 0 and 1, 150B, 177B). The L07 carve says why: GDEVT (025-S3IRPIT 107104B) gives 033B
             * at 107262B when the device lookup finds no datafield, and a closed file number has none. From an
             * ND-500 program not measured. */
            if (nd100) {
                mon_set_error(ctx, MON_ERR_NO_SUCH_LOGICAL_UNIT);
                return MON_ERROR;
            }
            mon_request_halt(ctx, "GetDeviceType (263B) from an ND-500 program on a file number that is not open was not measured on SINTRAN III");
            return MON_ERROR;
        }
        *dev_type = GDEVT_MASS_FILE;
        *dev_attr = 0;
    } else if (device_no == 1 && mon_session()->terminal_no > 1u &&
               mon_terminal_is_mtad(mon_session()->terminal_no)) {
        /* Lane 2 was asked about device 1 only from the console and from 47B, neither an MTAD line
         * (BUGS.md M157) */
        mon_request_halt(ctx, "GetDeviceType (263B): device 1 from a terminal that is an MTAD line was not measured on SINTRAN III");
        return MON_ERROR;
    } else if (device_no == 1 || (nd100 && device_no == 2)) {
        /* 45B is the console's output part: from terminal 47B device 1 gives 5B, device 2 still 45B */
        *dev_type = GDEVT_TERMINAL;
        *dev_attr = io_flag == 0 || (device_no == 1 && mon_session()->terminal_no > 1u) ? (GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL)
                                 : (GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL | GDEVT_ATTR_NO_RESERVE);
    } else if (is_terminal(device_no) && !mon_terminal_is_tad(device_no) &&
               (device_no <= 077u || (device_no >= 01040u && device_no <= 01052u))) {
        /* A terminal's device number, the own one too: 5B, and 1005B for an MTAD line (1040B to 1052B, 7,
         * 17B, 52B to 57B, 63B to 77B on the lane-2 pack; the pack gave 33B for 1052B when the machine had
         * fewer), both parts, IOFlag 2 of an ND-100 program too (nd-lang probes GTNA, GTNS, MONTM, MONTW at
         * the console and at 47B; M2DT and M2DU for the MTAD lines). */
        *dev_type = GDEVT_TERMINAL;
        *dev_attr = (GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL) | (mon_terminal_is_mtad(device_no) ? GDEVT_ATTR_MTAD : 0u);
    } else if (is_terminal(device_no) && mon_terminal_is_tad(device_no) && (!nd100 || io_flag == 0)) {
        *dev_type = 2u;                          /* 1400B (MONTM, GTNS) */
        *dev_attr = GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL;
    } else {
        static char reason[120]; /* halt_reason is kept as a pointer */
        snprintf(reason, sizeof reason, "GetDeviceType (263B) on device %oB was not measured on SINTRAN III",
                 (unsigned)device_no);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    mon_log(MON_LOG_DEBUG, "MON 263B GDEVT: device %o (io=%u) -> type=%u attr=0x%X",
            device_no, io_flag, *dev_type, *dev_attr);
    return MON_SUCCESS;
}

/* ND-100 form (calling.nd100 in 263B_GetDeviceType.yaml): T DeviceNo, A IOFlag; the skip with T
 * DevType and DevAttr in A (high) and D (low); an error at P+1 with the number in A. */
MonResult mon_work_263B_GetDeviceType(MonContext* ctx, MonArgs_263B* a) {
    uint32_t dev_type, dev_attr;
    if (gdevt_answer(ctx, a->DeviceNo & 0xFFFFu, a->IOFlag & 0xFFFFu, 1, &dev_type, &dev_attr) != MON_SUCCESS)
        return MON_ERROR;
    a->DevType = dev_type;
    a->DevAttr = dev_attr;
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_263B_GetDeviceType(MonContext* ctx) {
    if (ctx->arg_count < 4) {
        mon_log(MON_LOG_WARN, "MON 263B GDEVT: Missing parameters (need 4, got %u)", ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B */
        return MON_ERROR;
    }

    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t io_flag   = mon_read_param_word(ctx, 1);
    MON_LOG_IN_WORD(ctx, 0, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");

    uint32_t dev_type;
    uint32_t dev_attr;
    if (gdevt_answer(ctx, device_no, io_flag, 0, &dev_type, &dev_attr) != MON_SUCCESS)
        return MON_ERROR;

    /* [O] DevType and [O] DevAttr, one 32-bit word each (the manual gives DevAttr "in the
     * combined A and D registers" for the ND-100; this ND-500 CALLG passes addresses). */
    mon_write_param_word(ctx, 2, dev_type);
    mon_write_param_word(ctx, 3, dev_attr);
    MON_LOG_OUT_WORD(ctx, 2, "DevType");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
