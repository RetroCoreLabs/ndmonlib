/*
 * MON 120B [WFILE/WriteToFile]
 *
 * Writes any number of bytes to a file. The write operation must start
 * at the beginning of a block. The file must be opened for random write access.
 *
 * - The standard block size is 512 bytes. You can change this with SetBlockSize.
 * - The first block is number 0.
 * - Access code D (direct transfer) requires block size multiple of page size.
 * - Peripheral files are always written sequentially.
 *
 * Parameters:
 *   [I] FileNo (INTEGER): File number (64-127 for mass storage)
 *   [I] ReturnFlag (INTEGER): Return flag (0=return immediately if busy)
 *   [I] Buff (BYTES): Buffer address containing data to write
 *   [I] BlockNo (INTEGER): Block number (0-based)
 *   [I] NoOfBytes (LONGINT): Number of bytes to write
 *
 * Returns:
 *   K flag set on error, error code in W1:
 *     52 = Invalid parameter
 *     53 = File not open
 *     55 = Write error
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* Default block size - can be changed by MON 076B SETBS */
#define DEFAULT_BLOCK_SIZE 512
#define MAX_WRITE_SIZE     65536  /* Reasonable max for single write */

/* The work part of the ND-100 entry (calling.nd100 of 120B_WriteToFile.yaml: A the address of
 * a list of five addresses, the count one word of 16-bit words, back at P+1 with 0 in A or the
 * error code). As SINTRAN III answered nd-lang probe MONPR on lane 2, a new file opened with
 * access 2: block 0 count 20B wrote 20B words; block -1 count 4 went on at word 20B (after the
 * last write); block 3 with the count words 0 20B wrote nothing (the count is the first word) and
 * the file grew to 3000B bytes, the start of block 3; count 0 at block 0 changed nothing. Not
 * measured and stopped by name: a wait flag, a block below -1, a file not open for random write
 * with access 7 or 11 (access 0, 1, 3, 4 and 5 give 125B, probes MB6A and MB6B). */
MonResult mon_work_120B_WriteToFile(MonContext* ctx, MonArgs_120B* a) {
    /* After MON 33B (a 1-bank program on its alternative page table) SINTRAN reads the list, the words it points to
     * and the buffer behind page table 2 and takes the write (lane B, probe LBWA and UE-INSTALL-C01 at P=103626B on
     * lane 2, 2026-12-22; BUGS.md M183). The fetch and mon_area_get read them so through read_list_word. The 174B of
     * the earlier probe M2SGY came from the probe: its file number was stored where SINTRAN does not read it. */
    /* A number below 100B that is no file: P+1 with 174B, as 117B (nd-lang probe MF120 on lane 2, MON lane low's boot
     * 8b 2026-12-25: 0, 1 and 73B) */
    if (mon_file_number_refused_below_100(ctx, a->FileNo))
        return MON_ERROR;
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNo);
    if (!entry) return MON_ERROR;
    MON_FILE_ACCESS_UNMEASURED_BUT_10(ctx, entry, "WriteToFile (120B)");
    if (a->WaitFlag != 0u) {
        mon_request_halt(ctx, "WriteToFile (120B) from an ND-100 program with a wait flag other than 0 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if ((int32_t)a->BlockNo < -1) {
        mon_request_halt(ctx, "WriteToFile (120B) from an ND-100 program with a block number below -1 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    /* Access 3 (random read) and 1 (sequential read): 125B NOT OPEN FOR RANDOM WRITE at P+1,
     * nothing written, with count 0 and with count 4 (nd-lang probe MB6A on lane 2,
     * docs/measurements/monb6-2026-12-14.md section 1; PICDISP-07/08/09 write to their
     * TAG-NAMES file so). Access 0, 4 and 5, count 4: the same (probe MB6B, section 4).
     * Access 7 and 11 stop by name. */
    if (entry->access_mode == ACCESS_RAND_READ || entry->access_mode == ACCESS_SEQ_READ ||
        entry->access_mode == ACCESS_SEQ_WRITE || entry->access_mode == ACCESS_SEQ_RDWR ||
        entry->access_mode == ACCESS_SEQ_APPEND) {
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_WRITE);   /* 125B */
        return MON_ERROR;
    }
    if (entry->access_mode != ACCESS_RAND_RDWR && entry->access_mode != ACCESS_RAND_RDWR_CTG &&
        entry->access_mode != ACCESS_RAND_RDWR_RT && entry->access_mode != ACCESS_RAND_EXTEND &&
        entry->access_mode != ACCESS_ND500_10) {
        mon_request_halt(ctx, "WriteToFile (120B) from an ND-100 program on a file not open for random write was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (entry->block_size == 0) {   /* after 76B 0: only a 117B read was measured (M18C, BUGS.md M18) */
        mon_request_halt(ctx, "WriteToFile (120B) with block size 0 in force (after 76B 0) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    const uint32_t n = a->Count;   /* bytes: the fetch doubled the word count */
    uint8_t* buf = (uint8_t*)malloc(n ? n : 1u);
    if (!buf) {
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);   /* 131B No more buffer space */
        return MON_ERROR;
    }
    if (n) mon_area_get(&a->Buff, buf, n);
    const uint32_t bs = entry->block_size ? entry->block_size : DEFAULT_BLOCK_SIZE;
    const bool at_pointer = (int32_t)a->BlockNo == -1;
    const uint32_t start = entry->current_position;
    if (at_pointer && start != 0u) {
        /* A write at the byte pointer sets the byte count to its end (below). Measured only from
         * byte 0; one that starts later and ends before the count stops by name. */
        uint32_t count = 0;
        if (mon_file_bytes_in_file(entry, &count) != 0) {
            free(buf);
            mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
            return MON_ERROR;
        }
        if ((uint64_t)start + n < count) {
            free(buf);
            mon_request_halt(ctx, "WriteToFile (120B) from an ND-100 program at the byte pointer, starting after byte 0 and ending before the byte count, was not measured on SINTRAN III");
            return MON_ERROR;
        }
    }
    /* count 0 at block 0 changed nothing (MONPR 04); count 0 at block 3 grew the file (MONPR 03) */
    const int e = mon_file_write_at(entry, (int32_t)a->BlockNo, bs, buf, n);
    free(buf);
    if (e != 0) {
        mon_set_error(ctx, e);
        return MON_ERROR;
    }
    if (at_pointer) {
        /* Block -1 (at the byte pointer): the byte count becomes the end of the write, also when
         * the file had more bytes; at block 0 the count is kept. nd-lang probes FLD and FLG on
         * lane 2 (docs/measurements/file-last-page-lane2-2026-12-14.md section 2): the scratch
         * file 100B of 69632 bytes, 74B to 0, 35B words: block 0 left 62B at 69632, block -1 gave
         * 62B 72B, and the next program found 72B. CC-100-A writes its text so before
         * CC-COM-100 reads the count with 62B (nd-lang test-system-layout-2026-12-13.md round 10
         * (3)). The bytes after the count stay in the file, as lane 2 read them back (FLC). */
        mon_file_set_bytes_in_file(entry, start + n);
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_120B_WriteToFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 5) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Missing parameters (need 5, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    uint32_t file_no = (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
    uint32_t return_flag = mon_read_param_word(ctx, 1);
    uint32_t buffer_addr = ctx->arg_addresses[2];  /* Input buffer */
    uint32_t block_no = mon_read_param_word(ctx, 3);
    uint32_t num_bytes = mon_read_param_word(ctx, 4);

    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "ReturnFlag");
    MON_LOG_IN_WORD(ctx, 3, "BlockNo");
    MON_LOG_IN_WORD(ctx, 4, "NoOfBytes");

    mon_log(MON_LOG_DEBUG, MON_ID_120B ": IN: FileNo=%o, ReturnFlag=%o, BuffAddr=0x%08X, BlockNo=%o, NoOfBytes=%o",
            file_no, return_flag, buffer_addr, block_no, num_bytes);

    /* Validate file number is in mass storage range */
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Invalid file number %o (must be %o-%o)", file_no, 64, 127);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* The number of a second TERMINAL open (130B): 174B ILLEGAL PARAMETER, NoOfBytes not
     * written; SINTRAN III VSX/500 L, 5 bytes and BlockNo -1 (nd-lang probe G5TN case 11). */
    if (mon_file_is_terminal_number(file_no)) {
        mon_log(MON_LOG_DEBUG, MON_ID_120B ": %o is a second TERMINAL number -> 174B", file_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }

    /* Look up file in open file table */
    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    MON_FILE_ACCESS_UNMEASURED_BUT_10(ctx, entry, "WriteToFile (120B)");  /* BUGS.md M23 */
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Check file is not mapped as segment (per SINTRAN docs:
     * "You may not use WriteToFile on a file which is connected as a segment") */
    if (entry->mapped_as_segment) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": File %o is mapped as segment %o - use segment access",
                file_no, entry->mapped_segment_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Check access mode allows random writing
     * Valid modes: ACCESS_RAND_RDWR (2), ACCESS_RAND_RDWR_CTG (6),
     *              ACCESS_RAND_RDWR_RT (8), ACCESS_RAND_EXTEND (9)
     */
    if (entry->access_mode != ACCESS_RAND_RDWR &&
        entry->access_mode != ACCESS_RAND_RDWR_CTG &&
        entry->access_mode != ACCESS_RAND_RDWR_RT &&
        entry->access_mode != ACCESS_RAND_EXTEND &&
        entry->access_mode != ACCESS_ND500_10) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": File %o not open for random write (access=%o)",
                file_no, entry->access_mode);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_WRITE);  /* 125B */
        return MON_ERROR;
    }

    if (!entry->host_file) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": File %o has no host file handle", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* An odd buffer address (1004B) or an odd count (1005B), before the count-0 shortcut:
     * the file layer's ND-500 transfer check (nd-lang probe G120, lane 2; H04 got 1004B
     * for PLANC OUTPUT of BYTES that start at an odd address). */
    const int area_error = mon_nd500_transfer_area(buffer_addr, num_bytes);
    if (area_error != 0) {
        mon_set_error(ctx, area_error);
        return MON_ERROR;
    }

    /* Validate write size */
    if (num_bytes == 0) {
        /* Nothing to write */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    if (num_bytes > MAX_WRITE_SIZE) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Write size %o exceeds max %o", num_bytes, MAX_WRITE_SIZE);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* BlockNo is a SIGNED halfword: -1 means "write to the next block", i.e. carry on from
     * wherever the previous transfer left off, without seeking. Callers sign-extend it to a
     * word (PLANC emits H WCONV), so -1 arrives here as 0xFFFFFFFF. Any other negative number
     * is 174B. */
    if (entry->block_size == 0) {   /* after 76B 0: only a 117B read was measured (M18C, BUGS.md M18) */
        mon_request_halt(ctx, "WriteToFile (120B) with block size 0 in force (after 76B 0) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    uint32_t block_size = entry->block_size ? entry->block_size : DEFAULT_BLOCK_SIZE;
    int32_t block_no_signed = (int32_t)block_no;
    if (block_no_signed < -1) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Negative block number %d (only -1 is legal)",
                block_no_signed);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Allocate temporary buffer and read from emulator memory */
    uint8_t* buffer = (uint8_t*)malloc(num_bytes);
    if (!buffer) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Failed to allocate %o byte buffer", num_bytes);
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);  /* 131B No more buffer space */
        return MON_ERROR;
    }
    for (uint32_t i = 0; i < num_bytes; i++) {
        buffer[i] = ctx->read_byte(ctx->cpu, buffer_addr + i);
    }

    /* The write goes through the file layer (mon_file_write_at, shared with the ND-100 entry):
     * at block_no * block_size, or for -1 at the byte after the last transfer; the gap before
     * a write past the end is 0; the position moves to the byte after the write. */
    const int write_error = mon_file_write_at(entry, block_no_signed, block_size, buffer, num_bytes);
    free(buffer);
    if (write_error != 0) {
        mon_log(MON_LOG_WARN, MON_ID_120B ": Write error on file %o block %d: %o", file_no,
                block_no_signed, (unsigned)write_error);
        mon_set_error(ctx, write_error);
        return MON_ERROR;
    }

    mon_log(MON_LOG_DEBUG, MON_ID_120B ": OUT: Wrote %u bytes to file %o block %o, pos=%o",
            num_bytes, file_no, block_no, entry->current_position);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
