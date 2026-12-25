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
 *   [IO] DeviceParam2 (INTEGER2): on an open disk file with function 0, an output: SINTRAN III
 *        writes DeviceParam1 into it (probes MC33 to MC35)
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
#include "mon_calling_gen.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include <stdlib.h>
#include <stdio.h>

/* Function codes (octal in the manual, written here as C literals). */
#define MAGTP_FUNC_READ_RECORD   0    /* 0B  */
#define MAGTP_FUNC_WRITE_RECORD  1    /* 1B  */
#define MAGTP_FUNC_READ_STATUS   16   /* 20B */
#define MAGTP_FUNC_READ_LAST_ST  20   /* 24B */


/*
 * Function 0B on an open disk file - Read-Record, as SINTRAN III VSX/500 L does it for an
 * ND-500 program. Measured on lane 2 (SINTRAN III on nd100x with its emulated ND-5000),
 * probes MC33, MC34 and MC35 (nd-lang docs/measurements/moncalls-m9-2026-11-30.md), each
 * call from PLANC-500 with MONITOR_CALL(144B, 0, buf(0), fno, p1, q), q a variable:
 *
 *   - DeviceParam1 is the number of BYTES to read; they come from the file's byte
 *     pointer (74B SetStartByte) and go to Buffer. Exactly that many are written: a read
 *     of 6 bytes left byte 6 onward of the buffer as it was.
 *   - DeviceParam2 is an OUTPUT: SINTRAN III writes DeviceParam1 into it (what the
 *     caller put there is not read). It does so also when the call then takes the error
 *     return with 126B, 3B or 22B; not with 1005B.
 *   - A successful read moves the byte pointer on by DeviceParam1 (MC35: 6, 6, 4 bytes
 *     read in a row gave bytes 0-5, 6-11, 12-15).
 *   - An odd DeviceParam1 (5) gives 1005B ODD BYTECOUNT; nothing written, the pointer
 *     stays, DeviceParam2 left alone.
 *   - A file opened with access 0 or 1 (sequential) gives 126B Not open for random
 *     read; access 2 and 3 read. (Access 2 just opened, no 74B first, gave 3B end of
 *     file in MC34 - that is the byte pointer the open left, not this call.)
 *   - The byte pointer at the end of the file (8192 of 8192): 3B end of file, nothing
 *     written.
 *   - A read past the end (100 bytes from 8180 of 8192): the 12 bytes there are written,
 *     then the error return with 22B No such page, and the byte pointer stays where it
 *     was (a read of 10 after it gave bytes 8180-8189).
 *
 * The ND Linker B01 does exactly this on DDBTABLES-G06:VTM (open access 3, 74B, then
 * DeviceParam1 4096 and 1440; nd500x trace). Its DeviceParam2 is the word that held the
 * access code of its open, which fits an output parameter.
 *
 * Not measured, so stopped by name: access 4 to 9, a byte count of 0, a device number
 * that is not an open file. Probe MC31 (lane 2) gave 174B with literal constants as
 * DeviceParam1 and DeviceParam2 on an access-0 file; why it was 174B and not 126B (the
 * output parameter being a constant is one difference) was not measured.
 */
static MonResult magtp_read_record(MonContext* ctx, uint32_t device_no,
                                   uint32_t buffer_addr, uint32_t num_bytes) {
    OpenFileEntry* entry = mon_file_table_get((int)device_no);
    if (!entry || !entry->host_file) {
        mon_log(MON_LOG_WARN, "MON 144B MAGTP: Read-Record on device %o which is not an open file",
                device_no);
        mon_request_halt(ctx, "DeviceFunction (144B): function 0 on a device that is not an "
                              "open file was not measured under SINTRAN III");
        return MON_ERROR;
    }

    if (num_bytes == 0u) {
        mon_request_halt(ctx, "DeviceFunction (144B): function 0 with a byte count of 0 was "
                              "not measured under SINTRAN III");
        return MON_ERROR;
    }

    if ((num_bytes & 1u) != 0u) {
        mon_set_error(ctx, MON_ERR_ODD_BYTECOUNT);  /* 1005B, MC34 */
        return MON_ERROR;
    }

    switch (entry->access_mode) {
    case ACCESS_SEQ_WRITE:
    case ACCESS_SEQ_READ:
        mon_write_param_word(ctx, 4, num_bytes);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_READ);  /* 126B, MC33 and MC34 */
        return MON_ERROR;
    case ACCESS_RAND_RDWR:
    case ACCESS_RAND_READ:
        break;
    default:
        mon_log(MON_LOG_WARN, "MON 144B MAGTP: Read-Record on file %o opened with access %u",
                device_no, (unsigned)entry->access_mode);
        mon_request_halt(ctx, "DeviceFunction (144B): function 0 on a file opened with "
                              "access 4 to 9 was not measured under SINTRAN III");
        return MON_ERROR;
    }

    mon_write_param_word(ctx, 4, num_bytes);

    /* Two lengths. The size is the byte count SINTRAN III keeps for the file (62B gives it; a
     * 144B write or a 73B sets it, entry->max_bytes_set; else the host file's length). The pages
     * hold more than that: data written past the size stays there while the file is open and is
     * read (probe G144W cases 15, 16, 27, 52). The host file keeps that data until the close,
     * which shortens it to the size (apply_close_length). */
    uint32_t host_size = 0;
    if (mon_file_size(entry, &host_size) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);  /* 141B */
        return MON_ERROR;
    }
    const uint32_t size = entry->max_bytes_set ? entry->object_entry.bytes_in_file : host_size;
    const uint32_t page_end =
        ((size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE) * SINTRAN_PAGE_SIZE;
    const uint32_t pos = entry->current_position;

    if (pos >= size) {
        if (pos == size && size == page_end) {
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B, MC34: 8192 of 8192 */
            return MON_ERROR;
        }
        mon_request_halt(ctx, "DeviceFunction (144B): function 0 with the byte pointer at or past "
                              "the size of a file whose last page is not full was not measured "
                              "under SINTRAN III");
        return MON_ERROR;
    }

    if ((uint64_t)pos + num_bytes > page_end) {
        /* Past the last page. Measured only on a file whose size fills its last page (MC34:
         * 100 bytes from 8180 of 8192): the bytes there are written, 22B, the pointer stays. */
        if (size != page_end || host_size < size) {
            mon_request_halt(ctx, "DeviceFunction (144B): function 0 past the last page of a file "
                                  "whose last page is not full was not measured under SINTRAN III");
            return MON_ERROR;
        }
        const uint32_t there = size - pos;
        uint8_t* buffer = (uint8_t*)malloc(there);
        if (!buffer) {
            mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);  /* 131B */
            return MON_ERROR;
        }
        uint32_t got = 0;
        if (mon_file_read_at(entry, -1, 0u, buffer, there, &got) != 0 || got != there) {
            free(buffer);
            mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);  /* 141B */
            return MON_ERROR;
        }
        for (uint32_t i = 0; i < there; i++)
            ctx->write_byte(ctx->cpu, buffer_addr + i, buffer[i]);
        free(buffer);
        entry->current_position = pos;  /* mon_file_read_at moved it; MC34: it stays */
        mon_log(MON_LOG_DEBUG, "MON 144B MAGTP: Read-Record %u of %u bytes, past the end",
                there, num_bytes);
        mon_set_error(ctx, MON_ERR_NO_SUCH_PAGE);  /* 022B */
        return MON_ERROR;
    }

    /* Inside the pages: all num_bytes are transferred and the pointer moves on by num_bytes.
     * Bytes past the host file's end are given as 0: on SINTRAN III they are what the page holds
     * on the disk, which the host file does not keep (emulator choice, not measured; it happens
     * after a close shortened the file, or after a 73B made it longer than its data). */
    uint8_t* buffer = (uint8_t*)calloc(num_bytes, 1);
    if (!buffer) {
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);  /* 131B */
        return MON_ERROR;
    }
    uint32_t on_host = 0;
    if (host_size > pos) on_host = (host_size - pos < num_bytes) ? host_size - pos : num_bytes;
    if (on_host) {
        uint32_t got = 0;
        if (mon_file_read_at(entry, -1, 0u, buffer, on_host, &got) != 0 || got != on_host) {
            free(buffer);
            mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);  /* 141B */
            return MON_ERROR;
        }
    }
    for (uint32_t i = 0; i < num_bytes; i++)
        ctx->write_byte(ctx->cpu, buffer_addr + i, buffer[i]);
    free(buffer);
    entry->current_position = pos + num_bytes;

    /* DeviceParam2 is the count of bytes up to the size, made even: 24 for 30 bytes read from 0
     * of 24 (G144W 27), 50 for 64 from 0 of 49 (15), 10 for 16 from 40 of 49 (16). When the size
     * ends on an odd byte inside the transfer the call takes the error return with 234B (15, 16);
     * the bytes are still transferred and the pointer still moves (75B gave 64 and 56). */
    const uint32_t avail = size - pos;
    if (avail < num_bytes) {
        mon_write_param_word(ctx, 4, (avail + 1u) & ~1u);
        if (avail & 1u) {
            mon_set_error(ctx, MON_ERR_ODD_LAST_WORD);  /* 234B */
            return MON_ERROR;
        }
    }
    mon_log(MON_LOG_DEBUG,
            "MON 144B MAGTP: Read-Record %u bytes from device %o into 0x%08X, pos=%o",
            num_bytes, device_no, buffer_addr, entry->current_position);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/*
 * Function 1B on an open disk file - Write-Record, as SINTRAN III VSX/500 L does it for an
 * ND-500 program. Measured on lane 2 with nd-lang probe G144W
 * (docs/measurements/moncall-144b-write-2026-12-02.md): MONITOR_CALL(144B, 1, buf(0), fno, p1, q),
 * q a variable set to 12345 before each call:
 *
 *   - DeviceParam1 is a count of BYTES, taken from Buffer and written at the byte pointer; the
 *     pointer moves on by it (75B: 6, then 12; 2048 after 2048 from 0).
 *   - DeviceParam2 is not written.
 *   - The size of the file (62B) becomes the byte after the write, also when that is less than
 *     it was: 2 bytes at 2 of a 12-byte file gave size 4, 4 bytes at 0 of a 101-byte file size 4.
 *     The bytes after it stay in the page and function 0 reads them while the file is open.
 *   - A write that starts past the size (4 bytes at 20 of 4) gives size 24; bytes 12-19 read back
 *     as what the disk page held before. Here the host file's gap is 0 (mon_file_write_at;
 *     emulator choice, the old bytes of the disk page are not known).
 *   - An odd count (5): 1005B ODD BYTECOUNT, nothing written, nothing moved. A count of 0:
 *     success, nothing moved.
 *   - Access 0 (a new file), 1 and 3: 125B Not open for random write, nothing written. Access 2
 *     writes. Which check comes first when an odd or 0 count meets access 0, 1 or 3 was not
 *     measured; here the access check is first.
 *
 * Not measured, so stopped by name: access 4 to 9, a device number that is not an open file.
 */
static MonResult magtp_write_record(MonContext* ctx, uint32_t device_no,
                                    uint32_t buffer_addr, uint32_t num_bytes) {
    OpenFileEntry* entry = mon_file_table_get((int)device_no);
    if (!entry || !entry->host_file) {
        mon_request_halt(ctx, "DeviceFunction (144B): function 1 on a device that is not an "
                              "open file was not measured under SINTRAN III");
        return MON_ERROR;
    }
    switch (entry->access_mode) {
    case ACCESS_SEQ_WRITE:
    case ACCESS_SEQ_READ:
    case ACCESS_RAND_READ:
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_WRITE);  /* 125B, G144W 41, 43, 45 */
        return MON_ERROR;
    case ACCESS_RAND_RDWR:
        break;
    default:
        mon_request_halt(ctx, "DeviceFunction (144B): function 1 on a file opened with "
                              "access 4 to 9 was not measured under SINTRAN III");
        return MON_ERROR;
    }
    if ((num_bytes & 1u) != 0u) {
        mon_set_error(ctx, MON_ERR_ODD_BYTECOUNT);  /* 1005B, G144W 25 */
        return MON_ERROR;
    }
    if (num_bytes == 0u) {
        mon_set_success(ctx);  /* G144W 26 */
        return MON_SUCCESS;
    }
    uint8_t* buffer = (uint8_t*)malloc(num_bytes);
    if (!buffer) {
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);  /* 131B */
        return MON_ERROR;
    }
    for (uint32_t i = 0; i < num_bytes; i++)
        buffer[i] = ctx->read_byte(ctx->cpu, buffer_addr + i);
    const int e = mon_file_write_at(entry, -1, 0u, buffer, num_bytes);
    free(buffer);
    if (e != 0) {
        mon_set_error(ctx, e);
        return MON_ERROR;
    }
    /* the size is the byte after the write; the close stores it (apply_close_length) */
    entry->object_entry.bytes_in_file = entry->current_position;
    entry->max_bytes_set = true;
    mon_log(MON_LOG_DEBUG, "MON 144B MAGTP: Write-Record %u bytes to file %o, pos=%o",
            num_bytes, device_no, entry->current_position);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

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

    switch (func) {
    case MAGTP_FUNC_READ_RECORD:
        /* DeviceParam1 is a byte count on an open disk file: measured under SINTRAN III
         * (probes MC33 to MC35, see magtp_read_record). Table 9.1 of the Users Guide
         * (param2 = octal no. of words) does not describe this case. */
        return magtp_read_record(ctx, device_no, buffer_addr, device_prm1);

    case MAGTP_FUNC_WRITE_RECORD:
        /* a count of bytes on an open disk file: measured, probe G144W (magtp_write_record) */
        return magtp_write_record(ctx, device_no, buffer_addr, device_prm1);

    default:
        /* Every other function code is a real device operation (tape motion,
         * formatting, hardware status). No traced program calls one (nd500x trace,
         * 2026-11-30: function 0 only), and SINTRAN III was not measured in the form
         * the ND tools use. Until 2026-11-30 this answered success without doing
         * anything (BUGS.md M8); now it stops by name. */
        mon_log(MON_LOG_WARN, "MON 144B MAGTP: Function %o not implemented", func);
        mon_request_halt(ctx, "DeviceFunction (144B): only functions 0 and 1 (Read-Record and "
                              "Write-Record on an open file) are implemented");
        return MON_ERROR;
    }
}

/* Function 0 and function 1 from an ND-100 program on a file opened with access 2, as lane 2 answered probe M144B
 * (new-planc tools/image/nd100-probes/M144B.MAC, boot 12, 2026-12-25), on "ZQ144":DATA, a new file; PARA1 a count of
 * words, PARA2 052525 before each call:
 *   02 function 1, 4 words at byte 0 of the empty file: P+1, A 0, PARA2 kept; 75B then 10B, 62B 10B bytes.
 *   03 function 0, 0 words at byte 0: P+1, A 0, PARA2 0; the pointer stays.
 *   04 function 0, 10B words at byte 0 of the 10B-byte file: P+1, A 0, PARA2 4 (the words up to the end), the
 *      pointer at byte 20B, and BUFF words 4-7 the page's bytes after the end (100050 053300 056526 141214). This
 *      host cannot know those bytes, so a read that crosses the end stops by name.
 *   05 function 0, 4 words at byte 20B (past the end): P+1, A 3, PARA2 kept, the pointer stays.
 *   06 function 1, 0 words at byte 0 of the 10B-byte file: P+1, A 0, PARA2 kept; 75B 0 and 62B 0 bytes after.
 * Probe M144C (boot 14, COBOL's order: 76B 2000B, 74B 0): 2000B words written at byte 0 of the empty file and again at
 * its end gave P+1, A 0, PARA2 kept, 75B and 62B 4000B then 10000B; 2000B words read from byte 0 of that file gave
 * P+1, A 0, PARA2 2000B, 75B 4000B, the words as written. Probe M144S (boot 28) on the scratch file 100B, 69632
 * bytes: 13B words written at byte 0 gave P+1, A 0, PARA2 kept, 75B and 62B 26B (the file ends after the write); read
 * back the same way, PARA2 13B and the words as written. A write past the end, or 0 words at another byte, stops by
 * name. */
static MonResult nd100_144B_access2(MonContext* ctx, MonArgs_144B* a, OpenFileEntry* entry) {
    const uint32_t n = 2u * (a->DeviceParam1 & 0177777u);   /* a count of words */
    uint32_t size = 0;
    if (mon_file_bytes_in_file(entry, &size) != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    const uint32_t at = entry->current_position;
    if (a->FunctionCode == 0u) {
        if (at > size) {
            mon_set_error(ctx, MON_ERR_END_OF_FILE);   /* M144B 05 */
            return MON_ERROR;
        }
        if (n == 0u && at < size) {
            static const uint8_t zero[2] = {0, 0};
            mon_area_put(&a->DeviceParam2, zero, 2u);   /* M144B 03 */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if (n != 0u && at + n <= size) {   /* M144C 06: a read wholly inside the file */
            uint8_t* rb = (uint8_t*)malloc(n);
            if (!rb) {
                mon_request_halt(ctx, "DeviceFunction (144B): no host memory for the read");
                return MON_ERROR;
            }
            uint32_t got = 0;
            const int re = mon_file_read_at(entry, -1, 0u, rb, n, &got);
            if (re != 0 || got != n) {
                free(rb);
                mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
                return MON_ERROR;
            }
            mon_area_put(&a->Buffer, rb, n);
            free(rb);
            const uint8_t p2[2] = {(uint8_t)(a->DeviceParam1 >> 8), (uint8_t)a->DeviceParam1};
            mon_area_put(&a->DeviceParam2, p2, 2u);   /* PARA2 the count of words */
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        mon_request_halt(ctx, "DeviceFunction (144B) function 0 from an ND-100 program on a file opened with "
                              "access 2: a read that reaches the end of the file gives the page's bytes after the "
                              "end, which are not known here; other reads were not measured");
        return MON_ERROR;
    }
    if (n == 0u && at == 0u) {
        mon_file_set_bytes_in_file(entry, 0u);   /* M144B 06: the file ends at byte 0 */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* A write inside the file (M144S 01, lane 2 boot 28: 13B words at byte 0 of the 69632-byte scratch file 100B gave
     * P+1, A 0, PARA2 kept, 75B and 62B 26B) ends the file after the write, as the ND-500 form does (G144W) */
    if (n == 0u || at > size) {
        mon_request_halt(ctx, "DeviceFunction (144B) function 1 from an ND-100 program on a file opened with "
                              "access 2: a write past the end of the file, or 0 words at a byte other than 0, "
                              "was not measured");
        return MON_ERROR;
    }
    uint8_t* buf = (uint8_t*)malloc(n);
    if (!buf) {
        mon_request_halt(ctx, "DeviceFunction (144B): no host memory for the write");
        return MON_ERROR;
    }
    mon_area_get(&a->Buffer, buf, n);
    const int e = mon_file_write_at(entry, -1, 0u, buf, n);
    free(buf);
    if (e != 0) {
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    /* the file ends after the write: at its end (M144B 02, M144C) and inside it (M144S 01) */
    if (entry->max_bytes_set || at + n < size) mon_file_set_bytes_in_file(entry, at + n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_144B: A the address of a list of five
 * addresses FUNC, BUFF, DEVNO, PARA1, PARA2; back at P+1, A 0 on success). Measured on SINTRAN
 * III VSX/500 L by nd-lang probe MONPY (lane 2): function 0 on (SYSTEM)DDBTABLES-G:VTM opened
 * with access 3, byte pointer 0 (74B): PARA1 20B read 20B WORDS (75B then gave 40B bytes) and
 * PARA1 3 read 3 words (75B 46B); PARA2 got PARA1; P+1 with A 0 each time. On the ND-500 PARA1
 * is a count of bytes (probes MC33 to MC35). Every case not measured from an ND-100 program
 * stops by name: another function, a device that is not an open file, another access, a read
 * that does not fit in the file (its page's bytes after the end, M144U 02). A count of 0: M144U 03. */
MonResult mon_work_144B_DeviceFunction(MonContext* ctx, MonArgs_144B* a) {
    {
        OpenFileEntry* open2 = mon_file_table_get((int)a->DeviceNo);
        if (open2 && open2->host_file && open2->access_mode == ACCESS_RAND_RDWR &&
            (a->FunctionCode == 0u || a->FunctionCode == 1u))
            return nd100_144B_access2(ctx, a, open2);
    }
    if (a->FunctionCode != 0u) {
        mon_request_halt(ctx, "DeviceFunction (144B) from an ND-100 program: only function 0 on "
                              "an open file was measured");
        return MON_ERROR;
    }
    OpenFileEntry* entry = mon_file_table_get((int)a->DeviceNo);
    if (!entry || !entry->host_file) {
        mon_request_halt(ctx, "DeviceFunction (144B) function 0 from an ND-100 program on a "
                              "device that is not an open file was not measured");
        return MON_ERROR;
    }
    if (entry->access_mode != ACCESS_RAND_READ) {
        mon_request_halt(ctx, "DeviceFunction (144B) function 0 from an ND-100 program on a file "
                              "opened with an access other than 3 was not measured");
        return MON_ERROR;
    }
    const uint32_t n = 2u * (a->DeviceParam1 & 0177777u);   /* a count of words (MONPY) */
    uint32_t size = 0;
    if (n == 0u) {
        /* 0 words (lane 2 probe M144U 03, boot 43): P+1, A 0, PARA2 0; the pointer and the buffer as they were */
        static const uint8_t none[2] = {0u, 0u};
        mon_area_put(&a->DeviceParam2, none, 2u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (mon_file_size(entry, &size) != 0 || entry->current_position + n > size) {
        /* M144U 02 (boot 43): 24B words from byte 0 of a 16-byte file gave P+1, A 0, PARA2 10B (the words in the
         * file), the pointer moved by all 24B words, and every asked word written: the file, then the old bytes of
         * its page after the end. This host cuts a file at its end, so those bytes are not kept (Q103). */
        mon_request_halt(ctx, "DeviceFunction (144B) function 0 from an ND-100 program past the end of the file: "
                              "SINTRAN gives the page's bytes after the end, which this host does not keep");
        return MON_ERROR;
    }
    uint8_t* buf = (uint8_t*)malloc(n);
    if (!buf) {
        mon_request_halt(ctx, "DeviceFunction (144B): no host memory for the read");
        return MON_ERROR;
    }
    uint32_t got = 0;
    const int e = mon_file_read_at(entry, -1, 0u, buf, n, &got);
    if (e != 0 || got != n) {
        free(buf);
        mon_request_halt(ctx, "DeviceFunction (144B) function 0 from an ND-100 program: the host "
                              "read failed inside the file");
        return MON_ERROR;
    }
    mon_area_put(&a->Buffer, buf, n);
    free(buf);
    /* PARA2 gets PARA1 (MONPY cases 01 and 02) */
    const uint8_t p2[2] = {(uint8_t)(a->DeviceParam1 >> 8), (uint8_t)a->DeviceParam1};
    mon_area_put(&a->DeviceParam2, p2, 2u);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
