/*
 * MON 144B (100 decimal): DeviceFunction (MAGTP)
 *
 * Performs various operations on floppy disks, magnetic tapes, Versatec plotters, and SCSI streamers.
 *
 * - The parameter values depend on the device.
 * - If the function code is in the range 5B to 24B, except 23B, the parameter buffer and the two device dependent parameters are dummies.
 * - If the function code is in the range 20B to 24B, except 23B, the hardware status is returned.
 *
 * Parameters:
 *   [I] FunctionCode (INTEGER2): input
 *   [IO] Buffer (INTEGER2[1024]): in/out
 *   [I] DeviceNo (INTEGER2): input
 *   [I] DeviceParam1 (INTEGER2): input
 *   [I] DeviceParam2 (INTEGER2): input
 *
 * FUNCTION CODES - primary source: ND-60.050.06 SINTRAN III Users Guide,
 * Table 9.1, page 232. Codes are OCTAL:
 *
 *   0   Read-Record        param1 = octal addr of data buffer (area users only)
 *                          param2 = octal no. of words
 *   1   Write-Record       (as above)
 *   5   Unlock-and-Stop    6  Lock-Cassette      7   Erase-EOF
 *   10  Advance-to-EOF     11 Reverse-to-EOF     12  Write-EOF
 *   13  Rewind             14 Write-Erase-Gap    15  Back-Space-Records
 *   16  Advance-Records    17 Unload
 *   20  Read Status        21 Clear Device       23  Select Density-and-Parity
 *   24  Read Last Status
 *
 * Corroboration that this is the right table: the ND linker's own wrapper at
 * 0xB004E98A special-cases function codes 0x10 and 0x14 (16 and 20 decimal =
 * 20B and 24B octal) = exactly Read Status / Read Last Status, the codes the
 * manual says take dummy parameters. The table's numbering skips 8 and 9,
 * confirming it is octal.
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdlib.h>
#include <stdio.h>

/*
 * What SINTRAN III does, measured on lane 2 (SINTRAN III VSX/500 L under nd100x with its
 * ND-5000; PLANC-500 through #MON_P; nd-lang probe MC31,
 * docs/measurements/moncalls-m8-2026-11-30.md): on a disk file opened with 50B access 0
 * (file number 65), MAGTP with function 0 (parameters 16,0 / 4096,3 / 1440,0 / 1440,2),
 * 13B, 20B and 1 took the error return with error 174B (124, Illegal parameter) and wrote
 * nothing into the buffer. A disk file is not a device this call works on.
 *
 * Until 2026-11-30 this handler read the file into the buffer for function 0 and gave
 * success for every other function (BUGS.md M8): neither is what SINTRAN III does. The
 * ND Linker B01 makes the call on DDBTABLES-G06:VTM (open-file number 101B) and links
 * under SINTRAN III all the same, so it does not need the read (checked under nd500x:
 * docs/measurements/moncalls-m8-2026-11-30.md).
 *
 * A device that is not a disk file (tape, floppy, plotter, streamer) was not measured:
 * those calls stop by name.
 */
MonResult mon_144B_DeviceFunction(MonContext* ctx) {
    if (ctx->arg_count < 5) {
        mon_log(MON_LOG_WARN, "MON 144B MAGTP: Missing parameters (need 5, got %u)", ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B */
        return MON_ERROR;
    }

    uint32_t func         = mon_read_param_word(ctx, 0);
    uint32_t buffer_addr  = ctx->arg_addresses[1];
    uint32_t device_no    = mon_read_param_word(ctx, 2);
    uint32_t device_prm1  = mon_read_param_word(ctx, 3);
    uint32_t device_prm2  = mon_read_param_word(ctx, 4);

    MON_LOG_IN_WORD(ctx, 0, "FunctionCode");
    MON_LOG_IN_WORD(ctx, 2, "DeviceNo");
    MON_LOG_IN_WORD(ctx, 3, "DeviceParam1");
    MON_LOG_IN_WORD(ctx, 4, "DeviceParam2");

    mon_log(MON_LOG_DEBUG,
            "MON 144B MAGTP: IN: Func=%o, BuffAddr=0x%08X, DeviceNo=%o, Param1=%o, Param2=%o",
            func, buffer_addr, device_no, device_prm1, device_prm2);

    OpenFileEntry* entry = mon_file_table_get((int)device_no);
    if (entry && entry->host_file) {
        mon_log(MON_LOG_DEBUG, "MON 144B MAGTP: device %o is a disk file -> 174B, as SINTRAN III",
                device_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }

    mon_request_halt(ctx, "DeviceFunction (144B): only a disk file was measured under "
                          "SINTRAN III (error 174B); this device is not one");
    return MON_ERROR;
}
