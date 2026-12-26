/*
 * MON 117B [RFILE/ReadFromFile]
 *
 * Reads any number of bytes from a file. The read operation must start
 * at the beginning of a block. The file must be opened for random read access.
 *
 * - The standard block size is 512 bytes. You can change this with SetBlockSize.
 * - The first block is number 0.
 * - Access code D (direct transfer) requires block size multiple of page size.
 * - Peripheral files are always read sequentially.
 *
 * Parameters:
 *   [I] FileNo (INTEGER): File number (64-127 for mass storage)
 *   [I] WaitFlag (INTEGER): Wait flag (0=return immediately if busy)
 *   [O] Buff (BYTES): Buffer address to store data
 *   [I] BlockNo (INTEGER): Block number (0-based)
 *   [I] NoOfBytes (LONGINT): Number of bytes to read
 *
 * Returns:
 *   K flag set on error, error code in W1:
 *     52 = Invalid parameter
 *     53 = File not open
 *     55 = End of file reached
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Default block size - can be changed by MON 076B SETBS */
#define DEFAULT_BLOCK_SIZE 512
#define MAX_READ_SIZE      65536  /* Reasonable max for single read */

MonResult mon_117B_ReadFromFile(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 5) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": Missing parameters (need 5, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    uint32_t file_no = (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
    uint32_t wait_flag = mon_read_param_word(ctx, 1);
    uint32_t buffer_addr = ctx->arg_addresses[2];  /* Output buffer */
    uint32_t block_no = mon_read_param_word(ctx, 3);
    uint32_t num_bytes = mon_read_param_word(ctx, 4);

    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "WaitFlag");
    MON_LOG_IN_WORD(ctx, 3, "BlockNo");
    MON_LOG_IN_WORD(ctx, 4, "NoOfBytes");

    mon_log(MON_LOG_DEBUG, MON_ID_117B ": IN: FileNo=%o, WaitFlag=%o, BuffAddr=0x%08X, BlockNo=%o, NoOfBytes=%o",
            file_no, wait_flag, buffer_addr, block_no, num_bytes);

    /* Validate file number is in mass storage range */
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": Invalid file number %o (must be %o-%o)", file_no, 64, 127);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* Look up file in open file table */
    /* The number of a second TERMINAL open (130B): 174B ILLEGAL PARAMETER, NoOfBytes and the
     * buffer not written; SINTRAN III VSX/500 L, 5 bytes and BlockNo -1 (nd-lang probe G5TI
     * case 5), as 120B on it (G5TN case 11). */
    if (mon_file_is_terminal_number(file_no)) {
        mon_log(MON_LOG_DEBUG, MON_ID_117B ": %o is a second TERMINAL number -> 174B", file_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B */
        return MON_ERROR;
    }

    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    MON_FILE_ACCESS_UNMEASURED_BUT_10(ctx, entry, "ReadFromFile (117B)");  /* BUGS.md M23 */
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Check file is not mapped as segment (per SINTRAN docs:
     * "You may not use ReadFromFile on a file which is connected as a segment") */
    if (entry->mapped_as_segment) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": File %o is mapped as segment %o - use segment access",
                file_no, entry->mapped_segment_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Check access mode allows random reading
     * Valid modes: ACCESS_RAND_RDWR (2), ACCESS_RAND_READ (3),
     *              ACCESS_RAND_RDWR_CTG (6), ACCESS_RAND_READ_CTG (7),
     *              ACCESS_RAND_RDWR_RT (8), ACCESS_RAND_EXTEND (9)
     */
    if (entry->access_mode != ACCESS_RAND_RDWR &&
        entry->access_mode != ACCESS_RAND_READ &&
        entry->access_mode != ACCESS_RAND_RDWR_CTG &&
        entry->access_mode != ACCESS_RAND_READ_CTG &&
        entry->access_mode != ACCESS_RAND_RDWR_RT &&
        entry->access_mode != ACCESS_RAND_EXTEND &&
        entry->access_mode != ACCESS_ND500_10) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": File %o not open for random read (access=%o)",
                file_no, entry->access_mode);
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_READ);  /* 126B */
        return MON_ERROR;
    }

    if (!entry->host_file) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": File %o has no host file handle", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* An odd buffer address (1004B) or an odd count (1005B), before the count-0 shortcut:
     * the file layer's ND-500 transfer check (nd-lang probe G120, lane 2). */
    const int area_error = mon_nd500_transfer_area(buffer_addr, num_bytes);
    if (area_error != 0) {
        mon_set_error(ctx, area_error);
        return MON_ERROR;
    }

    /* Validate read size */
    if (num_bytes == 0) {
        /* Nothing to read */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }

    if (num_bytes > MAX_READ_SIZE) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": Read size %o exceeds max %o", num_bytes, MAX_READ_SIZE);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Position the file.
     *
     * BlockNo is a SIGNED halfword: -1 means "read the next block", i.e. carry
     * on from wherever the previous transfer left off, without seeking. This is
     * how sequential streaming through RFILE works. Callers sign-extend it to a
     * word (PLANC emits H WCONV), so -1 arrives here as 0xFFFFFFFF; treating it
     * as an unsigned block index seeks past the end and fails every read. */
    /* 0 after 76B 0: every block starts at byte 0 (probe M18C case 07) */
    uint32_t block_size = entry->block_size;
    int32_t block_no_signed = (int32_t)block_no;

    if (block_no_signed < -1) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": Negative block number %d (only -1 is legal)",
                block_no_signed);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Allocate temporary buffer and read from file */
    uint8_t* buffer = (uint8_t*)malloc(num_bytes);
    if (!buffer) {
        mon_log(MON_LOG_WARN, MON_ID_117B ": Failed to allocate %o byte buffer", num_bytes);
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);  /* 131B No more buffer space */
        return MON_ERROR;
    }

    /* The read goes through the file layer (mon_file_read_at, shared with the ND-100 entry):
     * from block_no * block_size, or for -1 from where the last transfer ended. Nothing at the
     * position gives 022B No such page for a random read and 003B End of file for -1; that
     * distinction is load-bearing (the comment below). */
    uint32_t got = 0;
    const int read_error = mon_file_read_at(entry, block_no_signed, block_size, buffer, num_bytes, &got);
    if (read_error != 0) {
        mon_log(MON_LOG_DEBUG, MON_ID_117B ": file %o block %d: error %o", file_no, block_no_signed,
                (unsigned)read_error);
        free(buffer);
        mon_set_error(ctx, read_error);
        return MON_ERROR;
    }
    const size_t bytes_read = got;

    /* Write data to emulator memory */
    for (size_t i = 0; i < bytes_read; i++) {
        ctx->write_byte(ctx->cpu, buffer_addr + (uint32_t)i, buffer[i]);
    }

    mon_log(MON_LOG_DEBUG, MON_ID_117B ": OUT: Read %zu bytes from file %o block %o, pos=%o",
            bytes_read, file_no, block_no, entry->current_position);

    free(buffer);

    /* Return contract per the carved L07 RFILE (006-S3FS worker 102130B):
     *  - Error 3 (end-of-file) is a RANGE check raised only when the requested
     *    block/position is ENTIRELY beyond the file's data (carve: bounds test
     *    102364-102402, SAA 3 @ 102403). A block that exists but holds fewer
     *    bytes than requested PASSES and does the read.
     *  - A within-bounds read - even a short final block at EOF - returns
     *    SUCCESS (K clear) and writes the ACTUAL transferred byte count back to
     *    the caller (carve success path 102433-102470: recompute count -> B+16 ->
     *    stored via rec[26]). That count is how the reader learns the length; it
     *    is NOT signalled by an error.
     * The previous handler returned error 3 on every short read, so NC reading
     * 4096 bytes of a 23-byte source saw K-set/EXIT-ERROR, treated the source as
     * unreadable, and rejected valid declarations ("IDENTIFIER deleted"). */
    if (bytes_read == 0) {
        /* Nothing at the requested position. SINTRAN distinguishes two cases, and
         * the distinction is load-bearing:
         *
         *  - A RANDOM read (explicit BlockNo >= 0) of a page that is not allocated
         *    returns "No such page" (022B / 18), NOT "End of file". The ND linker's
         *    OPEN-DOMAIN reads block 0 of a freshly-created domain and RELIES on
         *    this: its domain-read routine (linker-b01.dom @B002215C) treats error
         *    022B as "page absent -> new domain, use a fresh header" and proceeds,
         *    but treats ANY OTHER error (including 003B) as fatal and aborts the
         *    command with error 41B. Returning 003B here left A-TEST:DOM empty.
         *    Confirmed against the SINTRAN III Reference Manual error table:
         *    022B(018) = "No such page", 003B(003) = "End of file".
         *
         *  - A SEQUENTIAL resume (BlockNo == -1) that has run off the end is a
         *    genuine end-of-file: "End of file" (003B). This is the path NC uses
         *    when streaming a source file, so it must keep 003B. */
        if (block_no_signed >= 0) {
            mon_log(MON_LOG_DEBUG, MON_ID_117B ": No such page - random block %u of file %o has no data",
                    block_no, file_no);
            mon_set_error(ctx, MON_ERR_NO_SUCH_PAGE);  /* 022B No such page */
        } else {
            mon_log(MON_LOG_DEBUG, MON_ID_117B ": EOF - sequential read at end of file %o", file_no);
            mon_set_error(ctx, MON_ERR_END_OF_FILE);  /* 003B End of file */
        }
        return MON_ERROR;
    }    /* Success (full or short read): report the actual bytes transferred back to
     * the caller in the NoOfBytes parameter (arg 4), matching the carve's
     * count-write-back, so the reader knows exactly how many bytes it got. */
    mon_write_param_word(ctx, 4, (uint32_t)bytes_read);
    if (bytes_read < num_bytes) {
        mon_log(MON_LOG_DEBUG, MON_ID_117B ": Short read - requested %u, got %zu (SUCCESS, count returned)",
                num_bytes, bytes_read);
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The work part, the ND-100 entry mon_nd100_117B (A the address of a list of five addresses:
 * the file number, the wait flag, the buffer, the block number and the count; back at P+1 with
 * 0 in A, or the error code). Measured on SINTRAN III by nd-lang probe MONPK on lane 2, two runs:
 * the count is ONE word and counts 16-bit words (20B read 20B words, 3 read 3; a second word
 * after it, 0 or 5, changed nothing; 0 read nothing and gave 0); block -1 went on from the word
 * after the last read; a file not open gave 132B. The ND-500 entry above is the hand-written
 * one; both read through mon_file_read_at.
 *
 * A file not opened for random read gives 126B (probe MONRC, access 0). What was not measured
 * from an ND-100 program stops the program by name rather than being guessed: a wait flag other
 * than 0, a block number below -1, nothing at the position, and a read that gets fewer words
 * than asked (whether the count word is written back then is not known). */
MonResult mon_work_117B_ReadFromFile(MonContext* ctx, MonArgs_117B* a) {
    /* A number below 100B that is no file (nd-lang probes MF117 and MF119 on lane 2, 2026-12-22): 0, 1 and 73B gave
     * P+1 with 174B, whatever the wait flag, block and count words held. A number from 100B that is not open gives
     * 132B (MONPK run 1, 07), through mon_file_for_transfer below. */
    if (mon_file_number_refused_below_100(ctx, a->FileNo))
        return MON_ERROR;
    OpenFileEntry* entry = mon_file_for_transfer(ctx, a->FileNo);
    if (!entry) return MON_ERROR;
    MON_FILE_ACCESS_UNMEASURED_BUT_10(ctx, entry, "ReadFromFile (117B)");
    if (a->WaitFlag != 0u) {
        mon_request_halt(ctx, "ReadFromFile (117B) from an ND-100 program with a wait flag other than 0 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if ((int32_t)a->BlockNo < -1) {
        mon_request_halt(ctx, "ReadFromFile (117B) from an ND-100 program with a block number below -1 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (entry->access_mode != ACCESS_RAND_RDWR && entry->access_mode != ACCESS_RAND_READ &&
        entry->access_mode != ACCESS_RAND_RDWR_CTG && entry->access_mode != ACCESS_RAND_READ_CTG &&
        entry->access_mode != ACCESS_RAND_RDWR_RT && entry->access_mode != ACCESS_RAND_EXTEND &&
        entry->access_mode != ACCESS_ND500_10) {
        /* nd-lang probe MONRC on lane 2: a file opened with access 0 (sequential write), new or
         * opened again, block 0 and block -1: P+1 with 126B in A, nothing written, the count word
         * as it was. Other access codes that are not random read were not measured; 126B for
         * them is the same check as the ND-500 entry above, an inference for an ND-100 program. */
        mon_set_error(ctx, MON_ERR_NOT_OPEN_RAND_READ);  /* 126B */
        return MON_ERROR;
    }
    const uint32_t n = a->Count;   /* bytes: the fetch doubled the word count */
    if (n == 0u) {
        mon_set_success(ctx);   /* MONPK first run: a count of 0 read nothing and gave 0 */
        return MON_SUCCESS;
    }
    uint8_t* buf = (uint8_t*)malloc(n);
    if (!buf) {
        mon_set_error(ctx, MON_ERR_NO_BUFFER_SPACE);   /* 131B No more buffer space */
        return MON_ERROR;
    }
    /* Past the end of the file (nd-lang probe MONPO on lane 2, a file of 445B bytes, block size
     * 2000B words = one page): SINTRAN III reads in pages. A read that starts inside the file
     * and stays inside its last page (block 0 with 2000B words, or 223B words) gave A 0 and
     * the whole count: the file's bytes, then what the page holds after them. A read that
     * starts at or after the end of the file's last page (block 1, or block -1 after that read)
     * gave 022B with nothing written. The page bytes after the file's end are what was on the
     * disc page (MONPO saw 207B, 032012B, 135100B, then 0); the host file holds only the file's
     * bytes, so here they are 0 - an inference, nothing else is known about them. A read that
     * starts after the end of the file inside its last page gave A 0 and the page's bytes (0 on
     * the scratch file after a 120B write of 126B bytes, probe MONPT case 04: block -1, 10B words).
     * A read that runs past the end of the last page was not measured and stops by name. */
    uint32_t size = 0;
    if (mon_file_size(entry, &size) != 0) {
        free(buf);
        mon_set_error(ctx, MON_ERR_TRANSFER_ERROR);
        return MON_ERROR;
    }
    const uint32_t bs = entry->block_size;   /* 0 after 76B 0 (M18C case 07) */
    const uint64_t at = ((int32_t)a->BlockNo == -1) ? (uint64_t)entry->current_position
                                                    : (uint64_t)a->BlockNo * bs;
    uint64_t pages_end = ((uint64_t)size + 2047u) / 2048u * 2048u;
    /* A contiguous file holds the pages 221B made it with, written or not (MON lane high probe M117R on lane 2,
     * boot 9b, 2026-12-25: a file of 62B pages never written read A 0 and words 0 at blocks 0, 2 and 61B of one
     * page each, and 022B at block 62B). mon_file_host_pages gives the side file's ndfs.pages_in_file for it, and
     * for an indexed file its bytes rounded up to pages, the same end as above. */
    uint32_t host_pages = 0;
    char pwhy[200] = "";
    if (mon_file_host_pages(entry->host_path, &host_pages, pwhy, sizeof pwhy) != 0) {
        free(buf);
        static char stop[260];
        snprintf(stop, sizeof stop, "ReadFromFile (117B): the pages of the file are not known (%s)", pwhy);
        mon_request_halt(ctx, stop);
        return MON_ERROR;
    }
    if ((uint64_t)host_pages * 2048u > pages_end) pages_end = (uint64_t)host_pages * 2048u;
    if (at >= pages_end) {
        free(buf);
        mon_set_error(ctx, MON_ERR_NO_SUCH_PAGE);   /* 022B, MONPO cases 02 and 03 */
        return MON_ERROR;
    }
    if (at + n > pages_end) {
        free(buf);
        mon_request_halt(ctx, "ReadFromFile (117B) from an ND-100 program running past the end of the file's last page was not measured on SINTRAN III");
        return MON_ERROR;
    }
    uint32_t got = 0;
    if (at < size) {
        const int e = mon_file_read_at(entry, (int32_t)a->BlockNo, bs, buf, n, &got);
        if (e != 0) {
            free(buf);
            mon_set_error(ctx, e);
            return MON_ERROR;
        }
    }
    memset(buf + got, 0, n - got);                  /* the page after the file's end */
    entry->current_position = (uint32_t)(at + n);   /* block -1 goes on after the count */
    mon_area_put(&a->Buff, buf, n);
    free(buf);
    mon_log(MON_LOG_DEBUG, MON_ID_117B ": ND-100 file %o block %d, %u bytes", a->FileNo, (int)(int32_t)a->BlockNo, n);
    mon_set_success(ctx);
    return MON_SUCCESS;
}
