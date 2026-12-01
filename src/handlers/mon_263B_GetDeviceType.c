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

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdio.h>

/* DevType */
#define GDEVT_UNSPECIFIED   0
#define GDEVT_TERMINAL      1
#define GDEVT_MASS_FILE     7

/* DevAttr bits */
#define GDEVT_ATTR_INOUTBYTE   (1u << 0)
#define GDEVT_ATTR_DEVCONTROL  (1u << 2)
#define GDEVT_ATTR_NO_RESERVE  (1u << 5)

MonResult mon_263B_GetDeviceType(MonContext* ctx) {
    if (ctx->arg_count < 4) {
        mon_log(MON_LOG_WARN, "MON 263B GDEVT: Missing parameters (need 4, got %u)", ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B */
        return MON_ERROR;
    }

    uint32_t device_no = mon_read_param_word(ctx, 0);
    uint32_t io_flag   = mon_read_param_word(ctx, 1);
    /* A second TERMINAL number (130B): SINTRAN III answered IOFlag 0 as for the terminal,
     * type 1 and DevAttr 5B (nd-lang probe G5T2). IOFlag 1 on it was not measured. */
    if (mon_file_is_terminal_number(device_no)) {
        if (io_flag != 0) {
            mon_request_halt(ctx, "GetDeviceType (263B): IOFlag 1 on the file number of a second TERMINAL open was not measured on SINTRAN III");
            return MON_ERROR;
        }
        device_no = 1;
    }
    MON_LOG_IN_WORD(ctx, 0, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");

    uint32_t dev_type;
    uint32_t dev_attr;

    /* What SINTRAN III VSX/500 L gave a PLANC-500 program on the ND-5000 (nd-lang probe G263
     * on lane 2, docs/measurements/moncall-263b-2026-12-01.md; DevType and DevAttr filled
     * with 175252B before the call):
     *
     *   device                      IOFlag  return  DevType  DevAttr
     *   1 (own terminal)            0       normal  1        5B   (bits 0 and 2)
     *   1                           1       normal  1        45B  (bits 0, 2 and 5)
     *   an open file (101B, :DATA)  0 and 1 normal  7        0
     *   0, 777B                     0       033B    not written
     *
     * DevAttr is one 32-bit word: the word after it kept 175252B. Every other device, an
     * IOFlag other than 0 and 1, and the ND-100 form were not measured and stop by name. */
    if (ctx->caller_nd100) {
        mon_request_halt(ctx, "GetDeviceType (263B) from an ND-100 program was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (io_flag > 1) {
        mon_request_halt(ctx, "GetDeviceType (263B): an IOFlag other than 0 and 1 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (device_no == 0 || device_no == 0777) {
        mon_set_error(ctx, MON_ERR_NO_SUCH_LOGICAL_UNIT);  /* 033B, G263 cases 5 and 6 */
        return MON_ERROR;
    }
    if (is_mass_storage_file(device_no)) {
        OpenFileEntry* entry = mon_file_table_get((int)device_no);
        if (!entry || !entry->in_use) {
            mon_request_halt(ctx, "GetDeviceType (263B) on a file number that is not open was not measured on SINTRAN III");
            return MON_ERROR;
        }
        dev_type = GDEVT_MASS_FILE;
        dev_attr = 0;
    } else if (device_no == 1) {
        dev_type = GDEVT_TERMINAL;
        dev_attr = io_flag == 0 ? (GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL)
                                : (GDEVT_ATTR_INOUTBYTE | GDEVT_ATTR_DEVCONTROL | GDEVT_ATTR_NO_RESERVE);
    } else {
        static char reason[120]; /* halt_reason is kept as a pointer */
        snprintf(reason, sizeof reason, "GetDeviceType (263B) on device %oB was not measured on SINTRAN III",
                 (unsigned)device_no);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }

    /* [O] DevType and [O] DevAttr, one 32-bit word each (the manual gives DevAttr "in the
     * combined A and D registers" for the ND-100; this ND-500 CALLG passes addresses). */
    mon_write_param_word(ctx, 2, dev_type);
    mon_write_param_word(ctx, 3, dev_attr);
    MON_LOG_OUT_WORD(ctx, 2, "DevType");

    mon_log(MON_LOG_DEBUG, "MON 263B GDEVT: device %o (io=%u) -> type=%u attr=0x%X",
            device_no, io_flag, dev_type, dev_attr);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
